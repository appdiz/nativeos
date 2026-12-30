#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "drivers/wifi/quz/transport.c"
EngineChannel quz_channels[Q_COUNT];
void quz_kick(void){}
uint64_t quz_due(unsigned ms){return ms;}
void quz_input(uint8_t *p,unsigned n){(void)p;(void)n;}
static void counts(unsigned live,unsigned draining){
    unsigned a=0,b=0;
    for(unsigned i=0;i<Q_COUNT;i++){
        a+=channel_live(quz_channels+i);
        b+=channel_draining(quz_channels+i);
    }
    assert(a==live&&b==draining);
    printf("Wi-Fi %u / %u\n",a,b);
}
static void transfers(uint8_t *dma){
    static uint32_t regs[4096];
    uint8_t packet[64]={0};
    base=(uint8_t *)regs;
    rx=(BootResult){.dataQueue=3,.link.bound=true};
    assert(begin(Q_RX,0));
    counts(1,0);
    assert(quz_queue(packet,sizeof packet)&&!quz_dispatch(dma,0,0));
    assert(quz_queue(packet,sizeof packet));
    counts(2,0);
    uint32_t old=tickets[Q_TX];
    Engine e={749,UINT64_MAX};
    channel_due(quz_channels+Q_TX,&e);
    assert(e.delay==1&&!quz_dispatch(dma,0,749));
    assert(!strcmp(quz_dispatch(dma,0,750),"QuZ TX timeout"));
    counts(0,2);
    assert(!quz_queue(packet,sizeof packet)&&!begin(Q_TX,900));
    // A completion from the fenced ring cannot reach the station.
    dma[statusAt]=1;dma[usedAt]=1;
    uint8_t *late=dma+rxAt;
    late[0]=52;late[4]=0x1c;late[8]=1;late[44]=3;late[48]=1;late[52]=1;
    assert(!strcmp(quz_dispatch(dma,1,751),"QuZ offline")&&!rx.received);
    assert(!channel_retire(quz_channels+Q_TX,old));
    assert(!channel_cancel(quz_channels+Q_TX,old)&&!begin(Q_TX,901));
    counts(0,2);
    // Only the owner can supply this simulated confirmed reset.
    memset(dma,0,dmaBytes);
    quz_idle_channels();
    counts(0,0);
    rx=(BootResult){.dataQueue=3,.link.bound=true};
    assert(begin(Q_RX,0));
    assert(quz_queue(packet,sizeof packet)&&!quz_dispatch(dma,0,0));
    assert(!channel_retire(quz_channels+Q_TX,old));
    assert(channel_active(quz_channels+Q_TX,tickets[Q_TX]));
    dma[statusAt]=1;dma[usedAt]=1;
    uint8_t *p=dma+rxAt;
    p[0]=52;p[4]=0x1c;p[8]=1;p[44]=3;p[48]=1;p[52]=1;
    assert(!quz_dispatch(dma,1,750)&&!rx.link.pending);
    counts(1,0);
    assert(!channel_expired(quz_channels+Q_TX,900));
    rx.scanning=true;rx.submitted=1;
    assert(begin(Q_CMD,1200));
    dma[statusAt]=2;dma[usedAt+4]=2;
    p+=page;
    p[0]=4;p[4]=0x0d;dma[commandData]=0x0d;
    p+=64;p[0]=20;p[4]=15;p[7]=128;p[14]=1;
    assert(!quz_dispatch(dma,1,910)&&rx.scanStatus==1&&rx.replies==1);
    counts(1,0);
    e=(Engine){1000,UINT64_MAX};
    for(unsigned i=0;i<Q_COUNT;i++)channel_due(quz_channels+i,&e);
    assert(e.delay==UINT64_MAX);
    quz_cancel_channels();
    counts(0,1);
    quz_idle_channels();
    counts(0,0);
    puts("PASS QuZ TX deadline, quarantine, late ticket, reset, IRQ TX, command and scan");
}
int main(void){
    uint8_t packet[1514]={0};
    assert(!quz_queue(packet,14));
    rx.link.bound=true;
    assert(!quz_queue(packet,13)&&!quz_queue(packet,1515));
    assert(quz_queue(packet,sizeof packet)&&!quz_queue(packet,14));
    bytes=0;rx.link.bound=false;
    uint32_t cfg[16]={0xa0f08086,0,0x02800020};
    cfg[11]=0x42a48086;
    assert(matches(cfg));
    cfg[11]^=1;assert(!matches(cfg));
    Network net = {0};
    net.privacy=true;net.length=4;net.interval=100;net.channel=6;
    memcpy(net.ssid,"home",4);
    assert(parse_rsn(requestRsn+2,sizeof requestRsn-2,&net));
    assert(personal(&net));
    Catalog list = {0};
    add(&list,net);add(&list,net);assert(list.count==1);
    net.pmfRequired=true;assert(!personal(&net));
    Firmware fw;
    static uint8_t image[firmwareBytes],dma[dmaBytes];
    transfers(dma);
    assert(!parse_firmware(image,sizeof image,&fw));
    puts("PASS QuZ subsystem, WPA2 compatibility and scan deduplication");
    const char *path=getenv("QUZ_IMAGE");
    if(path){
        FILE *file=fopen(path,"rb");assert(file);
        assert(fread(image,1,sizeof image,file)==sizeof image&&fgetc(file)==EOF);
        fclose(file);
        assert(parse_firmware(image,sizeof image,&fw));
        assert(!prepare(dma,1,image,&fw));
        assert(prepare(dma,0x100000,image,&fw));
        assert(((Context *)dma)->freeRing==0x100000+freeAt);
        image[72]^=1;assert(!parse_firmware(image,sizeof image,&fw));
        puts("PASS QuZ API 77 image, DMA layout and rejection of modified API version");
    }
}
