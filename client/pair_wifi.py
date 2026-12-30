"""Create a new, independent Wi-Fi update pair on a blank FAT32 volume."""
import argparse
import os
from pathlib import Path
import secrets
import shutil

from cryptography.hazmat.primitives import serialization as fmt
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

import update

PLACEHOLDER = b"OptiPlexLab-pair-key-v1".ljust(32, b"\0")


def create(bundle, target, lab):
    if lab.exists() or (target / "EFI").exists() or (target / "workspace").exists():
        raise FileExistsError("Existing pair, EFI or workspace. No files replaced.")
    native = update.image(bundle / "Native.efi", wifi=True)
    menu = (bundle / "Menu.efi").read_bytes()
    if menu.count(PLACEHOLDER) != 1:
        raise ValueError("Expected the unsigned pairing template")
    client, host, signing = (Ed25519PrivateKey.generate() for _ in range(3))
    console = host.private_bytes_raw() + client.public_key().public_bytes_raw()
    lab.mkdir(parents=True, mode=0o700)
    (lab / "lab_ed25519").write_bytes(client.private_bytes(
        fmt.Encoding.PEM, fmt.PrivateFormat.OpenSSH, fmt.NoEncryption()))
    (lab / "update.key").write_bytes(signing.private_bytes_raw())
    if os.name != "nt":
        (lab / "lab_ed25519").chmod(0o600)
        (lab / "update.key").chmod(0o600)
    host_key = host.public_key().public_bytes(fmt.Encoding.OpenSSH, fmt.PublicFormat.OpenSSH)
    (lab / "known_hosts").write_bytes(b"optiplex-wifi " + host_key + b"\n")
    boot = target / "EFI/BOOT"
    files = target / "EFI/OptiPlexLab"
    files.mkdir(parents=True)
    boot.mkdir()
    shutil.copytree(bundle / "firmware", target / "workspace/firmware")
    shutil.copyfile(bundle / "Motion.bin", files / "Motion.bin")
    (files / "Native.efi").write_bytes(native)
    (files / "Native.sig").write_bytes(signing.sign(native))
    (files / "Lab.id").write_bytes(secrets.token_bytes(16))
    (files / "Console.key").write_bytes(console)
    (files / "Console.sig").write_bytes(signing.sign(console))
    # Write the removable boot entry last. The private signing key stays on Windows.
    paired = menu.replace(PLACEHOLDER, signing.public_key().public_bytes_raw())
    (boot / "BOOTX64.EFI").write_bytes(paired)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("drive", type=Path, nargs="?")
    args = parser.parse_args()
    if not args.drive:
        letter = input("Letra do pendrive FAT32 dedicado (exemplo E) > ").strip().upper()
        if len(letter) != 1 or letter not in "ABCDEFGHIJKLMNOPQRSTUVWXYZ":
            raise SystemExit("Letra invalida")
        args.drive = Path(letter + ":\\")
    target = args.drive.resolve(strict=True)
    if os.name != "nt" or target.parent != target or target.drive.lower() == os.environ["SystemDrive"].lower():
        raise SystemExit("Choose a dedicated removable drive root, for example E:\\")
    import ctypes
    fs = ctypes.create_unicode_buffer(64)
    kernel = ctypes.windll.kernel32
    if (kernel.GetDriveTypeW(str(target)) != 2 or
            not kernel.GetVolumeInformationW(str(target), None, 0, None, None, None, fs, len(fs))
            or fs.value != "FAT32"):
        raise SystemExit("A removable FAT32 volume is required. No disk was formatted.")
    if shutil.disk_usage(target).free < 64 * 1024**2:
        raise SystemExit("At least 64 MiB of free space is required")
    create(Path(__file__).resolve().parent / "bundle", target,
           Path(os.environ["LOCALAPPDATA"]) / "OptiPlexLab/Wireless")
    print("Paired. Safely eject the USB drive and boot the Dell from it.")
