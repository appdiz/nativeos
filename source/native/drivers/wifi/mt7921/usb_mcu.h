// Linux v6.12 mt792x_usb.c: one synchronous transfer at a time during ROM boot.
// The page and rings belong to the slot until xdetach confirms Disable Slot.
static int mt_usb_write(XSlot *s,unsigned reg,unsigned value){
    mt_put(s->data,value);
    return xctrl(s,0x665f,reg>>16,reg&65535,4);
}
static int mt_usb_change(XSlot *s,unsigned reg,unsigned mask,unsigned bits){
    UINT32 v;
    return mt_usb_read(s,reg,&v)&&mt_usb_write(s,reg,(v&~mask)|bits);
}
static int mt_usb_wait(XSlot *s,unsigned reg,unsigned mask,unsigned want,unsigned ms){
    while(ms--){
        UINT32 v;
        if(!mt_usb_read(s,reg,&v))return 0;
        if((v&mask)==want)return 1;
        io_delay(ticks_ms(1));
    }
    return 0;
}
static int mt_usb_dma(XSlot *s){
    const unsigned cfg=0x7c024208;
    for(unsigned i=0;i<7;i++){
        unsigned ring=i<5?i:i+11;
        unsigned base=i<5?0x80+i*64:0x280+(i-5)*64;
        if(!mt_usb_change(s,0x7c024600+4*ring,0xffff00ff,(base<<16)|4))return 0;
    }
    if(!mt_usb_change(s,cfg,1u<<27,0x10200205)||
       !mt_usb_change(s,0x7c026010,0xffff0000,0xffe00000)||
       !mt_usb_change(s,0x7c02600c,1u<<16,0)||
       !mt_usb_change(s,0x7c02601c,0x0fff0fff,1))return 0;
    for(unsigned i=0;i<16;i++)
        if(!mt_usb_write(s,0x7c026020+4*i,i<5?0x0fff0003:0))return 0;
    const unsigned maps[]={0x32013201,0x32013201,0x55555444,0x55555444,0x76540132,0xfedcba98};
    for(unsigned i=0;i<6;i++)if(!mt_usb_write(s,0x7c026060+4*i,maps[i]))return 0;
    if(!mt_usb_change(s,0x54000120,0,2)||
       !mt_usb_change(s,0x74000018,0x8ffff,0xd40000)||
       !mt_usb_change(s,0x7400000c,255,0)||
       !mt_usb_wait(s,cfg,8,0,5)||!mt_usb_change(s,cfg,4,0)||
       !mt_usb_change(s,0x7c027030,0,64)||!mt_usb_change(s,cfg,0,4))return 0;
    if(!xctrl(s,0x01de,0x7401,0x1890,4))return 0;
    UINT32 reset=mt_word(s->data,0);
    if(reset==~0u)return 0;
    mt_put(s->data,reset&~0x7003f0u);
    return xctrl(s,0x025e,0x7401,0x1890,4);
}
static int mt_usb_send(void *bus,int scatter,const UINT8 *p,unsigned n){
    XSlot *s=bus;
    if(s->retiring||!n||n>2048)return 0;
    unsigned end=((n+3)&~3u)+8;
    zero(s->data,end);mt_put(s->data,n);cp(s->data+4,p,n);
    XRing *q=&s->mt_ring[2+scatter];
    if(!channel_begin(&q->channel,channel_deadline(ticks(),ticks_ms(1000))))return 0;
    UINT64 trb=xpush(q,(UINTN)s->data,end,(1<<10)|32);
    xkick(s,s->mt_ports.out[scatter]);
    unsigned left=0;
    return xtransfer(s,q,s->mt_ports.out[scatter],trb,&left)==1&&!left&&!s->retiring;
}
static int mt_usb_recv(void *bus,UINT8 *p,unsigned cap){
    XSlot *s=bus;
    if(s->retiring)return -1;
    XRing *q=s->mt_ring;
    if(!channel_begin(&q->channel,channel_deadline(ticks(),ticks_ms(3000))))return -1;
    UINT64 trb=xpush(q,(UINTN)s->data,4096,(1<<10)|32|4);
    xkick(s,s->mt_ports.in[0]);
    unsigned left=0,rc=xtransfer(s,q,s->mt_ports.in[0],trb,&left);
    if(s->retiring||(rc!=1&&rc!=13)||left>4096||4096-left>cap)return -1;
    cp(p,s->data,4096-left);return 4096-left;
}
static const char *mt_usb_scan(MtMcu *m){
    if(!mt_begin_scan(m))return "MT7921U scan request failed";
    UINT8 buf[4096];
    UINT64 until=ticks()+ticks_ms(15000);
    while(tick_before(ticks(),until)){
        int n=mt_usb_recv(m->bus,buf,sizeof buf);
        if(n<0)return "MT7921U receive failed";
        if(mt_scan_packet(buf,n))return "MT7921U scan complete";
    }
    return "MT7921U scan timed out";
}
static const char *mt_usb_boot(XSlot *s,const MtBlob *patch,const MtBlob *wm,int scan){
    MtMcu mcu={s,mt_usb_send,mt_usb_recv,0};
    UINT32 state;
    if(!mt_usb_read(s,0x7c0600f0,&state))return "MT7921U register error";
    if((state&3)==3&&!s->mt_started)return "MT7921U replug required";
    if((state&3)==3)return scan?mt_usb_scan(&mcu):"MT7921U already running";
    s->mt_started=0;
    if(!xctrl(s,0x045f,0,1,0)||!mt_usb_wait(s,0x7c0600f0,1,1,500))return "MT7921U power timeout";
    if(!mt_usb_dma(s)||!mt_usb_change(s,0x74000008,0,8))return "MT7921U DMA setup failed";
    const char *err=mt_boot_mcu(&mcu,patch,wm);
    if(!s->retiring&&!mt_usb_change(s,0x74000008,8,0))return "MT7921U queue reset failed";
    if(err)return err;
    if(!mt_usb_wait(s,0x7c0600f0,3,3,1500))return "MT7921U firmware timeout";
    s->mt_started=1;
    return scan?mt_usb_scan(&mcu):NULL;
}
