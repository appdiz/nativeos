#!/bin/bash
# OVMF test on an isolated ESP, with a tiny EFI child reporting the menu handoff.
set -eu
cd "$(dirname "$0")"
t=$(mktemp -d)
trap 'rm -rf -- "$t"' EXIT
mkdir "$t/menu"
cp -r ../display ../efi "$t/"
cp build.sh ../native/boot/switch.h "$t/menu/"
cat > "$t/menu/menu.c" <<'EOF'
#include <efi.h>
#include <efilib.h>
#include "../display/metrics.h"
#include "switch.h"
EFI_STATUS efi_main(EFI_HANDLE h, EFI_SYSTEM_TABLE *sys){
    InitializeLib(h,sys);
    EFI_LOADED_IMAGE *li=NULL;
    if(EFI_ERROR(BS->HandleProtocol(h,&LoadedImageProtocol,(VOID**)&li))||
       !li)return EFI_LOAD_ERROR;
    EFI_FILE_HANDLE root=LibOpenRoot(li->DeviceHandle),op=NULL;
    if(root&&!EFI_ERROR(root->Open(root,&op,L"\\Op.bin",EFI_FILE_MODE_READ,0))){
        UINT8 c=0;
        UINTN n=1;
        if(EFI_ERROR(op->Read(op,&n,&c))||n!=1||!dell_read(L"DellBoot",6,&dell_session))
            return EFI_DEVICE_ERROR;
        op->Close(op);
        if(dell_session.os!=(li->LoadOptionsSize?'O':'P'))return EFI_DEVICE_ERROR;
        if(c=='Q'){
            if(dell_session.phase!='I')return EFI_DEVICE_ERROR;
            dell_session.os=li->LoadOptionsSize?'P':'O';
            dell_session.id[0]=97;
        }else if(dell_session.phase!='T'||dell_session.id[0]!=97)return EFI_DEVICE_ERROR;
        dell_session.phase=c;
        if(c!='F'&&!dell_write(L"DellNext",7,&dell_session))return EFI_DEVICE_ERROR;
    }
    if(root)root->Close(root);
    if(!li->LoadOptionsSize){
        __asm__ volatile("outb %0,$0xe9"::"a"((UINT8)'P'));
        __asm__ volatile("outb %0,$0xf4"::"a"((UINT8)0));
        return EFI_SUCCESS;
    }
    if(li->LoadOptionsSize!=sizeof perf&&li->LoadOptionsSize!=sizeof(PairedBoot))return EFI_LOAD_ERROR;
    CopyMem(&perf,li->LoadOptions,sizeof perf);
    if(perf.update.magic!=LAB_UPDATE_MAGIC)return EFI_LOAD_ERROR;
    __asm__ volatile("outb %0,$0xe9"::"a"((UINT8)('0'+perf.update.slot+3*perf.trial)));
    __asm__ volatile("outb %0,$0xf4"::"a"((UINT8)0));
    return EFI_SUCCESS;
}
EOF
LAB_PAIRED=0 bash "$t/menu/build.sh"
img="$t/esp.img"
truncate -s 128M "$img"
mkfs.fat -F32 "$img" >/dev/null
mmd -i "$img" ::EFI ::EFI/BOOT ::EFI/OptiPlexLab
if [[ ${LAB_TEST_DUAL:-0} == 1 ]]; then
    export LAB_TEST_PAIRED=1 LAB_TEST_DUAL
    printf 'DUAL1:P\n' > "$t/Choice.bin"
    mcopy -i "$img" "$t/Choice.bin" ::EFI/BOOT/
    mcopy -i "$img" "$t/menu/build/menu.efi" ::EFI/BOOT/ProjectOS.efi
fi
if [[ ${LAB_TEST_PAIRED:-0} == 1 ]]; then
    python3 - "$t" <<'PY'
