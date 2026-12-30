"""Workstation commands for the two independent Dell update services."""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

import psutil

LAB = Path(os.environ["LOCALAPPDATA"]) / "OptiPlexLab/Wireless"
HERE = Path(__file__).resolve().parent
PROJECT = HERE.parent / "ProjectOS"
NAMES = {"P": "ProjectOS", "O": "OptiPlex"}
PROFILE = PROJECT / "out/inventory/Release-ada435507248/stage"


def paired_disk():
    matches = []
    for ch in "DEFGHIJKLMNOPQRSTUVWXYZ":
        root = Path(ch + ":\\")
        if ctypes.windll.kernel32.GetDriveTypeW(str(root)) != 2:
            continue
        tag = root / "EFI/OptiPlexLab/Lab.id"
        try:
            paired = tag.is_file() and tag.read_bytes() == (LAB / "Lab.id").read_bytes()
        except OSError as error:
            if getattr(error,"winerror",None) in (21,433,1167):
                continue  # A removable volume disappeared during enumeration.
            raise
        if paired:
            matches.append(root)
    if len(matches) > 1:
        raise ValueError("Multiple matching USB drives")
    return matches[0] if matches else None


def boot_state(root, select=None):
    if not root:
        if select:
            raise ValueError("Paired USB not connected to this workstation")
        return None
    boot = root / "EFI/BOOT"
    digest = hashlib.sha256((boot / "BOOTX64.EFI").read_bytes()).hexdigest()
    if digest != (LAB / "loader.sha256").read_text().strip():
        raise ValueError("Unexpected boot manager")
    choice = boot / "Choice.bin"
    values = {f"DUAL1:{key}\n".encode(): name for key, name in NAMES.items()}
    current = choice.read_bytes()
    if current not in values:
        raise ValueError("Invalid choice record")
    if select and values[current] != select:
        record = next(k for k, v in values.items() if v == select)
        with choice.open("r+b") as f:
            if f.read() != current:
                raise ValueError("Choice changed")
            f.seek(0)
            f.write(record)
            f.flush()
            os.fsync(f.fileno())
        if choice.read_bytes() != record:
            raise IOError("Choice verification failed")
        current = record
    return {"drive": root.drive, "next_boot": values[current]}


def monitor(pidfile):
    if not pidfile.exists():
        return None
    pid, started = json.loads(pidfile.read_text())
    try:
        proc = psutil.Process(pid)
        return pid if proc.create_time() == started and proc.is_running() else None
    except psutil.NoSuchProcess:
        return None


def ensure_monitor(system):
    project = system == "ProjectOS"
    root = PROJECT if project else HERE
    script = "tools/deploy.py" if project else "client/update.py"
    pid = monitor(LAB / (system + ".pid"))
    if pid:
        proc = psutil.Process(pid)
        age = time.time() - proc.create_time()
        modified = max((root / script).stat().st_mtime, (HERE / "client/dell_switch.py").stat().st_mtime)
        if proc.create_time() >= modified and (not project or age < 6600):
            return
        # Only renew a monitor started by this client, never an unrelated PID.
        args = proc.cmdline()
        if (Path(proc.cwd()).resolve() != root.resolve() or args[1:4] != ["-B","-u",script]
                or "--watch" not in args or "--publish" in args):
            raise SystemExit("Cannot identify managed monitor for " + system)
        proc.terminate()
        proc.wait(5)
    subprocess.run([sys.executable, str(root / "dell.py"), "watch"], check=True)


def wifi_ip():
    out = subprocess.check_output(["powershell.exe", "-NoProfile", "-Command",
        "(Get-NetIPAddress -AddressFamily IPv4 -InterfaceAlias 'Wi-Fi' -AddressState Preferred).IPAddress"],
        creationflags=subprocess.CREATE_NO_WINDOW)
    ips = [s for s in out.decode().split() if not s.startswith("169.254.")]
    if len(ips) != 1:
        raise ValueError("Expected one Wi-Fi IPv4 address")
    return ips[0]


def trace(seconds):
    # Only follow local, paired monitor output. Do not open a second listener.
    paths = [LAB / name for name in ("ProjectOS.log", "OptiPlex.log", "switch.log")]
    cursors = {}
    until = time.monotonic() + seconds
    while True:
        for path in paths:
            if not path.exists():
                continue
            with path.open("rb") as stream:
                size = path.stat().st_size
                first = path not in cursors
                start = cursors.get(path, max(0, size-4096))
                stream.seek(0 if size < start else start)
                lines = stream.readlines()
                if lines and not lines[-1].endswith(b"\n"):
                    stream.seek(-len(lines.pop()), 1)
                cursors[path] = stream.tell()
            for line in lines[-3:] if first else lines:
                print(json.dumps({"source":path.stem, "history":first,
                                  "event":line.decode(errors="replace").strip()}),flush=True)
        if time.monotonic() >= until:
            return
        time.sleep(.5)


