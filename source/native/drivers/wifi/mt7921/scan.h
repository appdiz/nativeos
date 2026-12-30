// Connac2 START_HW_SCAN, version 1. No probe requests or directed SSIDs.
static unsigned mt_scan_id;
static int mt_begin_scan(MtMcu *m){
    enum {IE=226,EXT=IE+600,BSSID=EXT+4+64+216,REQ=BSSID+12+64};
    UINT8 packet[64+REQ]={0},*r=packet+64;
    mt_header(m,packet,sizeof packet,3);
    packet[38]=1;
    mt_scan_id=mt_scan_id%127+1;
    r[0]=mt_scan_id;r[3]=1;r[6]=32;r[7]=1;
    for(unsigned i=0;i<6;i++)r[BSSID+i]=255;
    zero((UINT8 *)&wlan,sizeof wlan);
    return m->send(m->bus,0,packet,sizeof packet);
}
static int mt_scan_packet(const UINT8 *b,unsigned n){
    if(n<24)return 0;
    unsigned word=mt_word(b,0),size=word&65535,type=word>>27;
    if(size>n||size<24)return 0;
    if(type==7&&((word>>16)&15)!=1)
        return size>36&&b[28]==13&&b[36]==mt_scan_id;
    if(type!=2&&type!=7&&type!=8)return 0;
    unsigned flags=mt_word(b+4,0),fmt=mt_word(b+8,0);
    if((flags&0x0e000000)||(fmt&0x01002000))return 0;
    if((flags&0x8000)&&!(flags&0x2000))return 0;
    unsigned off=24+2*((fmt>>14)&3);
    static const UINT8 extra[]={16,8,8,16,72};
    for(unsigned i=0;i<5;i++)if(flags&(1u<<(11+i)))off+=extra[i];
    if(off<size&&b[13])wlan_beacon(b+off,size-off,b[13],0);
    return 0;
}
