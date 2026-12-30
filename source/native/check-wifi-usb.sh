#!/bin/bash
# Run a signed Native on a disposable USB image without an Ethernet or NVMe device.
set -eu
cd "$(dirname "$0")/../.."
t=$(mktemp -d)
trap 'rm -rf -- "$t"' EXIT
mkdir -p "$t/source" "$t/bundle/firmware" "$t/media"
tar -cf - --exclude=build --exclude=target source/native source/display | tar xf - -C "$t"
cat > "$t/source/native/test-media.h" <<'EOF'
extern int ws_remote_open(const char *,unsigned,unsigned *);
extern int ws_remote_close(unsigned);
extern int ws_remote_io(unsigned,int,uint64_t,UINT8 *,unsigned,unsigned *);
static void result(const char *s){
    while(*s)__asm__ volatile("outb %0,$0xe9"::"a"(*s++));
    __asm__ volatile("outb %0,$0xf4"::"a"((UINT8)0));
}
static void media_test(void){
    while(boot_loading){engine_dispatch();if(boot_loading)engine_wait(0,0);}
    if(!paired_usb||!provisioned||bar||nv.stage)result("bad handoff");
    usb_online();
    UINT64 limit=ticks()+ticks_ms(20000);
    unsigned h=0;
    while(tick_before(ticks(),limit)){
        engine_dispatch();
        if(!ws_open("/workspace/firmware/proof",1,&h))break;
        engine_wait(limit,0);
    }
    if(!h||ws_close(h))result("workspace missing");
    UINT8 data[4]={1,2,3,4};
    unsigned n=0;
    if(ws_remote_open("/efi/EFI/OptiPlexLab/Probe.bin",2|8|16,&h)||
       ws_remote_io(h,1,0,data,sizeof data,&n)||n!=4||ws_remote_close(h))result("write failed");
    UINT8 entry[192];
    if(ws_open("/workspace/dell-radio.log",1,&h)||
       ws_io(h,0,0,entry,sizeof entry,&n)||n!=sizeof entry||ws_close(h)||
       !eq(entry+24,(const UINT8 *)"status=UEFI entry",17))result("UEFI checkpoint missing");
    if(!quz_boot_image||quz_run(0,NULL,0,NULL)||
       !quz.status||!eq((const UINT8 *)quz.status,(const UINT8 *)"Invalid QuZ firmware",21))result("bad UEFI firmware gate");
    dell_session.phase='T';
    dell_session.id[0]=0xab;
    if(probe_result>=2&&controls[0]!=2)result("UEFI restore failed");
    if(probe_result==1){
        UINT8 next[16]={0xcd};
        if(!lab_live(next))result("queue Live failed");
        UINT8 sample[153]={'W','P','F','1'};
        if(!defer_file(L"LabWifi",sample,sizeof sample))result("queue profile failed");
    }else if(profile_state!='P')result("profile readback failed");
    controls[0]=2;
    if(!probe_result||!queue_controls())result("UEFI save failed");
    Deferred queued;
    if(!deferred_read(L"LabInput",&queued)||!input_valid(&queued))result("invalid input queue");
    radio_checkpoint();
    if(!ps2.active||!ps2.aux)result("i8042 missing");
    __asm__ volatile("outb %0,$0xe9"::"a"((UINT8)'!'));
    limit=ticks()+ticks_ms(12000);
    while(tick_before(ticks(),limit)&&(!panel.pointer||foreground()!=APP_SETTINGS)){
        engine_dispatch();
        engine_wait(limit,0);
    }
    if(!panel.pointer)result("PS/2 pointer missing");
    if(foreground()!=APP_SETTINGS)result("PS/2 F6 missing");
    result("PASS signed USB Native workspace and remote EFI write, PS/2 keyboard and pointer");
}
EOF
# Simulate the dual menu's volatile handoff on the disposable paired disk.
sed -i '/paired_usb=1;/a\            DellBoot test_boot={.magic={68,83,49},.phase=84,.os=79,.id={0xcd},.start=__builtin_ia32_rdtsc()}; if(!dell_write(L"DellBoot",6,\&test_boot))return EFI_DEVICE_ERROR;' "$t/source/native/boot/entry.h"
sed -i '/^static void run(void) __attribute__/i#include "test-media.h"' "$t/source/native/native.c"
sed -i '/^    network_loop();/i\    media_test();' "$t/source/native/native.c"
bash "$t/source/native/build.sh" --dell-debug
cp "$t/source/native/build/dell-debug/native.efi" "$t/bundle/Native.efi"
cp source/menu/build/paired/menu.efi "$t/bundle/Menu.efi"
cp source/menu/build/Motion.bin "$t/bundle/"
printf 'proof' > "$t/bundle/firmware/proof"
truncate -s 1322980 "$t/bundle/firmware/iwlwifi-QuZ-a0-jf-b0-77.ucode"
PYTHONPATH=client python3 - "$t" <<'PY'
from pathlib import Path
import sys,pair_wifi
t=Path(sys.argv[1])
pair_wifi.create(t/"bundle",t/"media",t/"lab")
import struct,zlib
files=t/"media/EFI/OptiPlexLab"
data=(files/"Native.efi").read_bytes()
for slot,bank in enumerate(("LabA","LabB"),1):
    for ext in (".efi",".sig"):
        (files/(bank+ext)).write_bytes((files/("Native"+ext)).read_bytes())
    marker=struct.pack("<IIII",0x3155504c,slot,len(data),zlib.crc32(data))
    (t/bank).write_bytes(marker)
