import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import time
import unittest
from unittest.mock import Mock, patch

import dell_switch as bridge


class Switch(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        folder = Path(temp.name)
        env = patch.multiple(bridge, LAB=folder, JOB=folder/"switch.json")
        env.start()
        self.addCleanup(env.stop)
        self.job = dict(id="ab"*16, to="P", until=time.time()+20, phase="go")
        self.token = bytes.fromhex(self.job["id"])+bytes(4)
        self.save()

    def save(self):
        bridge.JOB.write_text(json.dumps(self.job))

    def test_signed_project(self):
        tools = Path(os.environ.get("PROJECTOS_TOOLS", Path(__file__).resolve().parents[2]/"ProjectOS/tools"))
        if not (tools/"deploy.py").is_file():
            self.skipTest("ProjectOS unavailable")
        sys.path.insert(0, str(tools))
        import deploy
        remote = deploy.Remote(bridge.LAB/"test.efi", bytes(range(32)))
        def packet(kind, token, valid=True):
            data = struct.pack("!4s16sI20s", kind, b"n"*16, 1, token)
            result = remote.reply(data+(remote.sign(data) if valid else bytes(20)), ("127.0.0.1",41772))
            if result:
                self.assertEqual(remote.sign(result[:44]), result[44:])
                return result[:4]
        with patch.object(deploy,"bridge",bridge):
            self.assertIsNone(packet(b"TRY1", self.token, False))
            self.assertEqual(packet(b"TRY1", bytes(20)), b"ACK1")
            self.assertEqual(packet(b"TRY1", self.token), b"CMT1")
            self.assertFalse(bridge.event(self.job, "confirmed", False))
            packet(b"DON1", self.token)
            self.assertTrue(bridge.event(self.job, "confirmed", False))
            self.job["to"]="O"
            self.save()
            self.assertEqual(packet(b"RUN1",bytes(20)),b"PRB1")
            self.assertEqual(packet(b"ECO1",bytes(20)),b"ACK1")
            self.assertEqual(packet(b"ECO1",self.token),b"SWO1")
            self.job["phase"]="wait"
            self.save()
            self.assertEqual(packet(b"ECO1",self.token),b"ACK1")

    def test_ssh(self):
        dell = Mock()
        board = ("DellBoot1 73 "+"00"*16+"\nLabUpdate1 1 12345678 0\n").encode()
        dell.run.return_value = board
        bridge.native(dell,self.job)
        bridge.native(dell,self.job)
        self.assertEqual(dell.run.call_count,3)
        self.assertEqual(dell.run.call_args_list[1].args[0],"dell P"+"ab"*16+"\nexit")
        self.job.update(to="O",phase="wait")
        self.save()
        dell.run.side_effect=[board.replace(b"73",b"84"),board.replace(b"73",b"84").replace(b"00"*16,b"ab"*16),b"DellAccepted1"]
        bridge.native(dell,self.job)
        self.assertFalse(bridge.event(self.job,"confirmed",False))
        bridge.native(dell,self.job)
        self.assertTrue(bridge.event(self.job,"confirmed",False))

    def test_radio_report_after_issue(self):
        import zlib
        path = bridge.LAB/"ProjectOS.log"
        prefix = b"LAST_NATIVE PREVIOUS DellRadio1 crc=%08x " % zlib.crc32(b"image")
        old = prefix + b"status=UEFI entry\n"
        path.write_bytes(old + prefix + b"ws=0 aps=4 status=OK\n")
        self.assertIsNone(bridge.last_native(len(old), b"other"))
        self.assertEqual(bridge.last_native(len(old), b"image"), "ws=0 aps=4 status=OK")

    def test_expired_or_torn(self):
        with patch.object(time,"time",return_value=self.job["until"]):
            self.assertIsNone(bridge.read_job())
        bridge.JOB.write_text("{")
        self.assertIsNone(bridge.read_job())

    def test_staging(self):
        import hashlib
        import stage_dual
        key = stage_dual.Ed25519PrivateKey.generate()
        old = b"old" + key.public_key().public_bytes_raw()
        template = Path(__file__).resolve().parents[1]/"source/menu/build/dual/menu.efi"
        data = template.read_bytes() if template.exists() else (
            b"test" + stage_dual.PLACEHOLDER + "DellNext ProjectOS.efi".encode("utf-16le"))
        (bridge.LAB/"loader.sha256").write_text(hashlib.sha256(old).hexdigest())
        (bridge.LAB/"update.key").write_bytes(key.private_bytes_raw())
        folder = stage_dual.stage(bridge.LAB,old,data)
        self.assertEqual((folder/"previous.efi").read_bytes(),old)
        self.assertEqual((folder/"candidate.efi").read_bytes().count(old[3:]),1)
        with self.assertRaises(ValueError):
            stage_dual.stage(bridge.LAB,old+b"!",data)

    def test_controller(self):
        bridge.JOB.unlink()
        for source,target,expected in (("O","O","already_active"),("P","O","confirmed"),
                                       ("O","P","confirmed"),("P","O","rollback_confirmed"),
                                       ("O","P","unknown"),("O","P","monitor_missing")):
            clock = [0]
            def tick(duration):
                clock[0] += duration
                job = bridge.read_job()
                if not job or expected == "monitor_missing":
                    return
                if job["phase"] == "probe":
                    for name in ("readyO","readyP",source):
                        bridge.event(job,name)
                elif job["phase"] == "go":
                    bridge.event(job,"issued")
                elif job["phase"] == "wait":
                    bridge.event(job,"trial")
                    if expected == "confirmed":
                        bridge.event(job,"confirmed")
                elif job["phase"] == "recover" and expected != "unknown":
                    bridge.event(job,source)
            with patch.object(time,"sleep",tick), patch.object(time,"monotonic",lambda:clock[0]), \
                    patch.object(time,"time",lambda:clock[0]):
                if expected in ("confirmed","already_active"):
                    bridge.switch(target)
                else:
                    with self.assertRaises(SystemExit):
                        bridge.switch(target)
            self.assertEqual(json.loads((bridge.LAB/"switch.log").read_text().splitlines()[-1])["state"],expected)
            self.assertFalse(bridge.JOB.exists())

    def test_unattended_diagnostic(self):
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
        import zlib
        (bridge.LAB/"update.key").write_bytes(Ed25519PrivateKey.generate().private_bytes_raw())
        (bridge.LAB/"Lab.id").write_bytes(bytes(16))
        data = b"MZ"+bytes(510)
        dell = Mock()
        for stale in (True, False):
            clock = [0]
            def tick(duration):
                clock[0] += duration
                job = bridge.read_job()
                if not job:
                    return
                if job["phase"] == "probe":
                    for name in ("readyO","readyP","P"):
                        bridge.event(job,name)
                elif job["phase"] == "stage":
                    bridge.event(job,"staged")
                elif job["phase"] == "go":
                    bridge.event(job,"issued")
                elif job["phase"] == "wait" and not bridge.event(job,"reported",False):
                    dell.run.return_value = ("DellBoot1 84 %s\nLabUpdate1 2 %08x 1\n" %
                                             (job["id"], job["crc"])).encode()
                    bridge.native(dell,job)
                    bridge.event(job,"reported")
                    tx = "00"*16 if stale else job["id"]
                    with (bridge.LAB/"ProjectOS.log").open("a") as stream:
                        print("LAST_NATIVE PREVIOUS DellRadio1 crc=%08x tx=%s aps=3" %
                              (zlib.crc32(data),tx),file=stream)
                elif job["phase"] == "recover":
                    bridge.event(job,"P")
            with patch.object(time,"sleep",tick), patch.object(time,"monotonic",lambda:clock[0]), \
                    patch.object(time,"time",lambda:clock[0]):
                if stale:
                    with self.assertRaises(SystemExit):
                        bridge.switch("O",data,diagnose=True)
                else:
                    bridge.switch("O",data,diagnose=True)
            end = json.loads((bridge.LAB/"switch.log").read_text().splitlines()[-1])
            self.assertEqual(end["state"],"source_online" if stale else "diagnostic_returned")
            self.assertTrue(end["native_ssh"])
            dell.transfer.assert_not_called()
            self.assertEqual(dell.run.call_args.args[0], "board\nexit")

    def test_rescue_requires_connected_authorized_trial(self):
        for ssh, report in [(False,"ip=1 ws=1"),(True,"ip=0 ws=1")]:
            with patch.object(bridge,"switch",return_value=dict(native_ssh=ssh,last_native=report)) as run:
                with self.assertRaises(SystemExit):
                    bridge.rescue(b"efi")
                self.assertEqual(run.call_count,1)
        with patch.object(bridge,"switch",return_value=dict(native_ssh=True,last_native="ip=1 ws=1")) as run:
            bridge.rescue(b"efi")
            first,second = run.call_args_list
            self.assertTrue(first.kwargs["diagnose"])
            self.assertEqual(first.kwargs["prepare"],second.kwargs["transaction"])
            self.assertEqual(first.args,second.args)

    def test_recovery(self):
        import hashlib
        import zlib
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
        tools = Path(__file__).resolve().parents[2]/"ProjectOS/tools"
        if not (tools/"deploy.py").is_file():
            self.skipTest("ProjectOS unavailable")
        sys.path.insert(0,str(tools))
        import deploy
        key = Ed25519PrivateKey.generate()
        (bridge.LAB/"Lab.id").write_bytes(bytes(range(16)))
        (bridge.LAB/"update.key").write_bytes(key.private_bytes_raw())
        data = b"MZ"+bytes(1024)
        self.job.update(to="O",image=hashlib.sha256(data).hexdigest(),phase="stage")
        self.save()
        payload = bytes(range(16))+self.token[:16]+key.sign(data)+data
        path = bridge.LAB/(self.job["id"]+".bundle")
        path.write_bytes(payload)
        remote = deploy.Remote(bridge.LAB/"test.efi",bytes(range(32)))
        def message(kind,digest):
            msg = struct.pack("!4s16sI20s",kind,b"n"*16,1,digest)
            return remote.reply(msg+remote.sign(msg),("127.0.0.1",41772))
        with patch.object(deploy,"bridge",bridge):
            self.assertEqual(message(b"RUN1",bytes(20))[:4],b"RST1")
            self.assertEqual(message(b"ASK1",bytes(20))[:4],b"OPT1")
            message(b"STG1", bytes(20))
            self.assertFalse(bridge.event(self.job,"staged",False))
            message(b"STG1",remote.sign(payload))
            self.assertTrue(bridge.event(self.job,"staged",False))
        self.job.update(phase="wait")
        self.save()
        dell = Mock()
        before = self.job.copy()
        def fetch(name):
            self.job["until"] += 1
            self.save()
            if name == "Live.bin":
                return struct.pack("<IIII",0x3155504c,2,len(data),zlib.crc32(data))
            return data if name.endswith(".efi") else key.sign(data)
        dell.fetch.side_effect = fetch
        board = ("DellBoot1 84 "+self.job["id"]+"\nLabUpdate1 2 %08x 1\n"%zlib.crc32(data)).encode()
        self.job.update(prepare="cd"*16,diagnose=True)
        self.save()
        dell.run.side_effect=[board,b"LiveQueued1"]
        bridge.native(dell,self.job.copy())
        self.assertTrue(bridge.event(self.job,"ssh",False))
        self.assertFalse(bridge.event(self.job,"confirmed",False))
        self.assertEqual(dell.run.call_args.args[0],"dell L"+"cd"*16+"\nexit")
        self.job=before.copy()
        self.save()
        dell.run.side_effect=[board]
        dell.fetch.side_effect=lambda name: b"bad" if name=="Live.bin" else fetch(name)
        bridge.native(dell,before)
        self.assertFalse(bridge.event(self.job,"confirmed",False))
        dell.fetch.side_effect=fetch
        dell.run.side_effect=[board,b"DellAccepted1"]
        bridge.native(dell,before)
        dell.transfer.assert_not_called()
        self.assertEqual(dell.fetch.call_args.args,("Live.bin",))
        self.assertTrue(bridge.event(self.job,"confirmed",False))
        path.write_bytes(payload[:-1])
        self.assertIsNone(bridge.bundle(self.job))
