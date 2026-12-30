"""Short-lived local rendezvous for the two paired monitors. No network listener."""
import json
import hashlib
import zlib
import os
from pathlib import Path
import re
import secrets
import struct
import time

LAB = Path(os.environ.get("LOCALAPPDATA", ".")) / "OptiPlexLab/Wireless"
JOB = LAB / "switch.json"


def read_job():
    try:
        job = json.loads(JOB.read_text())
        if (job["to"] in ("P", "O") and re.fullmatch("[0-9a-f]{32}", job["id"])
                and job["phase"] in ("probe", "stage", "go", "wait", "recover")
                and 0 < job["until"] - time.time() <= 310):
            return job
    except (OSError, ValueError, TypeError, KeyError):
        pass
    return None


def event(job, name, write=True):
    path = LAB / (job["id"] + "." + name)
    if write:
        path.touch()
    return path.exists()


def project_reply(kind, current):
    job = read_job()
    if not job:
        return None
    token = bytes.fromhex(job["id"]) + bytes(4)
    phase = job["phase"]
    if kind == b"TRY1" and current == token and job["to"] == "P" and phase in ("go", "wait"):
        event(job, "trial")
        return b"CMT1", token
    if kind == b"DON1" and current == token and job["to"] == "P":
        event(job, "confirmed")
    if phase in ("probe", "go", "recover"):
        if kind == b"ECO1" and current == token:
            event(job, "P")
            if phase == "go" and job["to"] == "O":
                event(job, "issued")
                return b"SWO1", token
        if kind == b"RUN1":
            return b"PRB1", token
    return b"ACK1", current


def bundle(job):
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    try:
        with (LAB/(job["id"]+".bundle")).open("rb") as f:
            data = f.read((4 << 20)+97)
        if not 608 <= len(data) <= (4 << 20)+96 or data[16:32].hex() != job["id"]:
            return None
        if data[:16] != (LAB/"Lab.id").read_bytes() or hashlib.sha256(data[96:]).hexdigest() != job["image"]:
            return None
        key = Ed25519PrivateKey.from_private_bytes((LAB/"update.key").read_bytes())
        key.public_key().verify(data[32:96], data[96:])
        return data
    except (InvalidSignature, OSError, ValueError, KeyError):
        return None


def native(dell, job):
    # A diagnostic boot must expire even when a network profile works.
    if job.get("diagnose") and not job.get("prepare") and job["phase"] != "probe":
        if job["phase"] not in ("go","wait") or event(job,"ssh",False):
            return
        board = dell.run("board\nexit")
        token = job["id"].encode()
        if (re.search(rb"DellBoot1 84 " + token + rb"\r?\n", board)
                and re.search(rb"LabUpdate1 [12] %08x 1\r?\n" % job["crc"], board)):
            event(job,"ssh")
        return
    board = dell.run("board\nexit")
    match = re.search(rb"DellBoot1 (\d+) ([0-9a-fA-F]{32})\r?\n", board)
    update = re.search(rb"LabUpdate1 ([012]) ([0-9a-fA-F]{8}) ([01])\r?\n", board)
    if not match or not update:
        return
    if job.get("image") and job["phase"] in ("go", "wait") and chr(int(match[1])) in "TC":
        if update[3] != b"1" or match[2].decode().lower() != job["id"]:
            return
        data = bundle(job)
        slot = int(update[1])
        if not data or slot not in (1,2) or int(update[2],16) != zlib.crc32(data[96:]):
            return
        if job.get("prepare"):
            if event(job,"ssh",False):
                return
        else:
            event(job, "trial")
        name = "LabA" if slot == 1 else "LabB"
        if dell.fetch(name+".efi") != data[96:] or dell.fetch(name+".sig") != data[32:96]:
            return
        marker = struct.pack("<IIII",0x3155504C,slot,len(data)-96,int(update[2],16))
        if not job.get("prepare") and dell.fetch("Live.bin") != marker:
            return
        # The controller extends the same trial while SFTP is reading the bank.
        current = read_job()
        if not current or current != dict(job, phase="wait", until=current["until"]) and current != job:
            return
        job = current
        if job.get("prepare"):
            if b"LiveQueued1" in dell.run("dell L"+job["prepare"]+"\nexit"):
                event(job,"ssh")
            return
    elif update[3] == b"1":
        live = dell.fetch("Live.bin")
        if len(live) != 16 or struct.unpack("<II4xI", live) != (0x3155504C, int(update[1]), int(update[2],16)):
            return
    if read_job() != job:
        return
    state, token = chr(int(match[1])), match[2].decode().lower()
    if state in "IC":
        event(job, "O")
    if job["phase"] not in ("go", "wait"):
        return
    if job["to"] == "O" and token == job["id"]:
        if state == "T":
            event(job, "trial")
            if b"DellAccepted1" not in dell.run("dell C" + token + "\nexit"):
                return
        elif state != "C":
            return
        event(job, "confirmed")
    elif job["phase"] == "go" and state in "IC" and job["to"] == "P" and not event(job, "issued", False):
        event(job, "issued")
        dell.run("dell P" + job["id"] + "\nexit")


