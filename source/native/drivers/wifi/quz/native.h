// ProjectOS Dell 3511 QuZ/JF1 only. Other A0F0 revisions need different firmware.
extern UINTN quz_size(void);
extern const char *quz_start(volatile UINT8 *,UINT8 *,const UINT8 *,const UINT8 *,UINTN,const UINT8 *,UINT32 *,UINT32 *);
extern const char *quz_poll(UINT8 *);
extern int quz_close(void);
static struct {
    Device *dev;
    volatile UINT8 *regs;
    UINT8 *dma;
    UINT16 command;
    UINT32 ip,seconds;
    UINT64 since,next;
    const char *status;
    int failed;
} quz;
#include "probe.h"
// Match ProjectOS direct_dma. Inspect translation status without changing VT-d.
static int quz_direct_dma(void){
    const UINT8 *table=boot_dmar;
    if(!table)return 1;
    UINT32 size=u32le(table+4);
    if(size<48||!acpi_valid(table,size))return 0;
    for(UINT32 at=48;at<size;){
        if(size-at<4)return 0;
        const UINT8 *entry=table+at;
        UINT32 len=u16le(entry+2);
        if(len<4||len>size-at)return 0;
        if(!u16le(entry)){
            if(len<16)return 0;
            UINT64 base=u64le(entry+8);
            if((base&4095)||span_type(inherited_types,base,32)!=MT_UC||
               (mm32((volatile UINT8 *)(UINTN)base,0x1c)&0x80000000))return 0;
        }
        at+=len;
    }
    return 1;
}
unsigned quz_command(void){return pci_read(quz.dev->key,4);}
int quz_bus(int enable){
    if(pci_read(quz.dev->key,0)!=quz.dev->id)return 0;
    UINT16 value=quz.command|0x402|(enable?4:0);
    pci_write16(quz.dev->key,4,value);
    return (UINT16)quz_command()==value;
}
UINT64 quz_wait(UINTN us){
    io_delay(ticks_us(us));
    return 0;
}
int quz_seed(UINT8 *p){
    UINT64 seed[4];
    if(!new_seed(seed))return 0;
    cp(p,(UINT8 *)seed,32);sta_clear(seed,sizeof seed);
    return 1;
}
int quz_random(unsigned *p){
    UINT64 seed[4];
    if(!new_seed(seed))return 0;
    *p=seed[0];sta_clear(seed,sizeof seed);return 1;
}
void quz_found(const UINT8 *name,unsigned n,unsigned channel,int privacy,int personal){
    if(!n||n>32||wlan.count>=WLAN_LIMIT)return;
    for(unsigned i=0;i<n;i++)if(name[i]<32||name[i]>126)return;
    WlanEntry *a=wlan.list+wlan.count++;
    cp((UINT8 *)a->name,name,n);a->channel=channel;a->privacy=privacy;a->rsn_len=personal;
}
unsigned quz_reply(UINT8 *frame,unsigned n,const UINT8 *local,UINT32 ip){
    wireless_input(frame,n,local,ip);
    return lease_respond(frame,n,local,ip);
}
static void quz_stop(const char *why){
    quz.status=why;quz.ip=0;
    if(!quz.dma||quz.failed)return;
    int idle=quz_close();
    if(pci_read(quz.dev->key,0)==quz.dev->id){
        pci_write16(quz.dev->key,4,quz.command);
        if((UINT16)quz_command()!=quz.command)idle=0;
    }else idle=0;
    if(!idle){
        quz.failed=1;quz.status="QuZ DMA stop unconfirmed. Reboot required";return;
    }
    sta_clear(quz.dma,quz_size());pages_put((UINTN)quz.dma);quz.dma=NULL;
}
enum { QUZ_BYTES=1322980 };
static UINT8 *quz_boot_image;
static int quz_run(int start,const UINT8 *ssid,UINTN n,const UINT8 *pmk){
    static const char path[]="/workspace/firmware/iwlwifi-QuZ-a0-jf-b0-77.ucode";
    static const UINT8 digest[32]={
        0x9b,0xce,0xf1,0x3f,0x87,0x8c,0x4d,0x33,0x10,0x28,0x1f,0xb1,0x55,0xc4,0x09,0xa8,
        0xc0,0xae,0x23,0x6a,0x68,0x9f,0xa7,0xc7,0x81,0x0b,0xce,0x22,0x5c,0x88,0x65,0x0d};
    enum {size=QUZ_BYTES};
    if(quz.dma)return 0;
    if(!ws_idle()){quz.status="Storage busy";return 0;}
    unsigned h,a[3],count=0;
    UINT8 *image=quz_boot_image;
    int ok=1;
    if(image)count=size;
    else{
        if(ws_open(path,1,&h)){quz.status="QuZ firmware missing";return 0;}
        image=(void *)(UINTN)pages_get((size+4095)/4096,0);
        ok=image&&!ws_stat(NULL,h,a)&&!a[2]&&a[0]==size&&
            !ws_io(h,0,0,image,size,&count)&&count==size;
        if(ws_close(h))ok=0;
    }
    if(!ok||!firmware_sha256(image,count,digest))quz.status="Invalid QuZ firmware";
    else if(!start)quz.status="QuZ firmware verified";
    else if(!clock_ready)quz.status="QuZ timer unavailable";
    else if(!quz_direct_dma())quz.status="QuZ DMA remapping active or unknown";
    else if((quz_command()&7)!=2||mm32(quz.regs,12))quz.status="QuZ controller busy";
    else if(!(mm32(quz.regs,0x24)&0x08000000))quz.status="QuZ radio disabled";
    else{
        quz.command=quz_command();
        quz.dma=(void *)(UINTN)pages_get(quz_size()/4096,1);
        if(!quz.dma||!dma_span32(quz.dma,quz_size())||
           span_type(inherited_types,(UINTN)quz.dma,quz_size())!=MT_WB){
            if(quz.dma)pages_put((UINTN)quz.dma);
            quz.dma=NULL;quz.status="QuZ DMA unavailable";
        }else if(!quz_bus(0))quz_stop("QuZ bus unavailable");
        else{
            zero((UINT8 *)&wlan,sizeof wlan);
            quz.ip=quz.seconds=0;
            const char *result=quz_start(quz.regs,quz.dma,image,ssid,n,pmk,&quz.ip,&quz.seconds);
            if(!quz.ip||!quz.seconds||quz.ip==wired.addr)quz_stop(quz.ip?"Invalid wireless lease":result);
            else{
                quz.status="Wi-Fi connected / WPA2";quz.since=quz.next=ticks();
            }
        }
    }
    if(image&&image!=quz_boot_image)pages_put((UINTN)image);
    return quz.ip!=0;
}
static int quz_join(const UINT8 *ssid,UINTN n,const UINT8 *pmk){
    if(!ssid||!n||n>32)return 0;
    for(UINTN i=0;i<n;i++)if(ssid[i]<32||ssid[i]>126)return 0;
    return quz_run(1,ssid,n,pmk);
}
static void quz_load(int start){
    if(quz.dma)return;
    if(start==1){quz.status="Use wifi scan to initialize QuZ";return;}
    quz_run(start,NULL,0,NULL);
}
static const char *quz_status(void){return quz.status;}
static int quz_busy(void){return !!quz.ip;}
static void quz_service(void){
    if(!quz.ip)return;
    UINT64 now=ticks();
    if(tick_before(now,quz.next))return;
    if((now-quz.since)/hz>=quz.seconds){quz_stop("QuZ lease expired");return;}
    quz.next=now+ticks_ms(5);
    const char *error=quz_poll(quz.dma);
    if(error)quz_stop(error);
}
