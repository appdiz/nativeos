#!/usr/bin/env python3
"""Boot the production ISO as CD and USB. Use only throwaway QEMU files."""
import argparse
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser()
parser.add_argument("image", type=pathlib.Path)
parser.add_argument("--screens", type=pathlib.Path)
parser.add_argument("--power-only", action="store_true", help="Check Live power controls and exit")
args = parser.parse_args()
iso = args.image.resolve(strict=True)
assert iso.is_file() and iso.suffix.lower() == ".iso"
if args.screens:
    args.screens.mkdir(parents=True, exist_ok=True)
ovmf = os.environ.get("OVMF_CODE", "/usr/share/OVMF/OVMF_CODE_4M.fd")
variables = os.environ.get("OVMF_VARS", "/usr/share/OVMF/OVMF_VARS_4M.fd")
qdata = os.environ.get("QEMU_DATA", "/usr/share/qemu")
MiB = 1024 * 1024
def run(*parts):
    return subprocess.run(parts, check=True, stdout=subprocess.PIPE).stdout

def digest(path, pos=0, limit=None):
    h = hashlib.sha256()
    with open(path,"rb") as f:
        f.seek(pos)
        while limit is None or limit > 0:
            b = f.read(MiB if limit is None else min(MiB,limit))
            if not b:
                break
            h.update(b)
            if limit is not None:
                limit -= len(b)
    return h.digest()

class Guest:
    def __init__(self, root, disk, medium, boot_media=iso, *, sata=False, reuse_vars=False):
        self.medium = medium
        self.serial = root / (medium + ".log")
        var = root / (medium + ".fd")
        if not reuse_vars:
            shutil.copyfile(variables,var)
        else:
            assert var.is_file()
        self.screens = args.screens or root
        cmd = ["qemu-system-x86_64","-L",qdata,"-machine","q35","-accel","tcg",
               "-cpu","max","-smp","4","-rtc","base=2027-01-01T00:00:00","-m","512","-nic","none","-display","none",
               "-no-reboot","-serial","file:"+str(self.serial),"-qmp","stdio",
               "-drive",f"if=pflash,unit=0,format=raw,readonly=on,file={ovmf}",
               "-drive",f"if=pflash,unit=1,format=raw,file={var}",
               "-device","qemu-xhci,id=x,addr=5","-device","usb-kbd,bus=x.0,port=1",
               "-device","usb-mouse,bus=x.0,port=2",
               "-drive",f"if=none,format=raw,id=int,file={disk}",
               "-device","nvme,drive=int,serial=NativeTest,addr=7,bootindex=2"]
        if sata:
            cmd[-1] = "ide-hd,bus=ide.0,drive=int,bootindex=2"
        if os.environ.get("NATIVE_TEST_SECURE") == "1":
            cmd[cmd.index("q35")] = "q35,smm=on"
            cmd += ["-global","driver=cfi.pflash01,property=secure,value=on",
                    "-global","ICH9-LPC.disable_s3=1"]
        if medium == "usb":
            cmd += ["-drive",f"if=none,id=media,format=raw,readonly=on,file={boot_media}",
                    "-device","usb-storage,bus=x.0,port=3,drive=media,bootindex=1"]
        elif medium != "installed":
            cmd += ["-drive",f"if=none,media=cdrom,id=media,format=raw,readonly=on,file={boot_media}",
                    "-device","ide-cd,bus=ide.1,drive=media,bootindex=1"]
        self.q = subprocess.Popen(cmd, stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)
        assert "QMP" in json.loads(self.q.stdout.readline())
        self.call("qmp_capabilities")
    def __enter__(self):
        return self
    def __exit__(self, exc, *ignored):
        try:
            if exc:
                print(self.serial.read_text(errors="replace")[-1800:], flush=True)
                if self.q.poll() is None:
                    self.screen("failure-"+self.medium)
        finally:
            if self.q.poll() is None:
                self.q.kill()
            self.q.wait()
    def call(self, verb, **kw):
        self.q.stdin.write(json.dumps({"execute":verb,"arguments":kw})+"\n")
        self.q.stdin.flush()
        while True:
            reply = json.loads(self.q.stdout.readline())
            if "error" in reply:
                raise RuntimeError(reply)
            if "return" in reply:
                return reply["return"]
    def key(self,*keys):
        for name in keys:
            self.call("human-monitor-command",**{"command-line":"sendkey "+name+" 55"})
            time.sleep(.22)
    def expect(self,text,timeout=24):
        end=time.monotonic()+timeout
        while time.monotonic()<end and self.q.poll() is None:
            if text in self.serial.read_text(errors="replace"):
                return
            time.sleep(.08)
        raise AssertionError(text)
    def screen(self,name):
        path=self.screens/(name+".png")
        self.call("screendump",filename=str(path),format="png")
        return digest(path)
    def select_install(self):
        self.key("i")
        self.expect("Select an empty")
        self.key("1")
        self.expect("Type INSTALL")
    def desktop(self):
        self.expect("handing off")
        time.sleep(4)
        a=self.screen(self.medium)
        self.key("meta_l")
        time.sleep(.6)
        b=self.screen(self.medium+"-start")
        assert a!=b, "Start menu unresponsive"
        self.key("esc")
    def open_store(self):
        self.key("meta_l",*(["down"]*7),"ret")
        time.sleep(.35)
        self.screen(self.medium+"-store")
    def app_cycle(self):
        self.open_store()
        self.key("i")
        time.sleep(.65)
        self.screen(self.medium+"-upgrade")
        self.key("ret")
        time.sleep(.45)
        start=self.screen(self.medium+"-elapsed")
        time.sleep(1.2)
        assert start!=self.screen(self.medium+"-elapsed2"), "Elapsed did not redraw"
        self.key("ctrl-w","up","up","i")
        time.sleep(.6)
        self.screen(self.medium+"-audio")
        self.key("up","up","i")
        time.sleep(.65)
        self.key("ret","f5")
        time.sleep(.4)
        self.screen(self.medium+"-counter")
        self.key("ret","alt-r","down","ret")
        time.sleep(2)
        self.screen(self.medium+"-tinycc")
        self.key("ret","alt-r","down","down","ret")
        time.sleep(2)
        self.screen(self.medium+"-x64")
        # Dismiss the run result and explicitly discard the unsaved sample.
        self.key("ret","ctrl-w","ret")
        if self.medium=="live":
            self.key("f3",*"app","spc",*"example","ret")
            time.sleep(1.2)
            self.screen("live-sandbox")
            self.key("spc","esc")
            self.key("f3",*"app","spc","c","ret")
            self.screen("live-c-source")
            self.key("alt-r","down","down","ret")
            time.sleep(2)
            running=self.screen("live-c-window")
            self.key("spc")
            time.sleep(.45)
            assert running!=self.screen("live-c-paused"), "C window ignored Space"
            self.key("ret")
            time.sleep(.45)
            self.screen("live-c-restarted")
            self.key("esc","ctrl-w","ret")
    def shutdown(self):
        self.key("meta_r","end","ret","right","ret")
        assert self.q.wait(timeout=12)==0
        messages=[json.loads(line) for line in self.q.stdout]
        assert any(m.get("event")=="SHUTDOWN" and m["data"]["reason"]=="guest-shutdown" for m in messages)
    def quit(self):
        self.call("quit")
        assert self.q.wait(timeout=10)==0