from pathlib import Path
import sys
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
p=Path(sys.argv[1])
key=Ed25519PrivateKey.generate()
import os
menu=(Path("build")/("dual" if os.getenv("LAB_TEST_DUAL")=="1" else "paired")/"menu.efi").read_bytes()
marker=b"OptiPlexLab-pair-key-v1".ljust(32,b"\0")
assert menu.count(marker)==1
(p/"boot").write_bytes(menu.replace(marker,key.public_key().public_bytes_raw()))
(p/"Lab.id").write_bytes(bytes(range(16)))
(p/"Console.key").write_bytes(bytes(range(64)))
(p/"Console.sig").write_bytes(key.sign((p/"Console.key").read_bytes()))
for name in ("Native","LabA","LabB"):
    (p/(name+".sig")).write_bytes(key.sign((p/"menu/build/menu.efi").read_bytes()))
PY
    mcopy -i "$img" "$t/boot" ::EFI/BOOT/BOOTX64.EFI
    mcopy -i "$img" "$t/"{*.sig,Console.key,Lab.id} ::EFI/OptiPlexLab/
else
    mcopy -i "$img" build/menu.efi ::EFI/BOOT/BOOTX64.EFI
fi
mcopy -i "$img" build/Motion.bin ::EFI/OptiPlexLab/
for f in Native LabA LabB; do mcopy -i "$img" "$t/menu/build/menu.efi" "::EFI/OptiPlexLab/$f.efi"; done
python3 - "$t" <<'PY'
from pathlib import Path
import sys,zlib,struct
p=Path(sys.argv[1])
data=(p/'menu/build/menu.efi').read_bytes()
for name,slot in [('Try',2),('Live',1),('Bad',1)]:
    (p/name).write_bytes(struct.pack('<IIII',0x3155504c,slot,len(data),zlib.crc32(data)^(name=='Bad')))
PY
boot(){
    if [[ -z ${keep_vars:-} ]];then cp "$OVMF_VARS" "$t/vars";fi
    rc=0
    { if [[ -n ${2:-} ]]; then
        for i in {1..14}; do sleep 0.7;echo "sendkey $2";done
    fi; } | timeout 45 qemu-system-x86_64 -L "$QEMU_DATA" -machine q35 -accel tcg -m 384 -nic none -display none \
        -drive if=pflash,unit=0,format=raw,readonly=on,file="$OVMF_CODE" \
        -drive if=pflash,unit=1,format=raw,file="$t/vars" -drive format=raw,file="$img" \
        -device isa-debug-exit,iobase=0xf4,iosize=0x04 -debugcon file:"$t/log" -monitor stdio >"$t/monitor" || rc=$?
    test "$rc" = 1 && test "$(cat "$t/log")" = "$1" || { cat "$t/log";exit 1; }
    echo "PASS menu slot/trial code $1"
}
mcopy -i "$img" "$t/Live" ::EFI/OptiPlexLab/Live.bin
mcopy -i "$img" "$t/Try" ::EFI/OptiPlexLab/Try.bin
if [[ ${LAB_TEST_DUAL:-0} == 1 ]]; then
    boot P
    boot 5 2
    test "$(mtype -i "$img" ::EFI/BOOT/Choice.bin)" = DUAL1:O
else
    boot 5
fi
boot 1
if [[ ${LAB_TEST_PAIRED:-0} == 1 ]]; then
    mcopy -o -i "$img" "$t/Console.sig" ::EFI/OptiPlexLab/LabB.sig
    mcopy -i "$img" "$t/Try" ::EFI/OptiPlexLab/Try.bin
    boot 1
fi
mcopy -o -i "$img" "$t/Bad" ::EFI/OptiPlexLab/Live.bin
boot 0
if [[ ${LAB_TEST_DUAL:-0} == 1 ]]; then
    boot P 1
    keep_vars=1
    step(){
        printf '%s' "$1" > "$t/op"
        mcopy -o -i "$img" "$t/op" ::Op.bin
        boot "$2"
        mdel -i "$img" ::Op.bin
    }
    step Q P
    step F 0
    boot P
    step Q P
    step C 0
    boot 0
    test "$(mtype -i "$img" ::EFI/BOOT/Choice.bin)" = DUAL1:O
    step Q 0
    step C P
    boot P
    test "$(mtype -i "$img" ::EFI/BOOT/Choice.bin)" = DUAL1:P
fi
