// QuZ/JF1 API 77. Check the radio and subsystem, not the computer model.
extern UINTN quz_size(void);
extern const char *quz_start(volatile UINT8 *,UINT8 *,const UINT8 *,const UINT8 *,UINTN,const UINT8 *);
extern const char *quz_poll(UINT8 *);
extern int quz_close(void);
static struct {
    Device *dev;
    volatile UINT8 *regs;
    UINT8 *dma;
    UINT16 command;
    UINT64 deadline;
    int stopping;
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
    // No MSI route on this transport. Yield to the engine on every wait.
    if(!quz.stopping&&(power_pending||radio_cancel||!tick_before(ticks(),quz.deadline)))return 1;
    io_delay(ticks_us(us));
    return !quz.stopping&&(power_pending||radio_cancel||!tick_before(ticks(),quz.deadline));
}
int quz_seed(UINT8 *p){
    UINT64 seed[4];
    if(!new_seed(seed))return 0;
    cp(p,(UINT8 *)seed,32);sta_clear(seed,sizeof seed);
    return 1;
}
void quz_found(const UINT8 *name,unsigned n,unsigned channel,int privacy,int personal){
    if(!n||n>32||wlan.count>=WLAN_LIMIT)return;
    for(unsigned i=0;i<n;i++)if(name[i]<32||name[i]>126)return;
    WlanEntry *a=wlan.list+wlan.count++;
    cp((UINT8 *)a->name,name,n);a->channel=channel;a->privacy=privacy;a->rsn_len=personal;
}
extern int quz_queue(const UINT8 *,unsigned);
extern const UINT8 *quz_local(void);
static int quz_receiving;
void quz_input(UINT8 *frame,unsigned n){
    if(sta.phase>=STA_DHCP)sta_input(frame,n);
}
static void quz_stop(void){
    wifi.scanning=0;
    if(quz_receiving||!quz.dma||quz.failed)return;
    quz.stopping=1;
    int idle=quz_close();
    quz.stopping=0;
    if(pci_read(quz.dev->key,0)==quz.dev->id){
        pci_write16(quz.dev->key,4,quz.command);
        if((UINT16)quz_command()!=quz.command)idle=0;
    }else idle=0;
    if(!idle){
        quz.failed=1;wifi.status="QuZ DMA stop unconfirmed. Reboot required";return;
    }
    sta_clear(quz.dma,quz_size());pages_put((UINTN)quz.dma);quz.dma=NULL;
}
enum { QUZ_BYTES=1322980 };
static UINT8 *quz_firmware;
extern int ws_idle(void),ws_stat(const char *,unsigned,unsigned *),ws_close(unsigned);
extern int ws_open(const char *,unsigned,unsigned *);
extern int ws_io(unsigned,int,uint64_t,uint8_t *,unsigned,unsigned *);
static struct {UINT8 ssid[32],pmk[32];unsigned n,start;} request_quz;
static int quz_run(void){
    static const char path[]="/workspace/firmware/iwlwifi-QuZ-a0-jf-b0-77.ucode";
    static const UINT8 digest[32]={
        0x9b,0xce,0xf1,0x3f,0x87,0x8c,0x4d,0x33,0x10,0x28,0x1f,0xb1,0x55,0xc4,0x09,0xa8,
        0xc0,0xae,0x23,0x6a,0x68,0x9f,0xa7,0xc7,0x81,0x0b,0xce,0x22,0x5c,0x88,0x65,0x0d};
    enum {size=QUZ_BYTES};
    if(quz.dma)return 0;
    if(!quz_firmware&&!ws_idle()){wifi.status="Storage busy";return 0;}
    unsigned h,a[3],count=0;
    UINT8 *image=quz_firmware;
    int ok=1;
    if(image)count=size;
    else{
        if(ws_open(path,1,&h)){wifi.status="QuZ firmware missing";return 0;}
        image=(void *)(UINTN)pages_get((size+4095)/4096,0);
        ok=image&&!ws_stat(NULL,h,a)&&!a[2]&&a[0]==size&&
            !ws_io(h,0,0,image,size,&count)&&count==size;
        if(ws_close(h))ok=0;
    }
    if(!ok||!firmware_sha256(image,count,digest))wifi.status="Invalid QuZ firmware";
    else if(!request_quz.start)wifi.status="QuZ firmware verified";
    else if(!clock_ready)wifi.status="QuZ timer unavailable";
    else if(!quz_direct_dma())wifi.status="QuZ DMA remapping active or unknown";
    else if((quz_command()&7)!=2||mm32(quz.regs,12))wifi.status="QuZ controller busy";
    else if(!(mm32(quz.regs,0x24)&0x08000000))wifi.status="QuZ radio disabled";
    else{
        quz.command=quz_command();
        quz.dma=(void *)(UINTN)pages_get(quz_size()/4096,1);
        if(!quz.dma||!dma_span32(quz.dma,quz_size())||
           span_type(inherited_types,(UINTN)quz.dma,quz_size())!=MT_WB){
            if(quz.dma)pages_put((UINTN)quz.dma);
            quz.dma=NULL;wifi.status="QuZ DMA unavailable";
        }else if(!quz_bus(0))wifi.status="QuZ bus unavailable";
        else{
            zero((UINT8 *)&wlan,sizeof wlan);
            quz.deadline=ticks()+ticks_ms(45000);
            wifi.status=quz_start(quz.regs,quz.dma,image,request_quz.ssid,request_quz.n,request_quz.pmk);
            const UINT8 *mac=quz_local();
            if(mac&&!radio_cancel&&!power_pending){
                cp(sta.local,mac,6);
                sta.phase=STA_DHCP;
                lease_begin(&sta.ip,(UINT32)ticks(),1);
                wifi.scanning=1;wifi.next=ticks();
            }
        }
    }
    if(image&&image!=quz_firmware)pages_put((UINTN)image);
    return wifi.scanning;
}
static void quz_task(void){
    if(!quz_run())sta_stop(radio_cancel?"Disconnected":wifi.status);
    sta_clear(&request_quz,sizeof request_quz);
    radio_cancel=0;
}
static int quz_submit(int start,const UINT8 *name,unsigned n,const UINT8 *pmk){
    if(quz.failed||quz.dma||io_busy(&wifi)||radio_busy())return 0;
    request_quz.start=start;
    if(n){
        cp(request_quz.ssid,name,n);request_quz.n=n;
        cp(request_quz.pmk,pmk,32);
    }
    if(task_start(&radio_task,&wifi,quz_task)){
        wifi.status="Reading firmware";return 1;
    }
    sta_clear(&request_quz,sizeof request_quz);
    wifi.status="Radio task unavailable";return 0;
}
static int quz_join(const UINT8 *name,UINTN n,const UINT8 *pmk){
    return name&&pmk&&n&&n<=32&&quz_submit(WIFI_SCAN,name,n,pmk);
}
static void quz_load(int start){quz_submit(start,NULL,0,NULL);}
static void quz_service(void){
    if(!wifi.scanning)return;
    wifi.seen=wifi_irqs;
    wifi.next=ticks()+ticks_ms(20);
    quz_receiving=1;
    const char *error=quz_poll(quz.dma);
    quz_receiving=0;
    if(!wifi.scanning){quz_stop();return;}
    if(error||radio_cancel){sta_stop(error?error:"Disconnected");radio_cancel=0;}
    else if(wifi.scanning)sta_tick();
}
