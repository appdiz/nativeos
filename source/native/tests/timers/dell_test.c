#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <efi.h>
#include <efilib.h>
#define LAB_UPDATE_MAGIC 42
static struct { struct { unsigned magic; } update; } perf={{42}};
static UINT64 now;
static UINT64 ticks(void){return now;}
static UINT64 ticks_ms(UINT64 ms){return ms;}
static int firmware_enter(void){return 0;}
static void firmware_leave(int irq){assert(!irq);}
static int lab_can_reboot(void){return 1;}
#define eq(a,b,n) (!memcmp(a,b,n))
#include "boot/dell.h"

static DellBoot boot,next;
static unsigned writes;
static EFI_STATUS EFIAPI get(CHAR16 *name,EFI_GUID *guid,UINT32 *attr,UINTN *size,VOID *data){
    assert(guid==&dell_guid&&*size==sizeof boot);
    *attr=name[4]=='B'?6:7;
    memcpy(data,*attr==6?&boot:&next,sizeof boot);
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI set(CHAR16 *name,EFI_GUID *guid,UINT32 attr,UINTN size,VOID *data){
    assert(name[4]=='N'&&guid==&dell_guid&&size==sizeof next&&attr==7);
    memcpy(&next,data,size);
    writes++;
    return EFI_SUCCESS;
}
static EFI_RUNTIME_SERVICES runtime={.GetVariable=get,.SetVariable=set};
EFI_RUNTIME_SERVICES *RT;
int main(void){
    RT=&runtime;
    boot=(DellBoot){.magic={'D','S','1'},.phase='T',.os='O',.id={5},.start=100};
    dell_start();
    assert(dell_limit==180100);
    now=dell_limit;
    assert(!lab_dell(1,boot.id));
    now++;
    assert(!lab_dell(1,boot.id));
    now-=2;
    UINT8 other[16]={9};
    assert(!lab_dell(1,other)&&!lab_dell(0,other)&&!writes);
    assert(lab_dell(1,boot.id)&&!dell_limit&&next.phase=='C');
    assert(lab_dell(1,boot.id)&&writes==1);
    assert(lab_dell(0,other)&&next.phase=='R'&&next.os=='P'&&next.id[0]==9);
    assert(!lab_dell(0,other)&&writes==2);
    puts("PASS Dell trial deadline, wrong attempt, idempotent commit and reverse switch");
}
