"""Prepare a reversible menu migration on the workstation. Never writes the USB."""
from hashlib import sha256
from pathlib import Path
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

from pair_wifi import PLACEHOLDER


def stage(lab, old, template):
    previous = sha256(old).hexdigest()
    if previous != (lab/"loader.sha256").read_text().strip():
        raise ValueError("Unexpected current menu")
    if (template.count(PLACEHOLDER) != 1 or "DellNext".encode("utf-16le") not in template
            or "ProjectOS.efi".encode("utf-16le") not in template):
        raise ValueError("Expected an unpaired dual menu with switch support")
    key = Ed25519PrivateKey.from_private_bytes((lab/"update.key").read_bytes()).public_key()
    public = key.public_bytes_raw()
    if old.count(public) != 1:
        raise ValueError("The current menu belongs to a different pair")
    new = template.replace(PLACEHOLDER, public)
    digest = sha256(new).hexdigest()
    if new == old:
        raise ValueError("Already installed")
    folder = lab/"migration"/digest
    folder.mkdir(parents=True, exist_ok=True)
    for name, data in (("previous.efi",old), ("candidate.efi",new),
                       ("previous.sha256",previous.encode()), ("candidate.sha256",digest.encode())):
        path = folder/name
        if not path.exists():
            with path.open("xb") as stream:
                stream.write(data)
        if path.read_bytes() != data:
            raise ValueError("Staging readback mismatch: " + name)
    return folder


if __name__ == "__main__":
    import sys
    root = Path(__file__).resolve().parents[1]
    sys.path.insert(0, str(root))
    from dell import LAB, paired_disk
    disk = paired_disk()
    if not disk:
        raise SystemExit("Paired drive missing")
    print(stage(LAB, (disk/"EFI/BOOT/BOOTX64.EFI").read_bytes(),
                (root/"source/menu/build/dual/menu.efi").read_bytes()))
