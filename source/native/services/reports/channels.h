// Called only by a local or remote 'dma' snapshot. Sample core 0's
// records without probing a device, walking a DMA ring or waking a worker.
// Each worker publishes its status separately through its own mailbox.
typedef struct {unsigned live,draining;} ChannelCount;
static inline void count_channel(ChannelCount *n,const EngineChannel *c){
    n->live+=channel_live(c);
    n->draining+=channel_draining(c);
}
static void channel_report(Report *r,const char *storage){
    enum { NV,ETH,HOST,ISO,HDA,RADIO,FLIP,COUNT };
    const char *const labels[]={
        storage,"Ethernet","USB xHCI","USB ISO","HD Audio","Wi-Fi","Scanout"
    };
    ChannelCount n[COUNT]={0};
    count_channel(n+NV,&nv_io.lease);
    count_channel(n+NV,&nv_peer.lease);
    count_channel(n+ETH,&rtl_rx);
    count_channel(n+ETH,&rtl_tx);
    for(unsigned i=0;i<xhost_count;i++){
        const XHost *h=xhosts+i;
        count_channel(n+HOST,&h->command.channel);
        for(unsigned j=0;j<h->used;j++){
            const XSlot *s=h->slots_used[j];
            if(!s)continue;
            count_channel(n+HOST,&s->ep0.channel);
            unsigned k=s->cls==USB_AUDIO?ISO:HOST;
            count_channel(n+k,&s->rx.channel);
            count_channel(n+k,&s->tx.channel);
        }
    }
    count_channel(n+HDA,hd.channel);
    count_channel(n+HDA,hd.channel+1);
    if(radio_device&&radio_device==quz.dev){
        for(unsigned i=0;i<Q_COUNT;i++)count_channel(n+RADIO,quz_channels+i);
    }else{
        count_channel(n+RADIO,&iwl_rx);
        count_channel(n+RADIO,&iwl_tx);
        count_channel(n+RADIO,&iwl_request);
        count_channel(n+RADIO,&iwl_pages);
    }
    count_channel(n+FLIP,&gpu.flip);
    SAY("Core 0 DMA channels | live / draining\r\n");
    for(unsigned i=0;i<COUNT;i++){
        SAY("  ");SAY(labels[i]);SAY("  ");DEC(n[i].live);SAY(" / ");DEC(n[i].draining);ENDL();
    }
}
