// MT_VEND_READ_EXT, mt792x_usb.c and usb.c. wValue is the high word.
static int mt_usb_read(XSlot *s,UINT32 address,UINT32 *value){
    zero(s->data,4);
    if(!xctrl(s,0x63df,address>>16,address&65535,4))return 0;
    *value=s->data[0]|(unsigned)s->data[1]<<8|(unsigned)s->data[2]<<16|(unsigned)s->data[3]<<24;
    return *value!=~0u;
}
static void mt_usb_probe(XSlot *s,unsigned config){
    MtEndpoints *ep=&s->mt_ports;
    if(s->speed<3||s->speed>5||ep->packet!=(s->speed==3?512u:1024u))return;
    xcontext(s,0,0);
    for(unsigned i=0;i<8;i++){
        if(!xring(s->mt_ring+i))return;
        xendpoint(s,s->mt_ring+i,i<2?ep->in[i]:ep->out[i-2],
                  i<2?X_BULK_IN:X_BULK_OUT,ep->packet,0);
    }
    if(!xcommit_endpoints(s)||s->retiring||!xctrl(s,0x900,config,0,0))return;
    UINT32 chip,rev;
    if(!mt_usb_read(s,0x70010200,&chip)||chip!=0x7961||
       !mt_usb_read(s,0x70010204,&rev))return;
    s->mt_chip=chip;s->mt_rev=rev&255;
}