class PreparedDisk:
    """The install and update tests share the same occupied neighbour."""
    def __init__(self, root):
        self.disk = root / "test.img"
        self.fs = root / "target.img"
        self.volume = f"{self.disk}@@{MiB}"
        with self.disk.open("xb") as disk:
            disk.truncate(128 * MiB)
        run("sgdisk", "-o", "-n", "1:2048:+96M", "-t", "1:ef00", "-n", "2:0:+16M",
            "-t", "2:0700", str(self.disk))
        with self.fs.open("xb") as image:
            image.truncate(96 * MiB)
        run("mkfs.fat", "-F32", "-n", "NATIVEOS", str(self.fs))
        with self.disk.open("r+b") as disk, self.fs.open("rb") as image:
            disk.seek(MiB)
            shutil.copyfileobj(image, disk)
            disk.write(b"CANARY" * 100000)
        self.edges = self.edge_hashes()

    def edge_hashes(self):
        return digest(self.disk, 0, MiB), digest(self.disk, 97 * MiB)

    def verify(self):
        assert self.edge_hashes() == self.edges
        run("sgdisk", "-v", str(self.disk))
        with self.disk.open("rb") as disk, self.fs.open("wb") as image:
            disk.seek(MiB)
            for _ in range(96):
                image.write(disk.read(MiB))
        run("fsck.fat", "-n", str(self.fs))


