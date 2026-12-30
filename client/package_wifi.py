"""Package the paired USB loader, Native and Intel firmware. Never include keys."""
from pathlib import Path
import argparse
import hashlib
from zipfile import ZipFile, ZIP_DEFLATED

import update

here = Path(__file__).resolve().parent
source = here.parent / "source"
firmware = ["iwlwifi-8265-36.ucode", "iwlwifi-QuZ-a0-jf-b0-77.ucode",
            "firmware-iwlwifi.copyright", "LICENCE.iwlwifi_firmware"]


def package(images, output):
    files = {name: (here / name).read_bytes() for name in ["update.py", "dell_switch.py", "pair_wifi.py", "LEIA-ME.txt"]}
    files["bundle/Native.efi"] = update.image(source / "native/build/dell-debug/native.efi", wifi=True)
    files["bundle/Menu.efi"] = (source / "menu/build/paired/menu.efi").read_bytes()
    if files["bundle/Menu.efi"].count(b"OptiPlexLab-pair-key-v1".ljust(32, b"\0")) != 1:
        raise ValueError("Expected unpaired menu template")
    files["bundle/Motion.bin"] = (source / "menu/build/Motion.bin").read_bytes()
    for name in firmware:
        files["bundle/firmware/" + name] = (images / name).read_bytes()
    for name, command in [("Parear", "pair_wifi.py"), ("Monitor", "update.py --wifi --watch")]:
        files[name + ".cmd"] = ('@echo off\r\ncd /d "%~dp0"\r\npython ' + command + '\r\npause\r\n').encode()
    files["SHA256SUMS"] = "".join(hashlib.sha256(v).hexdigest() + "  " + k + "\n"
                                   for k, v in files.items()).encode()
    with ZipFile(output, "w", compression=ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)
    with ZipFile(output) as z:
        if z.testzip() is not None:
            raise ValueError("Corrupt archive")
    print(output, output.stat().st_size)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    package(args.images, args.output)