def last_native(offset, image):
    # A relayed record can survive a reboot. It is diagnostic only.
    prefix = b"LAST_NATIVE PREVIOUS DellRadio1 crc=%08x " % zlib.crc32(image)
    try:
        with (LAB/"ProjectOS.log").open("rb") as stream:
            stream.seek(offset)
            for line in stream:
                if line.startswith(prefix) and line.endswith(b"\n"):
                    return line[len(prefix):].strip().decode("ascii", "replace")
    except OSError:
        pass


def rescue(image):
    next_id = secrets.token_hex(16)
    result = switch("O", image, diagnose=True, prepare=next_id)
    if not result["native_ssh"] or "ip=1 " not in result["last_native"]:
        raise SystemExit("UEFI promotion not authorized by a connected trial")
    return switch("O", image, transaction=next_id)


def switch(target, image=None, *, diagnose=False, prepare=None, transaction=None):
    job = dict(id=transaction or secrets.token_hex(16), to=target)
    if prepare:
        job["prepare"] = prepare
    if diagnose:
        if image is None or target != "O":
            raise ValueError("A diagnostic requires a Native image")
        job["diagnose"] = True
    ids = [job["id"]]
    start = time.monotonic()

    diagnostic = None

    def log(state):
        result = dict(id=job["id"], target=target, elapsed=round(time.monotonic()-start, 1),
                      state=state, at=int(time.time()))
        if diagnostic:
            result["last_native"] = diagnostic
            if diagnose:
                result["native_ssh"] = event(job,"ssh",False)
        line = json.dumps(result)
        print(line, flush=True)
        with (LAB / "switch.log").open("a") as stream:
            print(line, file=stream)
        return result

    def phase(name, seconds):
        job.update(phase=name, until=time.time()+seconds)
        tmp = JOB.with_suffix(".tmp")
        tmp.write_text(json.dumps(job))
        for attempt in range(10):
            try:
                tmp.replace(JOB)
                break
            except PermissionError:
                if attempt == 9:
                    raise
                time.sleep(.05)

    def wait(names, seconds):
        end = time.monotonic()+seconds
        while time.monotonic() < end:
            for name in names:
                if event(job, name, False):
                    return name
            time.sleep(.25)

    try:
        phase("probe", 40)
        if not all(wait([name], 12) for name in ("readyP", "readyO")):
            log("monitor_missing")
            raise SystemExit("Both switch-capable monitors must be running")
        source = wait(["P", "O"], 15)
        if not source:
            log("offline")
            raise SystemExit("No authenticated Dell response")
        if image is not None:
            if source != "P" or target != "O":
                raise SystemExit("Recovery requires ProjectOS online")
            from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
            key = Ed25519PrivateKey.from_private_bytes((LAB/"update.key").read_bytes())
            job["image"] = hashlib.sha256(image).hexdigest()
            job["crc"] = zlib.crc32(image)
            data = (LAB/"Lab.id").read_bytes() + bytes.fromhex(job["id"]) + key.sign(image) + image
            with (LAB/(job["id"]+".bundle")).open("xb") as f:
                f.write(data)
            if bundle(job) != data:
                raise SystemExit("Invalid recovery bundle")
            log("staging")
            phase("stage", 175)
            if not wait(["staged"], 170):
                log("stage_unconfirmed")
                raise SystemExit("ProjectOS did not confirm the inactive Native bank")
            log("staged")
        if source == target:
            log("already_active")
            return
        log("source_" + source)
        phase("go", 10)
        if not wait(["issued"], 10):
            raise SystemExit("Switch not sent")
        monitor = LAB/"ProjectOS.log"
        offset = monitor.stat().st_size if image is not None and monitor.exists() else 0
        log("issued")
        if wait(["confirmed", "trial"], 6) == "confirmed":
            log("confirmed")
            return
        phase("wait", 260)
        seen = wait(["trial", "confirmed"], 250)
        if seen:
            log("target_seen")
            phase("wait", 190)
            if wait(["confirmed"], 185):
                log("confirmed")
                return
        # A fresh challenge excludes packets from before the attempted reboot.
        old = job["id"]
        job["id"] = secrets.token_hex(16)
        ids.append(job["id"])
        phase("recover", 65)
        active = wait(["P", "O"], 60)
        job["id"] = old
        if active == source:
            if image is not None:
                diagnostic = last_native(offset, image)
            if diagnose and diagnostic and diagnostic.startswith("tx=" + old + " "):
                return log("diagnostic_returned")
            log("rollback_confirmed" if seen else "source_online")
        else:
            log("target_online_unconfirmed" if active else "unknown")
        raise SystemExit(2)
    finally:
        JOB.unlink(missing_ok=True)
        for token in ids:
            for path in LAB.glob(token + ".*"):
                path.unlink(missing_ok=True)
