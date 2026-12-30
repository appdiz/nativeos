#include "switch.h"
static UINT64 dell_limit;
static void dell_start(void){
    int irq=firmware_enter();
    DellBoot b;
    if(dell_read(L"DellBoot",6,&b)&&b.os=='O'){
        dell_session=b;
        if(b.phase=='T')dell_limit=b.start+ticks_ms(180000);
    }
    firmware_leave(irq);
}
int lab_dell(int commit,const UINT8 *id){
    if(!lab_can_reboot()||perf.update.magic!=LAB_UPDATE_MAGIC)return 0;
    DellBoot b=dell_session;
    if(commit){
        if(!eq(id,b.id,16))return 0;
        if(b.phase=='C')return 1;
        if(b.phase!='T'||ticks()>=dell_limit)return 0;
        b.phase='C';
    }else{
        if(b.phase!='I'&&b.phase!='C')return 0;
        b.phase=b.phase=='C'?'R':'Q';b.os='P';
        for(int i=0;i<16;i++)b.id[i]=id[i];
    }
    int irq=firmware_enter();
    int ok=dell_write(L"DellNext",7,&b);
    firmware_leave(irq);
    if(ok){dell_session=b;dell_limit=0;}
    return ok;
}
