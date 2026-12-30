// MT7921 WFDMA, BAR0 offsets from mt7921/regs.h and mt792x_regs.h.
// Polled MCU boot and scan. Do not recycle a DMA allocation after a failed shutdown.
typedef struct {volatile UINT32 address,control,second,info;} MtDesc;
typedef struct {
    MtDesc download[128],commands[256],events[8],data[1536],wm[512];
    UINT8 tx[2048],rx[8][2048],frames[1536][2048],messages[512][2048];
} MtArena;
typedef struct {
    volatile UINT8 *bar;
    MtArena *arena;
    unsigned head[2],tail;
} MtPci;
static int mt_quarantined;
#define MT_REG(b,o) (*(volatile UINT32 *)((b)+(o)))
static int mt_pci_send(void *bus,int scatter,const UINT8 *data,unsigned n){
    MtPci *p=bus;
    if(!n||n>sizeof p->arena->tx)return 0;
    unsigned idx=p->head[scatter],next=(idx+1)&(scatter?127:255);
    MtDesc *d=(scatter?p->arena->download:p->arena->commands)+idx;
    unsigned reg=scatter?0xd4400:0xd4410;
    cp(p->arena->tx,data,n);
    d->address=(UINTN)p->arena->tx;d->second=0;d->info=0;
    d->control=0x40000000|(n<<16);
    fence();
    MT_REG(p->bar,reg+8)=next;
    if(!io_register(p->bar+reg+12,4,~0u,next,ticks_ms(1000),ticks_us(50)))return 0;
    p->head[scatter]=next;
    return 1;
}
static int mt_pci_recv(void *bus,UINT8 *data,unsigned cap){
    MtPci *p=bus;
    unsigned i=p->tail;
    MtDesc *d=p->arena->events+i;
    if(!io_register(&d->control,4,1u<<31,1u<<31,ticks_ms(3000),ticks_us(100)))return -1;
    fence();
    unsigned ctrl=d->control,n=(ctrl>>16)&0x3fff;
    if(!(ctrl&(1u<<30))||n>2048||n>cap)return -1;
    cp(data,p->arena->rx[i],n);
    d->second=0;d->info=0;d->control=2048<<16;
    fence();
    MT_REG(p->bar,0xd4508)=i;
    p->tail=(i+1)&7;
    return n;
}
static void mt_pci_ring(volatile UINT8 *reg,MtDesc *d,unsigned count){
    MT_REG(reg,0)=(UINTN)d;MT_REG(reg,4)=count;
    MT_REG(reg,8)=0;MT_REG(reg,12)=0;
}
static void mt_rx_ring(volatile UINT8 *reg,MtDesc *desc,UINT8 buf[][2048],unsigned n){
    for(unsigned i=0;i<n;i++){
        desc[i].address=(UINTN)buf[i];
        desc[i].control=2048<<16;
    }
    mt_pci_ring(reg,desc,n);
    fence();MT_REG(reg,8)=n-1;
}
static int mt_drain_ring(volatile UINT8 *reg,MtDesc *desc,UINT8 buf[][2048],unsigned count,unsigned *tail){
    for(unsigned j=0;j<32;j++){
        unsigned i=*tail;
        unsigned ctrl=desc[i].control;
        if(!(ctrl>>31))break;
        fence();
        unsigned n=(ctrl>>16)&0x3fff;
        if(!(ctrl&(1u<<30))||n>2048)return -1;
        int done=mt_scan_packet(buf[i],n);
        desc[i].address=(UINTN)buf[i];desc[i].second=0;desc[i].info=0;
        desc[i].control=2048<<16;fence();MT_REG(reg,8)=i;
        *tail=(i+1)%count;
        if(done)return 1;
    }
    return 0;
}
static const char *mt_pci_scan(MtMcu *m,MtPci *p){
    MtArena *a=p->arena;
    unsigned data=0,wm=0;
    if(!mt_begin_scan(m))return "MT7921 scan request failed";
    UINT64 until=ticks()+ticks_ms(15000);
    while(tick_before(ticks(),until)){
        int rc=mt_drain_ring(p->bar+0xd4520,a->data,a->frames,1536,&data);
        if(!rc)rc=mt_drain_ring(p->bar+0xd4540,a->wm,a->messages,512,&wm);
        if(!rc)rc=mt_drain_ring(p->bar+0xd4500,a->events,a->rx,8,&p->tail);
        if(rc)return rc==1?"MT7921 scan complete":"MT7921 RX invalid";
        io_delay(ticks_ms(1));
    }
    return "MT7921 scan timed out";
}
static int mt_pci_idle(volatile UINT8 *bar){
    MT_REG(bar,0xd4208)&=~0x18208005u;
    return io_register(bar+0xd4208,4,15,0,ticks_ms(100),ticks_ms(1));
}
static const char *mt_pci_download(volatile UINT8 *bar,UINT16 cmd,const MtBlob *patch,const MtBlob *wm,int scan){
    Device *d=mt_pci;
    MtArena *a=(void *)(UINTN)pages_get((sizeof(MtArena)+4095)/4096,1);
    if(!a)return "MT7921 DMA32 unavailable";
    if(!cache_dma((UINT8 *)a,sizeof *a)){
        pages_put((UINTN)a);return "MT7921 DMA mapping failed";
    }
    zero((UINT8 *)a,sizeof *a);
    const char *error="MT7921 reset failed";
    UINT32 saved=MT_REG(bar,0xfe24c),pm=MT_REG(bar,0x10194);
    if(saved==~0u||pm==~0u){pages_put((UINTN)a);return "MT7921 device unavailable";}
    MT_REG(bar,0xfe24c)=(saved&0xffff0000)|0x1800;
    if((MT_REG(bar,0xfe24c)&65535)!=0x1800)goto out;
    MT_REG(bar,0x40140)&=~1u;
    io_delay(ticks_ms(50));
    MT_REG(bar,0x40140)|=1;
    if(!io_register(bar+0x40140,4,16,16,ticks_ms(500),ticks_ms(1)))goto out;
    MT_REG(bar,0xd4204)=0;
    if(!mt_pci_idle(bar))goto out;
    MT_REG(bar,0xd42b0)&=~64u;
    MT_REG(bar,0xd6004)|=1u<<28;
    MT_REG(bar,0xd4100)&=~48u;
    MT_REG(bar,0xd4100)|=48;
    for(unsigned i=0;i<256;i++)a->commands[i].control=1u<<31;
    for(unsigned i=0;i<128;i++)a->download[i].control=1u<<31;
    for(unsigned i=0;i<8;i++){
        a->events[i].address=(UINTN)a->rx[i];
        a->events[i].control=2048<<16;
    }
    mt_pci_ring(bar+0xd4400,a->download,128);
    mt_pci_ring(bar+0xd4410,a->commands,256);
    mt_pci_ring(bar+0xd4500,a->events,8);
    mt_rx_ring(bar+0xd4520,a->data,a->frames,1536);
    mt_rx_ring(bar+0xd4540,a->wm,a->messages,512);
    MT_REG(bar,0xd4680)=4;
    for(unsigned i=2;i<=5;i++)MT_REG(bar,0xd4680+4*i)=((i-1)<<22)|4;
    for(unsigned i=0;i<7;i++)MT_REG(bar,0xd4600+4*i)=((5+i)<<22)|4;
    MT_REG(bar,0xd4640)=0x03400004;MT_REG(bar,0xd4644)=0x03800004;
    MT_REG(bar,0xd420c)=~0u;MT_REG(bar,0xd42f0)=0;
    MT_REG(bar,0xd4208)|=0x5020b870;
    fence();MT_REG(bar,0xd4508)=7;
    MT_REG(bar,0xfe24c)=(saved&0xffff0000)|0x1806;
    if((MT_REG(bar,0xfe24c)&65535)!=0x1806)goto out;
    MT_REG(bar,0x40010)=2;
    if(!io_register(bar+0x40010,4,1,0,ticks_ms(500),ticks_ms(1)))goto out;
    MT_REG(bar,0x10194)=pm|256;
    if(pci_read(d->key,0)!=d->id)goto out;
    pci_write16(d->key,4,cmd|0x406);
    if((UINT16)pci_read(d->key,4)!=(cmd|0x406))goto out;
    MT_REG(bar,0xd4208)|=5;MT_REG(bar,0x2120)|=2;
    MtPci pci={.bar=bar,.arena=a};
    MtMcu mcu={&pci,mt_pci_send,mt_pci_recv,0};
    error=mt_boot_mcu(&mcu,patch,wm);
    if(!error&&!io_register(bar+0xe00f0,4,3,3,ticks_ms(1500),ticks_ms(1)))
        error="MT7921 firmware timeout";
    if(!error&&scan)error=mt_pci_scan(&mcu,&pci);
out:
    if(pci_read(d->key,0)==d->id){
        int idle=mt_pci_idle(bar);
        pci_write16(d->key,4,(cmd|2)&~4u);
        MT_REG(bar,0xfe24c)=saved;MT_REG(bar,0x10194)=pm;
        if(idle&&!(pci_read(d->key,4)&4)){
            static const unsigned rings[]={0xd4400,0xd4410,0xd4500,0xd4520,0xd4540};
            for(unsigned i=0;i<sizeof rings/sizeof rings[0];i++){
                MT_REG(bar,rings[i]+4)=0;
                MT_REG(bar,rings[i])=0;
            }
            fence();
            pages_put((UINTN)a);
            return error;
        }
    }
    mt_quarantined=1;
    return "MT7921 DMA stop failed / reboot";
}
#undef MT_REG
