// QuZ/JF1 API 77. Check the radio and subsystem, not the computer model.
extern UINTN quz_size(void);
extern const char *quz_start(volatile UINT8 *,UINT8 *,const UINT8 *,const UINT8 *,UINTN,const UINT8 *);
#include "channels.h"
EngineChannel quz_channels[Q_COUNT];
extern const char *quz_dispatch(UINT8 *,int,UINT64);
extern int quz_close(void);
static struct {
    Device *dev;
    volatile UINT8 *regs;
    UINT8 *dma;
    UINT16 command;
    UINT64 deadline;
    int kick;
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
UINT64 quz_due(unsigned ms){return channel_deadline(ticks(),ticks_ms(ms));}
void quz_kick(void){quz.kick=1;wifi.next=ticks();}
void quz_reset_delay(void){
    // SW_RESET settling interval shared with iwl8265.h.
    io_settle(&wifi,ticks_ms(6));
}
int quz_route(void){
    if(!quz.dev->msi||!io_park||radio_cancel||power_pending)return 0;
    // One legacy MSI. MSI-X needs a different cause table and acknowledgement.
    Device single=*quz.dev;
    if(single.msix&&(pci_read(single.key,single.msix)>>31))return 0;
    single.msix=0;
    wifi.seen=wifi_irqs;
    wifi.irq=device_vector(&single,VECTOR_WIFI);
    if(wifi.irq!=1)return 0;
    unmask_device_vector(&single,wifi.irq);
    return 1;
}
static int quz_step(void *ctx,Engine *e){
    if(power_pending||radio_cancel)return IO_FAILED;
    UINT64 seq=wifi_irqs;
    if(wifi.seen!=seq){wifi.seen=seq;return IO_DONE;}
    if(!tick_before(e->now,*(UINT64 *)ctx)||!tick_before(e->now,quz.deadline))return IO_TIMEOUT;
    engine_due(e,*(UINT64 *)ctx);
    engine_due(e,quz.deadline);
    return IO_PENDING;
}
int quz_continue(UINT64 end){
    if(io_checkpoint)io_checkpoint(&wifi);
    UINT64 now=ticks();
    return !power_pending&&!radio_cancel&&tick_before(now,end)&&tick_before(now,quz.deadline);
}
int quz_event(UINT64 end){
    return io_await(quz_step,&end,&wifi,UINT64_MAX);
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
    quz.kick=0;
    int idle=quz_close();
    if(pci_read(quz.dev->key,0)==quz.dev->id){
        if(wifi.irq){
            unsigned m=quz.dev->msi;
            pci_write16(quz.dev->key,m+2,(pci_read(quz.dev->key,m)>>16)&~1u);
            if(pci_read(quz.dev->key,m)&0x10000)idle=0;
            wifi.irq=0;
        }
        pci_write16(quz.dev->key,4,quz.command);
        if((UINT16)quz_command()!=quz.command)idle=0;
    }else idle=0;
    if(!idle){
        quz.failed=1;wifi.status="QuZ DMA stop unconfirmed. Reboot required";return;
    }
    quz_idle_channels();
    sta_clear(quz.dma,quz_size());pages_put((UINTN)quz.dma);quz.dma=NULL;
}
enum { QUZ_BYTES=1322980 };
static UINT8 *quz_firmware;
// Use the firmware inventory before ExitBootServices, without claiming a BAR.
static int quz_present(void){
    for(unsigned i=0;i<device_count;i++){
        Device *d=devices+i;
        if(d->assigned&&d->id==0xa0f08086&&d->length[0]>=16384&&
           pci_read(d->key,8)==0x02800020&&pci_read(d->key,44)==0x42a48086&&
           !(pci_read(d->key,4)&5))return 1;
    }
    return 0;
}
static int quz_valid(UINT8 *image,UINTN n){
    static const UINT8 digest[32]={
        0x9b,0xce,0xf1,0x3f,0x87,0x8c,0x4d,0x33,0x10,0x28,0x1f,0xb1,0x55,0xc4,0x09,0xa8,
        0xc0,0xae,0x23,0x6a,0x68,0x9f,0xa7,0xc7,0x81,0x0b,0xce,0x22,0x5c,0x88,0x65,0x0d};
    return image&&n==QUZ_BYTES&&firmware_sha256(image,n,digest);
}
extern int ws_idle(void),ws_stat(const char *,unsigned,unsigned *),ws_close(unsigned);
extern int ws_open(const char *,unsigned,unsigned *);
extern int ws_io(unsigned,int,uint64_t,uint8_t *,unsigned,unsigned *);
static struct {UINT8 ssid[32],pmk[32];unsigned n,start;} request_quz;
static int quz_run(void){
    static const char path[]="/workspace/firmware/iwlwifi-QuZ-a0-jf-b0-77.ucode";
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
    if(!ok||!quz_valid(image,count))wifi.status="Invalid QuZ firmware";
    else if(!request_quz.start)wifi.status="QuZ firmware verified";
    else if(!clock_ready)wifi.status="QuZ timer unavailable";
    else if(!quz_direct_dma())wifi.status="QuZ DMA remapping active or unknown";
    else if((quz_command()&7)!=2||mm32(quz.regs,12))wifi.status="QuZ controller busy";
    else if(!(mm32(quz.regs,0x24)&0x08000000))wifi.status="QuZ radio disabled";
    else{
        quz.command=quz_command();
        quz.dma=dma_pages(quz_size()/4096);
        if(!quz.dma||
           span_type(inherited_types,(UINTN)quz.dma,quz_size())!=MT_WB){
            if(quz.dma)pages_put((UINTN)quz.dma);
            quz.dma=NULL;wifi.status="QuZ DMA unavailable";
        }else if(!quz_bus(0))wifi.status="QuZ bus unavailable";
        else{
            zero((UINT8 *)&wlan,sizeof wlan);
            quz.deadline=quz_due(45000);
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
    UINT64 seq=wifi_irqs;
    int irq=seq!=wifi.seen;
    wifi.seen=seq;
    quz.kick=0;
    quz_receiving=1;
    const char *error=quz_dispatch(quz.dma,irq,ticks());
    quz_receiving=0;
    if(!wifi.scanning){quz_stop();return;}
    if(error||radio_cancel){sta_stop(error?error:"Disconnected");radio_cancel=0;return;}
    sta_tick();
    if(!wifi.scanning)return;
    UINT64 now=ticks();
    Engine e={now,INT64_MAX};
    channel_due(quz_channels+Q_TX,&e);
    if(sta.phase==STA_UP){
        UINT64 seconds=sta.ip.lease;
        if(seconds>INT64_MAX/hz)seconds=INT64_MAX/hz;
        engine_due(&e,channel_deadline(sta.expiry,seconds*hz));
    }else engine_due(&e,sta.ip.deadline);
    wifi.next=quz.kick?now:now+e.delay;
}
