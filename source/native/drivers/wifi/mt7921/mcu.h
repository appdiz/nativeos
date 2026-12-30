// MCU boot protocol for the two pinned MT7961 images only.
// Linux v6.12 mt76_connac_mcu.c and mt7921/mcu.c.
#include "firmware.h"
typedef struct {
    void *bus;
    int (*send)(void *,int,const uint8_t *,unsigned);
    int (*receive)(void *,uint8_t *,unsigned);
    unsigned seq;
} MtMcu;
typedef struct {MtImage image;uint8_t *data;} MtBlob;
static void mt_put(uint8_t *p,uint32_t value){
    for(unsigned i=0;i<4;i++)p[i]=value>>(8*i);
}
static void mt_header(MtMcu *m,uint8_t *tx,unsigned len,unsigned id){
    m->seq=m->seq%15+1;
    mt_put(tx,0x41000000|len);
    mt_put(tx+4,0x80010000);
    mt_put(tx+32,0x80000000|(len-32));
    tx[36]=id;tx[37]=0xa0;tx[38]=3;tx[39]=m->seq;
}
static int mt_cmd(MtMcu *m,unsigned id,unsigned a,unsigned b,unsigned c){
    unsigned len=id==2?72:(id==1||id==5)?76:68;
    uint8_t tx[76]={0},rx[512];
    mt_header(m,tx,len,id);
    mt_put(tx+64,a);mt_put(tx+68,b);mt_put(tx+72,c);
    if(!m->send(m->bus,0,tx,len))return -1;
    for(unsigned i=0;i<16;i++){
        int n=m->receive(m->bus,rx,sizeof rx);
        if(n<36||n>(int)sizeof rx)return -1;
        unsigned size=rx[0]|(unsigned)rx[1]<<8;
        if(size<36||size>(unsigned)n)return -1;
        if(rx[29]!=m->seq)continue;
        return id==16||id==7?rx[32]:0;
    }
    return -1;
}
static int mt_regions(MtMcu *m,const MtBlob *blob,int patch){
    for(unsigned i=0;i<blob->image.count;i++){
        const MtRegion *r=blob->image.regions+i;
        if(r->flags&~32u)return 0;
        if(mt_cmd(m,patch?5:1,r->address,r->size,0x80000000)!=0)return 0;
        for(unsigned j=0;j<r->size;){
            unsigned n=r->size-j;
            if(n>2048)n=2048;
            if(!m->send(m->bus,1,blob->data+r->offset+j,n))return 0;
            m->seq=m->seq%15+1;
            j+=n;
        }
    }
    return 1;
}
static const char *mt_boot_mcu(MtMcu *m,const MtBlob *patch,const MtBlob *wm){
    int sem=mt_cmd(m,16,1,0,0);
    if(sem==2){
        int ok=mt_regions(m,patch,1)&&mt_cmd(m,7,0,0,0)==0;
        if(mt_cmd(m,16,0,0,0)!=3)return "MT7921 patch release failed";
        if(!ok)return "MT7921 patch transfer failed";
    }else if(sem!=1)return "MT7921 patch not granted";
    if(!mt_regions(m,wm,0))return "MT7921 RAM transfer failed";
    if(mt_cmd(m,2,wm->image.start!=0,wm->image.start,0)!=0)return "MT7921 start failed";
    return 0;
}
