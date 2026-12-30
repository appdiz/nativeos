#!/bin/bash
set -eu
cd "$(dirname "$0")"
# The product is the Live/Install ISO. Only explicit EFI targets stop at
# the linker. Keep debug objects away from the portable release directory.
profile=()
case "$#:${1:-}" in
  0:) exec bash media/pack.sh ;;
  1:--efi-only) D=${BUILD_DIR:-build/portable}; profile=(-DNATIVE_PORTABLE=1) ;;
  1:--dell-debug) D=${BUILD_DIR:-build/dell-debug} ;;
  *) echo "Usage: bash build.sh [--efi-only | --dell-debug]" >&2; exit 2 ;;
esac
P=${EFI_PREFIX:-/usr}
I="$P/include/efi"
L="$P/lib"
mkdir -p "$D"
bash version.sh "$D"
bash apps/build.sh "$D"
if [[ ${NATIVE_TINYCC:-1} == 1 ]]; then
    bash dev/tiny/build.sh "$D"
    profile+=(-DNATIVE_TINYCC=1)
fi
bash network/https/build.sh "$D"
export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$PWD/build/cargo}"
export RUSTFLAGS="-Cno-redzone=y -Crelocation-model=pic -Cforce-frame-pointers=y"
cargo build --manifest-path services/console/Cargo.toml --locked --release
freestanding=(-mno-red-zone -fpic -ffreestanding)
radio=()
if [[ $1 == --efi-only && ${NATIVE_QUZ:-1} == 1 ]]; then
    profile+=(-DNATIVE_QUZ)
    radio+=("$D/quz.o")
    g++ -std=c++17 -O2 "${freestanding[@]}" -fno-stack-protector -fno-exceptions -fno-rtti \
        -Wall -Wextra -Werror -c drivers/wifi/quz/transport.cpp -o "$D/quz.o"
fi
gcc "${freestanding[@]}" -O2 -c core/runtime.c -o "$D/runtime.o"
bash filesystem/ntfs/build.sh "$D/nt.o"
for unit in filesystem/fatfs/ff filesystem/workspace; do
  # Only the linked file operations are needed in this standalone image.
  gcc "${profile[@]}" "${freestanding[@]}" -fno-stack-protector -O2 \
    -ffunction-sections -fvisibility=hidden -c "$unit.c" -o "$D/${unit##*/}.o"
done
native_flags=("${freestanding[@]}" -fno-stack-protector -O3 -Wall -Wextra -Werror)
for unit in worker simd; do
  gcc "${native_flags[@]}" -c "core/cpu/$unit.c" -o "$D/$unit.o"
done
for unit in core/cpu/speed core/interrupts/irq boot/stack; do
  gcc -c "$unit.S" -o "$D/${unit##*/}.o"
done
name=native
gcc "${native_flags[@]}" "${profile[@]}" -I. -I"$D" -I"$I" -I"$I/x86_64" -DGNU_EFI_USE_MS_ABI -fshort-wchar \
  -fno-stack-check -maccumulate-outgoing-args -fdata-sections -g -c "$name.c" -o "$D/$name.o"
# The ELF is a link intermediate. Nothing imports from the EFI image.
# Keep local names in the debug file and drop the unused export table.
echo '{ local: *; };' > "$D/private.map"
ld --version-script="$D/private.map" -nostdlib -znocombreloc -T "$L/elf_x86_64_efi.lds" -shared -Bsymbolic \
  --gc-sections --no-undefined --wrap=memcpy "$L/crt0-efi-x86_64.o" "$D/$name.o" "${radio[@]}" "$D/runtime.o" "$D/stack.o" "$D/speed.o" "$D/worker.o" "$D/simd.o" "$D/irq.o" "$D/ff.o" "$D/workspace.o" "$D/nt.o" "$CARGO_TARGET_DIR/release/liblabconsole.a" "$D/https.o" "$D/libbearssl.a" -L"$L" -lefi -lgnuefi -o "$D/$name.so"
# Keep the full symbols in native.so for debugging, outside the boot image.
objcopy --strip-all -j .text -j .sdata -j .data -j .dynamic -j .dynsym -j .rel -j .rela -j .reloc \
  -j .rodata -j .dynstr --output-target=efi-app-x86_64 "$D/$name.so" "$D/$name.efi"
file "$D/$name.efi"
