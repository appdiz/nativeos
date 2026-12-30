// ProjectOS QuZ firmware transport. Native owns all PCI, storage and DMA lifetimes.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
extern "C" {
int quz_bus(int);
unsigned quz_command();
uint64_t quz_wait(size_t);
int quz_random(unsigned *);
void quz_found(const uint8_t *,unsigned,unsigned,int,int);
unsigned quz_reply(uint8_t *,unsigned,const uint8_t *,uint32_t);
}
static void quz_packet(const uint8_t *,const uint8_t *,unsigned,const uint8_t *,uint32_t);
#include "intel_wifi_boot.h"
using namespace intel_wifi;
struct NativeIo {
    volatile uint8_t *base;
    bool attributes(NativeIo *,unsigned op,unsigned mask,void *){
        return mask!=0x400||(op!=2&&op!=3)||!quz_bus(op==2);
    }
    bool readConfig(NativeIo *,unsigned,unsigned reg,unsigned,uint32_t *v){
        *v=quz_command();return reg!=4;
    }
    bool readMem(NativeIo *,unsigned,unsigned,unsigned off,unsigned,uint32_t *v){
        if(off>=0x4000||(off&3))return true;
        *v=*reinterpret_cast<volatile uint32_t *>(base+off);return false;
    }
    bool writeMem(NativeIo *,unsigned,unsigned,unsigned off,unsigned,const uint32_t *v){
        if(off>=0x4000||(off&3))return true;
        *reinterpret_cast<volatile uint32_t *>(base+off)=*v;return false;
    }
    bool flush(NativeIo *){quz_mfence();return false;}
};
static NativeIo io;
static Transport<NativeIo> nic{&io,quz_wait};
static BootResult rx;
static Catalog catalog;
static Network choice;
static wifi_wpa::Client client;
static uint8_t reply[1514];
static unsigned bytes;
static bool claimed;

static void quz_packet(const uint8_t *frame,const uint8_t *llc,unsigned n,const uint8_t *mac,uint32_t ip){
    if(n<8||n>1508||!wifi_wpa::equal(llc,wifi_dhcp::snap,6))return;
    uint8_t packet[1514];
    memcpy(packet,frame+4,6);memcpy(packet+6,frame+16,6);memcpy(packet+12,llc+6,n-6);
    unsigned len=quz_reply(packet,n+6,mac,ip);
    if(len&&!bytes&&len<=sizeof reply){memcpy(reply,packet,len);bytes=len;}
}
extern "C" size_t quz_size(){return dmaBytes;}
extern "C" int quz_close(){
    bool ok=!claimed||nic.stop();
    claimed=false;
    wifi_wpa::erase(&client,sizeof client);
    wifi_wpa::erase(&choice,sizeof choice);
    wifi_wpa::erase(&rx,sizeof rx);
    bytes=0;
    return ok;
}
extern "C" const char *quz_start(volatile uint8_t *regs,uint8_t *dma,const uint8_t *image,
    const uint8_t *ssid,size_t n,const uint8_t *pmk,uint32_t *ip,uint32_t *seconds){
    Firmware fw;
    if(!parse_firmware(image,firmwareBytes,fw)||!prepare(dma,uintptr_t(dma),image,fw))
        return "Invalid QuZ firmware";
    io.base=regs;
    rx={};catalog={};choice={};client={};
    rx.catalog=&catalog;
    if(n){
        if(!ssid||n>32)return "Invalid SSID";
        memcpy(choice.ssid,ssid,n);
        choice.length=n;rx.target=choice.ssid;rx.targetSize=n;
        if(pmk){
            if(!quz_seed(client.snonce))return "No entropy";
            memcpy(client.pmk,pmk,32);
            rx.client=&client;rx.choice=&choice;
        }
    }
    if(!nic.claim())return "Radio busy";
    claimed=true;
    const char *status=nic.start(dma,uintptr_t(dma),rx);
    for(unsigned i=0;i<catalog.count;i++){
        const auto &a=catalog.entries[i];
        quz_found(a.ssid,a.length,a.channel,a.privacy,a.personal());
    }
    if(rx.dhcp.bound&&pmk&&!rx.dhcp.pending){*ip=rx.dhcp.lease.ip;*seconds=rx.dhcp.lease.seconds;}
    return rx.dhcp.bound&&rx.dhcp.pending?"DHCP transmit pending":status;
}
extern "C" const uint8_t *quz_local(){return rx.local;}
extern "C" int quz_queue(const uint8_t *frame,unsigned n){
    if(!rx.dhcp.bound||bytes||n<14||n>sizeof reply)return 0;
    memcpy(reply,frame,n);
    bytes=n;
    return 1;
}
extern "C" const char *quz_poll(uint8_t *mem){
    auto bus=uintptr_t(mem);
    if(auto error=nic.drain_rx(mem,bus,rx))return error;
    if(bytes&&!rx.dhcp.pending){
        memset(mem+ipData,0,page);
        uint8_t *frame=mem+ipData+24;
        frame[0]=8;frame[1]=0x41;
        memcpy(frame+4,rx.peer.bssid,6);memcpy(frame+10,rx.local,6);memcpy(frame+16,reply,6);
        memcpy(frame+24,wifi_dhcp::snap,6);memcpy(frame+30,reply+12,bytes-12);
        prepare_tx(mem,bus,rx,ipData,bytes+18,true);
        rx.dataNext=(rx.dataNext+1)&255;
        bytes=0;rx.dhcp.pending=true;
        quz_mfence();
        if(!nic.write(0x460,(rx.dataQueue<<16)|rx.dataNext))return "QuZ transmit failed";
    }
    return nullptr;
}
