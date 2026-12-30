"""Publish one immutable Native image to the paired OptiPlex over OpenSSH."""
import argparse
import hashlib
import ipaddress
import socket
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time
import zlib

ROOT = "/efi/EFI/OptiPlexLab"
MAGIC = 0x3155504C
MAX = 4 << 20


def image(path, wifi=False):
    with path.open("rb") as f:
        data = f.read(MAX + 1)
    if not 512 <= len(data) <= MAX or data[:2] != b"MZ":
        raise ValueError("Invalid EFI size or signature")
    pe = struct.unpack_from("<I", data, 60)[0]
    if pe + 96 > len(data) or data[pe:pe+6] != b"PE\0\0\x64\x86":
        raise ValueError("Expected x64 PE")
    count, size = struct.unpack_from("<H12xH", data, pe + 6)
    table = pe + 24 + size
    if (not count or table + count * 40 > len(data) or
            data[pe+24:pe+26] != b"\x0b\x02" or data[pe+92:pe+94] != b"\x0a\0" or
            b"LabUpdate1 " not in data):
        raise ValueError("Expected update-capable Native EFI")
    for i in range(count):
        length, offset = struct.unpack_from("<II", data, table + i*40 + 16)
        if length and offset + length > len(data):
            raise ValueError("Truncated PE section")
    if wifi and (b"LabWifi1" not in data or b"DellBoot1 " not in data):
        raise ValueError("This Native build lacks the paired Wi-Fi handoff")
    return data


class Dell:
    def __init__(self, address, lab):
        self.target = "lab@" + address
        self.options = ["-F", "none", "-o", "BatchMode=yes", "-o", "IdentitiesOnly=yes",
                        "-o", "StrictHostKeyChecking=yes", "-o", "ConnectTimeout=8",
                        "-o", "GlobalKnownHostsFile=none", "-o", "UpdateHostKeys=no",
                        "-o", "UserKnownHostsFile=" + (lab / "known_hosts").as_posix(),
                        "-i", str(lab / "lab_ed25519")]

    def run(self, commands, folder=None):
        name = "sftp" if folder else "ssh"
        exe = Path(os.environ["SystemRoot"]) / "System32/OpenSSH" / (name + ".exe")
        flags = ["-b", "-", "-P"] if folder else ["-T", "-p"]
        p = subprocess.run([str(exe), *self.options, *flags, "2222", self.target],
                           input=(commands + "\n").encode(), cwd=folder, capture_output=True,
                           timeout=120 if folder else 20)
        if p.returncode:
            raise ConnectionError(p.stderr.decode(errors="replace")[-300:] or "Disconnected")
        return p.stdout

    def status(self):
        result = self.run("board\nexit")
        telemetry = re.search(rb"DellRadio1 [ -~]{1,185}", result)
        if telemetry and telemetry[0] != getattr(self, "last_radio", None):
            self.last_radio = telemetry[0]
            print(time.strftime("%H:%M:%S"), self.last_radio.decode("ascii"), flush=True)
        match = re.search(rb"LabUpdate1 ([012]) ([a-f0-9]{8}) ([01])\r?\n", result)
        if not match:
            raise ValueError("Boot with the new Menu.efi and Native.efi first")
        return int(match[1]), int(match[2], 16), int(match[3])

    def fetch(self, name, upload=None):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            if upload is not None:
                (path / "src").write_bytes(upload)
            remote = ROOT + "/" + name
            cmd = ("put src " + remote + "\n" if upload is not None else "") + "get " + remote + " copy"
            self.run(cmd, path)
            return (path / "copy").read_bytes()

    def transfer(self, name, data, write=True):
        if self.fetch(name, data if write else None) != data:
            raise ValueError("Readback mismatch for " + name)


def notice_address(packet, peer, host_key):
    from cryptography.exceptions import InvalidSignature
    ip = ipaddress.IPv4Address(peer[0])
    if (len(packet) != 76 or packet[:8] != b"LabWifi1" or packet[8:12] != ip.packed or
            peer[1] != 41773 or ip.is_multicast or ip.is_loopback or ip.is_unspecified or
            not ip.is_private or ip.is_reserved):
        return None
    try:
        host_key.verify(packet[12:], packet[:12])
    except InvalidSignature:
        return None
    return str(ip)


def discover(lab):
    from cryptography.hazmat.primitives.serialization import load_ssh_public_key
    pin = (lab / "known_hosts").read_bytes().split(maxsplit=1)
    if pin[0] != b"optiplex-wifi":
        raise ValueError("Unexpected Wi-Fi host pin")
    key = load_ssh_public_key(pin[1].strip())
    print("Waiting for paired Wi-Fi notice on UDP 41773", flush=True)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("", 41773))
        sock.settimeout(1)
        while True:
            try:
                packet, peer = sock.recvfrom(128)
            except socket.timeout:
                import dell_switch
                request = dell_switch.read_job()
                if request:
                    dell_switch.event(request, "readyO")
                continue
            address = notice_address(packet, peer, key)
            if address:
                return address


