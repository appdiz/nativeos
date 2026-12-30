#include <assert.h>
#include <stdio.h>
#include "native.c"

static unsigned turns,discoveries,paint,timers_due,ethernet;
static int progress(void *ctx,Engine *e){
    unsigned *n=ctx;
    (*n)++;
    return *n==100?IO_DONE:IO_PENDING;
}
static int parked(IoRequest *wait){
    assert(wait->cap==UINT64_MAX);
    Engine e={*(UINT64 *)wait->ctx-1,UINT64_MAX};
    assert(io_resume(wait,&e)==IO_PENDING&&e.delay==1);
    io_advance(&e);
    wifi_irqs++;
    turns++;
    return io_resume(wait,&e);
}
static int transmit(const UINT8 *frame,unsigned n){
    assert(n==342&&frame[12]==8&&frame[13]==0);
    discoveries++;
    return 1;
}

static int stopped,probes;
static int match(Device *d){probes++;return d->key==2;}
static void shutdown_radio(void){stopped++;wifi.scanning=0;}
static void pending_scan(void){assert(0);}
int main(void){
    Device a={.id=0xa0f08086,.key=1,.class_rev=0x02800020};
    Device b=a;b.key=2;
    const RadioDriver mock={.id=a.id,.probe=match,.stop=shutdown_radio,.send=transmit};
    assert(!radio_bind(&mock,&a)&&!radio_device&&!radio&&module_pci_free(&a));
    assert(radio_bind(&mock,&b)&&!module_pci_free(&b));
    assert(!radio_bind(&mock,&a)&&probes==2&&module_pci_free(&a));
    wifi.dev=&a;assert(!module_pci_free(&a));wifi.dev=NULL;
    hz=1000000000;
    for(unsigned cable=0;cable<2;cable++){
        wired.addr=cable?0xc0000201:0;
        IPv4Lease previous=wired;
        sta.phase=STA_UP;sta.ip.lease=10;sta.expiry=ticks()-11*hz;
        sta_tick();
        assert(sta.phase==STA_DHCP&&discoveries==cable+1);
        assert(!__builtin_memcmp(&wired,&previous,sizeof wired));
    }
    wifi.scanning=1;radio_task.run=pending_scan;
    IoWork jobs[3];
    assert(io_submit(jobs,progress,&paint,&paint));
    assert(io_submit(jobs+1,progress,&timers_due,&timers_due));
    assert(io_submit(jobs+2,progress,&ethernet,&ethernet));
    io_park=parked;quz.deadline=ticks()+hz;
    for(int i=0;i<100;i++)assert(quz_event(ticks()+hz/2)==IO_DONE);
    assert(paint==100&&timers_due==100&&ethernet==100&&!io_work);
    quz.deadline=ticks()-1;
    assert(quz_event(ticks()+hz)==IO_TIMEOUT&&turns==100);
    quz.deadline=ticks()+hz;
    radio_disconnect();
    assert(radio_cancel&&quz_event(ticks()+hz)==IO_FAILED&&turns==100&&!radio_idle(NULL)&&!stopped);
    radio_task.run=NULL;
    radio_disconnect();
    assert(!radio_cancel&&!wifi.scanning&&stopped==1);
    sta.phase=STA_UP;wifi.scanning=1;
    radio_stop();radio_stop();
    assert(stopped==2&&sta.phase==STA_IDLE&&!wifi.scanning&&radio_closing);
    puts("PASS QuZ IRQ dispatch with mock UI, timer and Ethernet owners, Wi-Fi lease with/without cable");
    puts("PASS PCI ownership, failed probe, second adapter, scan cancellation and idempotent shutdown");
}