(files/"Live.bin").write_bytes((t/"LabA").read_bytes())
PY
img="$t/usb.img"
truncate -s 128M "$img"
mkfs.fat -F32 "$img" >/dev/null
mcopy -s -i "$img" "$t/media/"* ::/
cp "$OVMF_VARS" "$t/vars"
for cycle in 1 2;do
mcopy -i "$img" "$t/LabB" ::EFI/OptiPlexLab/Try.bin
: > "$t/log"
rc=0
{
    for i in {1..440}; do
        if grep -q '!' "$t/log" 2>/dev/null; then
            echo 'sendkey f6'
            sleep .3
            echo 'mouse_move 20 15'
            break
        fi
        [[ ! -s "$t/log" ]] || break
        sleep .2
    done
} | timeout 95 qemu-system-x86_64 -L "$QEMU_DATA" -machine q35 -accel tcg -cpu max -smp 4 -m 512 \
    -nic none -display none -no-reboot -drive if=pflash,unit=0,format=raw,readonly=on,file="$OVMF_CODE" \
    -drive if=pflash,unit=1,format=raw,file="$t/vars" -device qemu-xhci,id=x \
    -drive if=none,id=stick,format=raw,file="$img" -device usb-storage,bus=x.0,drive=stick,bootindex=1 \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04 -debugcon file:"$t/log" -monitor stdio >"$t/monitor" || rc=$?
cat "$t/log"
expected=LabA
if [[ $cycle == 2 ]]; then expected=LabB; fi
cmp "$t/$expected" <(mtype -i "$img" ::EFI/OptiPlexLab/Live.bin)
test "$rc" = 1
grep -q 'PASS signed USB' "$t/log"
mtype -i "$img" ::workspace/dell-radio.log | grep -a -q '^DellRadio1 crc=.* tx=ab000000000000000000000000000000 ps2=1/1'
printf '\1\2\3\4' | cmp - <(mtype -i "$img" ::EFI/OptiPlexLab/Probe.bin)
echo
done
mtype -i "$img" ::workspace/input-a.bin > "$t/saved"
test -s "$t/saved"
mtype -i "$img" ::workspace/wifi.wpf > "$t/profile"
test "$(wc -c < "$t/profile")" = 153