def check(root):
    target = PreparedDisk(root)
    disk, vol = target.disk, target.volume
    before = digest(disk)
    with Guest(root,disk,"live") as g:
        g.expect("Live starts in")
        g.screen("chooser")
        g.key("ret")
        g.desktop()
        # Enter defaults to Cancel. The other Windows key must still open
        # Start for the confirmed guest shutdown.
        g.key("meta_l","end","ret","ret")
        time.sleep(.6)
        assert g.q.poll() is None, "Default power choice shut down the VM"
        if not args.power_only:
            g.app_cycle()
        g.shutdown()
    assert digest(disk)==before
    print("PASS Live CD, both Windows keys, default cancel, shutdown and unchanged internal disk",flush=True)
    if args.power_only:
        return
    with Guest(root,disk,"usb") as g:
        g.expect("Live starts in")
        g.select_install()
        g.key("esc")
        time.sleep(.4)
        g.key("u")
        g.expect("HTTPS unavailable")
        g.desktop()
        g.shutdown()
    assert digest(disk)==before
    print("PASS USB boot, cancelled install, offline HTTPS fallback and zero internal changes",flush=True)
    with Guest(root,disk,"install") as g:
        g.expect("Live starts in")
        g.select_install()
        g.screen("confirm")
        g.key(*"install")
        g.expect("Install verified",timeout=45)
        g.screen("installed-ok")
        g.quit()
    if firmware := os.environ.get("NATIVE_QUZ_FIRMWARE"):
        assert run("mtype","-i",vol,"::EFI/NativeOS/iwlwifi-QuZ-a0-jf-b0-77.ucode")==pathlib.Path(firmware).read_bytes()
    assert run("mtype","-i",vol,"::EFI/BOOT/BOOTX64.EFI")==iso.with_name("native.efi").read_bytes()
    assert run("mtype","-i",vol,"::workspace/native.cat")==pathlib.Path("packages/seed/native.cat").read_bytes()
    assert len(run("mtype","-i",vol,"::EFI/NativeOS/Volume.bin"))==56
    print("PASS installed EFI, catalogue and partition profile read back",flush=True)
    before=digest(disk)
    with Guest(root,disk,"occupied") as g:
        g.expect("Live starts in")
        g.key("i")
        g.expect("No eligible target")
        g.quit()
    assert digest(disk)==before
    print("PASS existing installation refused without disk changes",flush=True)
    with Guest(root,disk,"installed") as g:
        g.desktop()
        g.app_cycle()
        g.shutdown()
    folder="::workspace/.native-apps/tinycc/"
    compiler=run("mtype","-i",vol,folder+"compiler.pkg")
    assert compiler
    # Compare with the distribution object. The local compiler can generate
    # different valid code for the same source.
    seed=pathlib.Path("packages/seed/native.cat").read_bytes()
    assert seed[:8]==b"NCATv3\r\n" and int.from_bytes(seed[12:16],"little")==4
    offset=416
    for i,name in enumerate(("elapsed/v2/elapsed.o","counter/v1/counter.c",
                             "alc255/v1/preview.dat","hdafilter/v1/preview.haf")):
        end=offset+int.from_bytes(seed[76+i*80:80+i*80],"little")
        assert offset<end<=len(seed)
        content=seed[offset:end]
        assert run("mtype","-i",vol,"::workspace/.native-apps/"+name)==content
        offset=end
    assert offset==len(seed)
    print("PASS four installed packages including the automatic filter dependency match the catalogue",flush=True)
    with Guest(root,disk,"installed") as g:
        g.desktop()
        g.open_store()
        g.key("ret")
        time.sleep(1.25)
        g.screen("reopened")
        g.key("ctrl-w","up","delete")
        time.sleep(.5)
        g.screen("tinycc-removed")
        g.shutdown()
    # Check the actual volume again *after* a full boot with no Store action.
    with Guest(root,disk,"installed") as g:
        g.desktop()
        g.shutdown()
    assert not run("mdir","-b","-i",vol,folder).strip()
    with Guest(root,disk,"installed") as g:
        g.desktop()
        g.open_store()
        g.key("up","i")
        time.sleep(1.5)
        g.screen("tinycc-restored")
        g.shutdown()
    assert run("mtype","-i",vol,folder+"compiler.pkg")==compiler
    print("PASS TinyCC removal survives cold boot and offline reinstall matches exactly",flush=True)
    target.verify()
    print("PASS boot from installed NVMe, desktop, shutdown and untouched neighboring partition",flush=True)

if __name__=="__main__":
    with tempfile.TemporaryDirectory() as root:
        check(pathlib.Path(root))
