// Only bind drivers with a matching PCI ID. Unknown radios must not receive MMIO writes.
#include "linux_ids.h"
#include "iwl8265.h"
#include "quz/native.h"
#include "mt7921/native.h"
typedef struct {
    unsigned id;
    int (*probe)(Device *);
    void (*load)(int);
    int (*join)(const UINT8 *,UINTN,const UINT8 *);
    void (*stop)(const char *);
    const char *(*status)(void);
    int (*busy)(void);
} RadioDriver;
static const char *iwl_status(void){return wifi.status;}
static int iwl_busy(void){return radio_busy()||wifi.owned||wifi.scanning;}
static const RadioDriver *radio;
static const char *radio_status(void){
    if(radio)return radio->status();
    if(!mt_pci&&!mt_usb_count())return wifi.status;
    if(mt_status)return mt_status;
    return mt_pci?"MT7921 PCIe / MCU offline":"MT7921 USB / MCU offline";
}
static void wifi_probe(void){
    static const RadioDriver drivers[]={
        {0x24fd8086,iwl_probe,iwl_load,sta_select,sta_stop,iwl_status,iwl_busy},
        {0xa0f08086,quz_probe,quz_load,quz_join,quz_stop,quz_status,quz_busy}
    };
    for(unsigned i=0;i<device_count;i++){
        Device *d=devices+i;
        if((d->class_rev>>8)!=0x028000)continue;
        if(!mt_pci&&(d->id==0x796114c3||d->id==0x060814c3))mt_pci=d;
        else if(mt792x_pci(d->id)&&!wifi.dev)wifi.status="MediaTek detected / no driver";
        for(unsigned j=0;j<sizeof drivers/sizeof drivers[0];j++){
            if(d->id!=drivers[j].id)continue;
            if(!drivers[j].probe(d))continue;
            radio=drivers+j;
            return;
        }
    }
}
extern const UINT8 *quz_local(void);
extern int quz_queue(const UINT8 *,unsigned);
static UINT32 wireless_ip(void){
    return quz.ip?quz.ip:sta.phase==STA_UP?sta.ip.addr:0;
}
static void wireless_progress(void){
    if(!wireless.active||session_ended)return;
    if(!wired.addr||wireless_ip()!=wired.addr){session_ended=1;return;}
    WirelessFrames *q=&wireless.tx;
    if(!q->count&&paired_usb&&!established[0].port&&!established[1].port&&
       (!wireless.announce||!tick_before(ticks(),wireless.announce))){
        wireless_notice();
        wireless.announce=ticks()+ticks_ms(10000);
    }
    if(!q->count)return;
    unsigned i=q->head;
    if(quz.ip?quz_queue(q->data[i],q->size[i]):sta_send(q->data[i],q->size[i]))
        wireless_pop(q);
}
static void wifi_load(int start){
    if(radio)radio->load(start);
    else if(mt_pci||mt_usb_count())mt_check(start);
}
int lab_wifi_join(const UINT8 *name,UINTN size,const UINT8 *pmk){
    return radio&&radio->join(name,size,pmk);
}
int lab_wifi_select(const UINT8 *name,UINTN size){return lab_wifi_join(name,size,NULL);}
