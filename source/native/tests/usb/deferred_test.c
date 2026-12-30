// In-memory firmware fixture. No host media or real variables.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <efi.h>
#include <efilib.h>
#include "input_prefs.h"
#define eq(a,b,n) (!memcmp(a,b,n))
#define cp memcpy
#define zero(p,n) memset(p,0,n)
#define BOOT_IO -1
static int firmware_enter(void){return 0;}
static void firmware_leave(int irq){assert(!irq);}
#include "boot/switch.h"
#include "../../../display/metrics.h"
static UINT64 dell_limit=10;
static UINT64 ticks(void){return 1;}
static int paired_usb=1;
static MenuMetrics perf;
static EFI_FILE_PROTOCOL volume,file;
#define LibOpenRoot(x) (&volume)
static unsigned char disk[6][256],vars[3][256];
static UINTN sizes[6]={16},lengths[3];
static int slot,failure;
static unsigned writes;
static int index_of(CHAR16 *name){
    if(name[1]=='E')return name[18]=='i'?5:0;
    if(name[11]=='i')return name[17]=='a'?1:2;
    return name[11]=='w'?3:4;
}
static int boot_read_file(EFI_FILE_HANDLE r,CHAR16 *path,UINT8 **buf,UINTN min,UINTN max,UINTN *size){
    assert(r==&volume&&min==max);
    int i=index_of(path);
    if(!sizes[i])return 0;
    if(sizes[i]!=max)return -2;
    memcpy(*buf,disk[i],max);*size=max;return 1;
}
#include "boot/deferred.h"
static EFI_STATUS EFIAPI get(CHAR16 *key,EFI_GUID *g,UINT32 *flags,UINTN *n,VOID *p){
    int i=key[3]=='L'?2:key[3]=='W';
    if(key[0]=='D'){*flags=6;*n=sizeof dell_session;memcpy(p,&dell_session,*n);return 0;}
    if(!lengths[i])return EFI_NOT_FOUND;
    assert(g==&dell_guid&&*n>=lengths[i]);*flags=7;*n=lengths[i];
    memcpy(p,vars[i],*n);return 0;
}
static EFI_STATUS EFIAPI set(CHAR16 *key,EFI_GUID *g,UINT32 flags,UINTN n,VOID *p){
    int i=key[3]=='L'?2:key[3]=='W';
    assert(g==&dell_guid&&n<=256);
    if(n)memcpy(vars[i],p,n);
    lengths[i]=n;return 0;
}
static EFI_STATUS EFIAPI open_file(EFI_FILE_HANDLE r,EFI_FILE_HANDLE *f,CHAR16 *path,UINT64 mode,UINT64 attrs){
    slot=index_of(path);*f=&file;return 0;
}
static EFI_STATUS EFIAPI write_file(EFI_FILE_HANDLE f,UINTN *n,VOID *data){
    assert(slot&&*n<=256);writes++;
    if(failure==1)return EFI_VOLUME_FULL;
    if(failure==4){failure=0;(*n)--;}
    if(failure==2)(*n)--;
    sizes[slot]=*n;memcpy(disk[slot],data,*n);return 0;
}
static EFI_STATUS EFIAPI close_file(EFI_FILE_HANDLE f){return 0;}
static EFI_STATUS EFIAPI flush_file(EFI_FILE_HANDLE f){return failure==3?EFI_DEVICE_ERROR:0;}
EFI_RUNTIME_SERVICES *RT;
int main(void){
    EFI_RUNTIME_SERVICES rt={.GetVariable=get,.SetVariable=set};RT=&rt;
    volume.Open=open_file;volume.Close=file.Close=close_file;file.Write=write_file;file.Flush=flush_file;
    UINT8 id[16]={0},other[16]={1};
    deferred_boot(NULL,id);assert(profile_state=='N');
    controls[0]=2;assert(queue_controls());
    deferred_boot(NULL,other);assert(!writes&&lengths[0]);
    vars[0][18]^=1;deferred_boot(NULL,id);assert(!writes);
    vars[0][18]^=1;deferred_boot(NULL,id);assert(writes==1&&!lengths[0]);
    controls[0]=0;assert(queue_controls());failure=1;
    deferred_boot(NULL,id);assert(controls[0]==2&&lengths[0]);
    failure=0;deferred_boot(NULL,id);assert(controls[0]==0&&!lengths[0]);
    disk[2][17]^=1;deferred_boot(NULL,id);assert(controls[0]==2);
    UINT8 sample[153]={'W','P','F','1'};
    for(failure=2;failure<=3;failure++)assert(!disk_save(&volume,L"\\workspace\\lab-probe.bin",sample,153));
    failure=0;assert(defer_file(L"LabWifi",sample,153));
    deferred_boot(NULL,id);assert(profile_state=='P'&&!lengths[1]);
    sample[8]=1;assert(defer_file(L"LabWifi",sample,153));
    deferred_boot(NULL,id);assert(!disk[3][8]&&lengths[1]);
    sizes[3]=2;deferred_boot(NULL,id);assert(profile_state=='I'&&sizes[3]==2);
    LabUpdate old={LAB_UPDATE_MAGIC,1,512,42};
    memcpy(disk[5],&old,sizeof old);sizes[5]=sizeof old;
    perf.trial=1;perf.update=(LabUpdate){LAB_UPDATE_MAGIC,2,1024,43};
    dell_session=(DellBoot){.magic={'D','S','1'},.phase='T',.os='O'};
    live_boot(&volume);
    assert(lab_live(other));
    live_boot(&volume);assert(lengths[2]&&!memcmp(disk[5],&old,16));
    dell_session.id[0]=1;
    perf.update.crc++;
    live_boot(&volume);assert(lengths[2]&&!memcmp(disk[5],&old,16));
    perf.update.crc--;
    failure=4;
    live_boot(&volume);
    assert(!lengths[2]&&sizes[5]==sizeof old&&!memcmp(disk[5],&old,sizeof old));
    dell_session.id[0]=0;
    assert(lab_live(other));
    dell_session.id[0]=1;
    live_boot(&volume);assert(!lengths[2]&&!memcmp(disk[5],&perf.update,16));
    puts("PASS wrong media, damaged queue, full disk, torn writes, fallback and profile preservation");
}
