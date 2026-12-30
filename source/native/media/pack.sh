#!/bin/bash
# Build a single dual-use UEFI image. Optical and USB boot use the same
# FAT partition. The allowlist deliberately excludes private provisioning.
set -euo pipefail
cd "$(dirname "$0")/.."
out=${BUILD_DIR:-build/portable}
case "$#:${1:-}" in
    0:) BUILD_DIR="$out" bash build.sh --efi-only ;;
    1:--pack-only) ;;
    *) echo "Usage: bash media/pack.sh [--pack-only]" >&2; exit 2 ;;
esac
test -f "$out/native.efi"
test -s packages/seed/native.cat
python3 -B packages/catalog.py verify packages/seed/native.cat
cmp packages/seed/native.cat ../../docs/catalog/native.cat
grep -aq NATIVE01 "$out/native.efi" || { echo 'Expected the portable EFI profile'; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
# Sign the final PE before generating a release manifest. Never add
# private keys or signing credentials to the ISO staging directory.
if [[ -n ${NATIVE_SB_KEY:-} || -n ${NATIVE_SB_CERT:-} ]]; then
    : "${NATIVE_SB_KEY:?Set both NATIVE_SB_KEY and NATIVE_SB_CERT}"
    : "${NATIVE_SB_CERT:?Set both NATIVE_SB_KEY and NATIVE_SB_CERT}"
    if [[ ${1:-} == --pack-only ]]; then
        echo "Pack-only keeps the signed EFI unchanged. Unset NATIVE_SB_KEY and NATIVE_SB_CERT." >&2
        exit 1
    fi
    sbsign --key "$NATIVE_SB_KEY" --cert "$NATIVE_SB_CERT" --output "$tmp/boot.efi" "$out/native.efi"
    cp "$tmp/boot.efi" "$out/native.efi"
fi
img="$tmp/esp.img"
mkdir "$tmp/iso"
# Size the shared USB/optical partition from the actual release. With 1 KiB
# clusters, 5 MiB keeps even a wallpaper-free image above the FAT16 minimum.
# Allow 256 KiB for both FATs, directories, the catalogue and update record.
wall=${NATIVE_WALLPAPER:-build/Alpine.bgrx}
payload=$(stat -c %s "$out/native.efi")
if [[ -n ${NATIVE_QUZ_FIRMWARE:-} ]]; then
    test "$(sha256sum < "${NATIVE_QUZ_FIRMWARE:-}" | cut -d' ' -f1)" = 9bcef13f878c4d3310281fb155c409a8c0ae236a689fa7c7810bce225c88650d || { echo "Invalid QuZ API 77 firmware" >&2; exit 1; }
    payload=$((payload+1322980))
fi
if [[ -f "$wall" ]]; then
    [[ $(stat -c %s "$wall") == 8294400 ]]
    payload=$((payload+8294400))
fi
# mkfs.fat takes KiB. Round the payload up to a 64 KiB boundary.
kib=$(((payload+65535)/65536*64+256))
mkfs.fat -C --invariant -F16 -s 2 -n NATIVELIVE "$img" "$((kib<5120?5120:kib))" >/dev/null
mmd -i "$img" ::EFI ::EFI/BOOT ::EFI/NativeOS
mcopy -i "$img" "$out/native.efi" ::EFI/BOOT/BOOTX64.EFI
if [[ -n ${NATIVE_UPDATE_MANIFEST:-} ]]; then
    python3 -B media/update.py verify "$out/native.efi" "$NATIVE_UPDATE_MANIFEST"
    mcopy -i "$img" "$NATIVE_UPDATE_MANIFEST" ::EFI/NativeOS/Update.sig
fi
if [[ -n ${NATIVE_QUZ_FIRMWARE:-} ]]; then
    mcopy -i "$img" "$NATIVE_QUZ_FIRMWARE" ::EFI/NativeOS/iwlwifi-QuZ-a0-jf-b0-77.ucode
fi
mcopy -i "$img" packages/seed/native.cat ::EFI/NativeOS/Native.cat
printf NATIVE21 > "$tmp/Live.txt"
mcopy -i "$img" "$tmp/Live.txt" ::EFI/NativeOS/
if [[ -f "$wall" ]]; then mcopy -i "$img" "$wall" ::EFI/NativeOS/Alpine.bgrx; fi
fsck.fat -n "$img"
cp media/README.md "$tmp/iso/README.TXT"
cp media/updates.md "$tmp/iso/updates.md"
mkdir "$tmp/iso/partition"
cp media/partition/{README.md,resize.py} "$tmp/iso/partition/"
mkdir "$tmp/iso/licenses"
cp network/https/BearSSL-LICENSE.txt "$tmp/iso/licenses/BearSSL.txt"
cp dev/tiny/vendor/COPYING "$tmp/iso/licenses/TinyCC.txt"
# Ship the compiler sources and guest linker scripts with the image.
tar --sort=name --mtime=@0 --owner=0 --group=0 -czf "$tmp/iso/TinyCC-source.tar.gz" \
    dev/examples/{window,edu,pch,sata,pci}.c dev/tiny/vendor \
    dev/tiny/{include/native.h,include/driver.h,config.h,guest.c,guest.ld,nxlink.h,runtime.h,build.sh,pack.py,unpack.h,README.md}
xorriso -as mkisofs -quiet -R -J -V NATIVEOS -o "$tmp/NativeOS.iso" \
  -append_partition 2 0xef "$img" -appended_part_as_gpt \
  -e --interval:appended_partition_2:all:: -no-emul-boot "$tmp/iso"
cp "$tmp/NativeOS.iso" "$out/NativeOS.iso"
(cd "$out" && sha256sum NativeOS.iso native.efi >SHA256SUMS && cat SHA256SUMS)