def main(target="OptiPlex"):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["status", "watch", "publish", "select", "switch", "rescue", "diagnose", "wifi-key", "wifi", "trace"])
    parser.add_argument("destination", nargs="?", choices=["projectos", "optiplex"])
    parser.add_argument("--seconds", type=int, default=60)
    args = parser.parse_args()
    if args.action == "trace":
        if args.destination or not 0 <= args.seconds <= 7200:
            parser.error("use trace --seconds 0..7200")
        return trace(args.seconds)
    if (args.action == "switch") != bool(args.destination):
        parser.error("use switch projectos or switch optiplex")
    if args.action in ("switch", "rescue", "diagnose", "wifi-key", "wifi", "publish"):
        import msvcrt
        lock = (LAB / "operation.lock").open("a+b")
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        sys.path.insert(0, str(HERE / "client"))
        import dell_switch
        if dell_switch.read_job():
            raise SystemExit("Switch in progress")
        if args.action in ("switch","rescue","diagnose","wifi-key","wifi"):
            if paired_disk():
                raise SystemExit("Paired USB is still on this workstation")
            if any((LAB / "queue" / name).exists() for name in ("Pending.bin", "Publish.signed")):
                raise SystemExit("Native publication pending")
            publication = PROJECT / "out/x64/Release/BOOTX64.publish"
            if publication.exists() and time.time() - publication.stat().st_mtime < 600:
                raise SystemExit("ProjectOS publication pending")
            for system in NAMES.values():
                ensure_monitor(system)
            if args.action in ("rescue", "diagnose", "wifi-key", "wifi"):
                import update
                trial = update.image(HERE/"source/native/build/dell-debug/native.efi", True)
                if args.action.startswith("wifi"):
                    import enroll
                    return enroll.run(args.action, trial)
                if args.action == "rescue":
                    return dell_switch.rescue(trial)
                return dell_switch.switch("O", trial, diagnose=True)
            return dell_switch.switch(args.destination[0].upper())
    project = target == "ProjectOS"
    root = PROJECT if project else HERE
    image = root / ("out/x64/Release/BOOTX64.EFI" if project else "source/native/build/dell-debug/native.efi")
    cmd = [sys.executable, "-B", "-u"]
    cmd += ["tools/deploy.py", str(PROFILE)] if project else ["client/update.py", "--wifi"]
    log = LAB / (target + ".log")
    pidfile = LAB / (target + ".pid")
    pid = monitor(pidfile)
    usb = boot_state(paired_disk(), target if args.action == "select" else None)
    if args.action in ("watch", "publish") and not pid:
        flags = ["--serve", str(image), "--watch", wifi_ip()] if project else ["--watch"]
        previous = log.stat().st_size if log.exists() else 0
        with log.open("ab") as stream:
            child = subprocess.Popen(cmd + flags, cwd=root, env=dict(os.environ, DELL_DUAL="1"), stdin=subprocess.DEVNULL,
                                     stdout=stream, stderr=subprocess.STDOUT,
                                     creationflags=subprocess.CREATE_NO_WINDOW)
        pid = child.pid
        pidfile.write_text(json.dumps([pid, psutil.Process(pid).create_time()]))
        for _ in range(50):
            time.sleep(.1)
            if child.poll() is not None:
                raise ValueError("Monitor stopped, see " + str(log))
            if log.stat().st_size > previous:
                break
    if args.action == "publish":
        if usb and usb["next_boot"] != target:
            raise ValueError("Different system selected on the USB drive")
        result = subprocess.run(cmd + ["--publish", str(image)], cwd=root, capture_output=True, text=True)
        if result.returncode:
            raise ValueError(result.stderr.strip().splitlines()[-1] if result.stderr else "Publish failed")
    state = {"target": target, "usb": usb, "monitor_pid": pid, "log": str(log),
             "image": str(image), "sha256": hashlib.sha256(image.read_bytes()).hexdigest() if image.exists() else None}
    history = LAB / "switch.log"
    if history.exists() and history.stat().st_size:
        with history.open("rb") as stream:
            stream.seek(max(0, history.stat().st_size-1024))
            state["last_switch"] = stream.read().decode(errors="replace").splitlines()[-1]
    if log.exists() and log.stat().st_size:
        with log.open("rb") as f:
            f.seek(max(0, log.stat().st_size - 2048))
            lines = f.read().decode(errors="replace").splitlines()
        state["last_event"] = lines[-1] if lines else None
        state["event_age_seconds"] = int(time.time() - log.stat().st_mtime)
    if args.action == "publish":
        state["publication"] = result.stdout.strip()
    print(json.dumps(state))


if __name__ == "__main__":
    main()
