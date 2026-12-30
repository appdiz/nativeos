import base64
import hashlib
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ed25519,x25519
import enroll

def fixture(folder):
    ticket=bytes([2])*16
    seed=hashlib.sha256(enroll.DOMAIN+bytes([1])*32+ticket).digest()
    pk=x25519.X25519PrivateKey.from_private_bytes(seed).public_key().public_bytes_raw()
    host=ed25519.Ed25519PrivateKey.from_private_bytes(bytes([3])*32)
    signed=pk+host.sign(enroll.DOMAIN+ticket+pk)
    pin=host.public_key().public_bytes(serialization.Encoding.OpenSSH,serialization.PublicFormat.OpenSSH)
    with tempfile.TemporaryDirectory() as tmp, patch.object(enroll.bridge,"LAB",Path(tmp)):
        (Path(tmp)/"known_hosts").write_bytes(b"optiplex-wifi "+pin)
        args=[b"UnitTest",b"test pass",b"test master 12"]
        packet=enroll.seal(ticket+signed,*args)
        with unittest.TestCase().assertRaises(InvalidSignature):
            enroll.seal(bytes(16)+signed,*args)
        with unittest.TestCase().assertRaises(ValueError):
            enroll.seal(ticket+signed,args[0],b"short",args[2])
    assert len(packet)==201 and all(s not in packet for s in args)
    (folder/"offer").write_bytes(base64.b64encode(signed))
    (folder/"packet").write_bytes(packet)
    (folder/"payload").write_bytes(args[0].ljust(33,b"\0")+hashlib.pbkdf2_hmac("sha1",args[1],args[0],4096,32))

class Enrollment(unittest.TestCase):
    def test_reconnect(self):
        yes=dict(native_ssh=True,last_native=" prof=A ip=1 ws=1 ")
        no=dict(native_ssh=False,last_native=" prof=N ip=0 ws=1 ")
        with patch.object(enroll.bridge,"switch",side_effect=[yes,yes,yes]) as switch:
            enroll.check_boots(enroll.MARK,bytes(201))
            self.assertEqual(switch.call_count,3)
            for call in switch.call_args_list[1:]:
                self.assertEqual(call.args[1],enroll.MARK)
                self.assertTrue(call.kwargs["diagnose"])
        with patch.object(enroll.bridge,"switch",return_value=no) as switch:
            with self.assertRaises(SystemExit):
                enroll.check_boots(enroll.MARK,bytes(201))
            self.assertEqual(switch.call_count,1)

    def test_transfer(self):
        with tempfile.TemporaryDirectory() as tmp:
            fixture(Path(tmp))
            img=enroll.patch(enroll.MARK,(Path(tmp)/"packet").read_bytes())
            self.assertEqual(img[31],2)
            with self.assertRaises(ValueError):
                enroll.patch(img)
