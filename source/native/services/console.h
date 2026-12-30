static unsigned acks,icmp_out;
// Fold the half-lease once when DHCP commits. Both RX and idle use the
// same wrap-safe deadline, even for an unusually long lease.
static UINT64 lease_due;
static inline UINT64 renewal_tick(UINT64 start,UINT32 seconds){
    UINT64 duration=ticks_seconds(seconds/2);
    return start+(duration>INT64_MAX?INT64_MAX:duration);
}
static int session_ended;
static int boot_loading=1;
#include "drivers/ethernet/events.h"
// Retain every successful word. An empty entropy pool yields immediately.
typedef struct {UINT64 *words;unsigned used;} SeedRequest;
static int seed_step(void *ctx){
    SeedRequest *r=ctx;
    while(r->used<4){
        UINT8 ok;
        UINT64 word;
        __asm__ volatile("rdseed %0; setc %1":"=r"(word),"=qm"(ok)::"cc");
        if(!ok)return IO_PENDING;
        r->words[r->used++]=word;
    }
    return IO_DONE;
}
static int new_seed(UINT64 seed[4]){
    if(cpu_leaf(0,0).a<7||!(cpu_leaf(7,0).b&(1u<<18)))return 0;
    SeedRequest r={seed,0};
    if(seed_step(&r)==IO_DONE)return 1;
    if(park_probe(seed_step,&r,NULL,ticks()+ticks_ms(10),ticks_us(20))==IO_DONE)return 1;
    for(unsigned i=0;i<4;i++)((volatile UINT64 *)seed)[i]=0;
    return 0;
}
void lab_display(UINT32 event){
    if(event<2)panel.ssh=event+1;
    if(event==2||event==3)panel.identify=event==2;
    paint_charts=1;
}
void lab_fault(void) __attribute__((noreturn));
void lab_fault(void){stop("Console stopped. Power cycle for Windows.");}

#include "network/return_path.h"
#include "network/wireless.h"
#include "network/web_route.h"
void lab_web_finish(unsigned failure);
static int engine_dispatch(void);
void lab_wait(uint64_t tcp_us);
// Only the current executor frame can register a transport callback.
// Return the next TCP service delay in microseconds. Zero means runnable.
typedef UINT64 (*TransportStep)(void *);
static UINT64 transport_due,transport_irq;
static TransportStep transport_step;
static void *transport_arg;
void lab_transport(TransportStep fn,void *arg){
    transport_step=fn;transport_arg=arg;transport_due=0;
}
int lab_read(const UINT8 **dst){
    if(!dst)engine_dispatch();
    if(session_ended)return -1;
    UINT64 now=ticks();
    if(wireless.active)return wireless_read(dst);
    if(quiet_until&&ether_quiet(now))return 0;
    if(!tick_before(now,lease_due)||!ether_online(now)){
        session_ended=1;
        return -1;
    }
    // smoltcp needs a free reply slot paired with each incoming token.
    if(dst&&!tx_credit())return 0;
    UINT8 *packet;
    UINTN n=receive(&packet);
    if(!n)return 0;
    if(dst){
        int len=tcp_input(packet,n);
        if(!len&&web_state==WEB_ACTIVE)len=web_input(packet,n);
        if(len){*dst=packet+14;return len;}
    }
    UINTN ans=respond(packet,n);
    int echo=ans&&be16(packet+12)==0x0800;
    if(ans&&send_reply(ans)&&echo)icmp_out++;
    release_rx();
    return 0;
}
void lab_release(void){if(wireless.active)wireless_release();else release_rx();}
UINT8 *lab_tx(void){
    if(wireless.active)return wireless_buffer();
    UINT8 *buf=tx_buffer();
    // Egress can fill the ring after the RX admission check. Arm TX on
    // that first failed reservation and retry only if credit already returned.
    if(!buf&&!tx_blocked&&tx_credit())buf=tx_buffer();
    if(buf&&tx_blocked)tx_resume();
    return buf?buf+14:NULL;
}
void lab_send(UINTN n){
    if(wireless.active){wireless_send(n);return;}
    if(tcp_output(ring->out[wr],n)||(web_state==WEB_ACTIVE&&web_output(ring->out[wr],n)))send(n+14);
}
#include "session_stack.h"
static void online_loop(void){
    UINT64 seed[4]={0};
    lease_due=wireless.active?0:renewal_tick(ticks(),wired.lease);
    session_ended=0;
    ui_network(NET_ONLINE,wireless.active?0:link_mbps());
    // A fast DHCP server can reply before disk validation and worker
    // startup finish. Continue servicing packets until commands are safe.
    while(boot_loading&&lab_read(NULL)>=0)lab_wait(200000);
    if(!session_ended&&!power_active&&new_seed(seed)){
        web_online=!wireless.active;
        network_session(wired.addr,provisioned?console_keys:NULL,seed);
        web_online=0;
        if(web_state==WEB_PENDING||web_state==WEB_ACTIVE)lab_web_finish(3);
        for(int i=0;i<4;i++)((volatile UINT64 *)seed)[i]=0;
    }
    if(!wireless.active&&tx_blocked)tx_resume();
    if(!session_ended){
        panel.ssh=-1;desktop_draw();
        while(lab_read(NULL)>=0)lab_wait(200000);
    }
    quiet_until=phy_due=lease_due=0;
    timer_cancel(&command_wake);
    lab_listen(); // Forget the return hop, including on a lost link.
    extern void ws_remote_end(void);
    ws_remote_end();
}
