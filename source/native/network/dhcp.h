#include "lease.h"
// Start the PHY and let it settle while USB, charts and counters run.
// Preserve the controller's reset sequence even when no cable is present.
static void network_loop(void) __attribute__((noreturn));
static void network_loop(void){
    if(!bar){
        ui_network(NET_ABSENT,0);
        usb_online();
        for(;;){engine_dispatch();engine_wait(0,0);}
    }
    UINT16 cmd=nic_prepare();
    UINT64 settled=ticks()+ticks_ms(750),limit=settled+5*hz;
    usb_online();
    while(ticks()<limit){
        engine_dispatch();
        UINT64 t=ticks();
        if(t>=settled){
            if(link_mbps())break;
            ui_network(NET_LINK,0);
        }
        engine_wait(t<settled?settled:limit,0);
    }
    nic_enable(cmd);
    ether_events();
    forget_lease();
    for(;;){
        engine_dispatch();
        int changed=link_changed();
        unsigned speed=link_mbps();
        if(!speed||changed)forget_lease();
        UINT8 *packet;
        UINTN n=receive(&packet);
        if(speed)dhcp_step(ticks(),packet,n);
        if(n)release_rx();
        if(wired.phase==NET_ONLINE){
            acks++;
            online_loop();
            forget_lease();
            ui_network(NET_LINK,0);
            continue;
        }
        ui_network(wired.phase,speed);
        if(!n)engine_wait(wired.deadline,1);
    }
}
