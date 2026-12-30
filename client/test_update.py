from pathlib import Path
import tempfile
import unittest
import zlib

import update


class FakeDell(update.Dell):
    def __init__(self):
        self.files = {}
        self.boot = (0, 0, 0)
        self.reboots = 0

    def status(self):
        return self.boot

    def fetch(self, name, upload=None):
        if upload is not None:
            self.files[name] = upload
        return self.files[name]

    def run(self, commands):
        assert commands == "reboot"
        self.reboots += 1
        raise ConnectionError("reset")


class Tests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.pending = Path(folder.name) / "Pending.bin"
        self.dell = FakeDell()

    def apply(self, data=b"one"):
        return update.update(self.dell, data, self.pending)

    def test_reset_and_reconnect(self):
        d = self.dell
        with self.assertRaises(ConnectionError):
            self.apply()
        self.assertEqual(self.apply(), "waiting for trial")
        self.assertEqual(d.reboots, 1)
        self.assertNotIn("Live.bin", d.files)
        d.boot = (1, zlib.crc32(b"one"), 1)
        marker = d.files.pop("Try.bin")
        self.assertEqual(self.apply(), "confirmed")
        self.assertEqual(d.files["Live.bin"], marker)
        self.assertEqual(self.apply(), "confirmed")
        with self.assertRaises(ConnectionError):
            self.apply(b"two")
        self.assertEqual(d.files["LabA.efi"], b"one")
        self.assertEqual(d.files["LabB.efi"], b"two")
        self.assertEqual(d.reboots, 2)
        self.assertNotIn("Native.efi", d.files)

    def test_bad_readback(self):
        with self.assertRaises(ConnectionError):
            self.apply()
        self.dell.boot = (1, zlib.crc32(b"one"), 1)
        self.dell.files["LabA.efi"] = b"bad"
        with self.assertRaises(ValueError):
            self.apply()
        with self.assertRaises(ValueError):
            self.apply(b"changed")
        self.assertNotIn("Live.bin", self.dell.files)

    def test_signed_wifi_update(self):
        d = self.dell
        with self.assertRaises(ConnectionError):
            update.update(d, b"one", self.pending, bytes(64))
        self.assertEqual(d.files["LabA.sig"], bytes(64))
        self.assertNotIn("Live.bin", d.files)

    def test_discovery(self):
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
        k = Ed25519PrivateKey.generate()
        host = k.public_key()
        data = b"LabWifi1" + bytes([192, 168, 1, 3])
        packet = data + k.sign(data)
        peer = ("192.168.1.3", 41773)
        self.assertEqual(update.notice_address(packet, peer, host), peer[0])
        self.assertIsNone(update.notice_address(packet, ("192.168.1.4", 41773), host))
        self.assertIsNone(update.notice_address(packet[:-1], peer, host))
        self.assertIsNone(update.notice_address(data + bytes(64), peer, host))

    def test_invalid_efi(self):
        self.pending.write_bytes(b"MZ" + bytes(510))
        with self.assertRaises(ValueError):
            update.image(self.pending)


if __name__ == "__main__":
    unittest.main()