def update(dell, data, pending, signature=None):
    current, crc, trial = dell.status()
    expected = zlib.crc32(data)
    if pending.exists():
        saved = pending.read_bytes()
        if len(saved) != 48 or saved[16:] != hashlib.sha256(data).digest():
            raise ValueError("Pending publication changed")
        marker = saved[:16]
        if len(marker) != 16 or marker != struct.pack("<IIII", MAGIC, current, len(data), expected):
            return "waiting for trial"
        if not trial:
            raise ValueError("Trial missing, no automatic reboot retry")
        dell.transfer(("LabA.efi", "LabB.efi")[current-1], data, False)
        dell.transfer("Live.bin", marker)
        pending.unlink()
        return "confirmed"
    if trial:
        live = dell.fetch("Live.bin")
        if len(live) != 16 or struct.unpack("<II4xI", live) != (MAGIC, current, crc):
            raise ValueError("Unconfirmed trial, restart into the confirmed slot first")
    if current and crc == expected:
        dell.transfer(("LabA.efi", "LabB.efi")[current-1], data, False)
        return "confirmed"
    slot = 2 if current == 1 else 1
    marker = struct.pack("<IIII", MAGIC, slot, len(data), expected)
    dell.transfer(("LabA.efi", "LabB.efi")[slot-1], data)
    if signature is not None:
        dell.transfer(("LabA.sig", "LabB.sig")[slot-1], signature)
    if dell.status() != (current, crc, trial):
        raise ValueError("Boot changed during upload")
    with pending.open("xb") as f:
        f.write(marker + hashlib.sha256(data).digest())
        f.flush()
        os.fsync(f.fileno())
    dell.transfer("Try.bin", marker)
    # A reset may close SSH before the command returns. Never replay it.
    dell.run("reboot")
    return "waiting for trial"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", type=ipaddress.IPv4Address)
    parser.add_argument("--wifi", action="store_true", help="use the dedicated paired USB and signed builds")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--publish", type=Path)
    group.add_argument("--watch", action="store_true")
    args = parser.parse_args()
    lab = Path(os.environ["LOCALAPPDATA"]) / "OptiPlexLab"
    if args.wifi:
        import dell_switch
        lab = lab / "Wireless"
    elif not args.host:
        args.host = ipaddress.IPv4Address("192.168.1.223")
    for name in ("lab_ed25519", "known_hosts"):
        if not (lab / name).is_file():
            raise SystemExit("Missing paired workstation file: " + str(lab / name))
    queue = lab / ("queue" if args.wifi else str(args.host))
    queue.mkdir(exist_ok=True)
    job = queue / ("Publish.signed" if args.wifi else "Publish.efi")
    pending = queue / "Pending.bin"
    if args.publish:
        data = image(args.publish, args.wifi)
        if pending.exists():
            raise SystemExit("Trial pending")
        signature = b""
        if args.wifi:
            from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
            key = Ed25519PrivateKey.from_private_bytes((lab / "update.key").read_bytes())
            signature = key.sign(data)
        with tempfile.NamedTemporaryFile(dir=queue, delete=False) as f:
            f.write(signature)
            f.write(data)
            temp = Path(f.name)
        try:
            os.rename(temp, job)  # Windows refuses to replace an existing publication.
        finally:
            temp.unlink(missing_ok=True)
        print("Queued", hashlib.sha256(data).hexdigest())
        return
    import msvcrt
    dell = None
    with (queue / "watch.lock").open("a+b") as lock:
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        last = None
        while True:
            try:
                if dell is None:
                    address = str(args.host) if args.host else discover(lab)
                    dell = Dell(address, lab)
                    if args.wifi:
                        dell.options.extend(["-o", "HostKeyAlias=optiplex-wifi"])
                    print("Connecting to", address, flush=True)
                request = dell_switch.read_job() if args.wifi else None
                if request and not job.exists() and not pending.exists():
                    dell_switch.event(request, "readyO")
                    dell_switch.native(dell, request)
                    state = "switch " + request["id"] + " " + request["phase"]
                elif job.exists():
                    if args.wifi:
                        with job.open("rb") as f:
                            sig, data = f.read(64), f.read(MAX + 1)
                        if len(sig) != 64 or not 512 <= len(data) <= MAX:
                            raise ValueError("Invalid signed publication")
                        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
                        signing = Ed25519PrivateKey.from_private_bytes((lab / "update.key").read_bytes())
                        signing.public_key().verify(sig, data)
                    else:
                        sig, data = None, image(job)
                    state = update(dell, data, pending, sig)
                    if state == "confirmed":
                        job.unlink()
                else:
                    state = "online slot %d crc %08x trial %d" % dell.status()
            except (ConnectionError, subprocess.TimeoutExpired) as exc:
                if args.wifi and not args.host:
                    dell = None
                state = "reconnecting: " + str(exc)
            if state != last or state.startswith("online "):
                print(time.strftime("%H:%M:%S"), state, flush=True)
                last = state
            for _ in range(10 if job.exists() else 5 if args.wifi else 30):
                time.sleep(1)
                if args.wifi and dell_switch.read_job():
                    break


if __name__ == "__main__":
    main()
