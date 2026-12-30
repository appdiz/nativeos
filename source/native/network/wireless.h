// The radio RX page is reused by the next poll. Keep owned copies while TCP
// borrows its input or waits for room on the station's transmit queue.
enum { WLAN_QUEUE=16 };
typedef struct {
    UINT8 data[WLAN_QUEUE][1514];
    UINT16 size[WLAN_QUEUE];
    unsigned head,count;
} WirelessFrames;
static struct {
    WirelessFrames rx,tx;
    int active,held;
    UINT8 notice[76];
    uint64_t announce;
} wireless;
static unsigned wireless_tail(WirelessFrames *q){
    return (q->head+q->count)%WLAN_QUEUE;
}
static void wireless_pop(WirelessFrames *q){
    q->head=(q->head+1)%WLAN_QUEUE;
    q->count--;
}
static void wireless_input(const UINT8 *frame,UINTN n,const UINT8 *local,UINT32 ip){
    WirelessFrames *q=&wireless.rx;
    if(!wireless.active||ip!=wired.addr||q->count==WLAN_QUEUE||n>1514||n<54||
       !eq(frame,local,6)||!eq(local,tcp_mac,6)||get32(frame+30)!=ip||
       be16(frame+36)!=2222||ipv4(frame,n,6)<20)return;
    unsigned i=wireless_tail(q);
    cp(q->data[i],frame,n);
    q->size[i]=n;q->count++;
}
static int wireless_read(const UINT8 **dst){
    WirelessFrames *q=&wireless.rx;
    if(!dst||wireless.held||!q->count||wireless.tx.count==WLAN_QUEUE)return 0;
    unsigned i=q->head;
    int n=tcp_input(q->data[i],q->size[i]);
    if(!n){wireless_pop(q);return 0;}
    *dst=q->data[i]+14;
    wireless.held=1;
    return n;
}
static void wireless_release(void){
    if(wireless.held){wireless_pop(&wireless.rx);wireless.held=0;}
}
static UINT8 *wireless_buffer(void){
    WirelessFrames *q=&wireless.tx;
    return q->count==WLAN_QUEUE?NULL:q->data[wireless_tail(q)]+14;
}
static void wireless_send(UINTN n){
    WirelessFrames *q=&wireless.tx;
    unsigned i=wireless_tail(q);
    if(q->count<WLAN_QUEUE&&tcp_output(q->data[i],n)){
        q->size[i]=n+14;q->count++;
    }
}
// Limited broadcast, IPv4 UDP with a signed payload and no credentials.
static void wireless_notice(void){
    WirelessFrames *q=&wireless.tx;
    if(q->count)return;
    UINT8 *p=q->data[q->head];
    zero(p,118);
    cp(p,broadcast,6);cp(p+6,tcp_mac,6);put16(p+12,0x800);
    p[14]=0x45;put16(p+16,104);p[22]=1;p[23]=17;
    put32(p+26,wired.addr);put32(p+30,~0u);put16(p+24,checksum(p+14,20,0));
    put16(p+34,41773);put16(p+36,41773);put16(p+38,84);
    cp(p+42,wireless.notice,76);
    q->size[q->head]=118;q->count=1;
}
