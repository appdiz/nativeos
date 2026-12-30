#include "lease.h"
// Foreground only, one fixed-size record on state changes. The other OS
// can relay the last observation through its own authenticated boot log.
static void radio_checkpoint(void){
    static UINT64 next;
    static UINT8 previous[192];
    if(!paired_usb||boot_loading||!ws_idle()||power_pending||
       (next&&tick_before(ticks(),next)))return;
    next=ticks()+ticks_ms(2000);
    UINT8 record[192]={0};
    Report report={record,0,sizeof record-1};
    radio_report(&report,0);
    if(eq(record,previous,sizeof record))return;
    unsigned h,n=0;
    if(ws_open("/workspace/dell-radio.log",2|8|16,&h))return;
    int result=ws_io(h,1,0,record,sizeof record,&n);
    if(!ws_close(h)&&!result&&n==sizeof record)cp(previous,record,n);
}
static void wifi_restore(void){
    static UINT64 next;
    if(!radio||profile_checked||profile_auto||radio->busy()||!ws_idle()||
       (next&&tick_before(ticks(),next)))return;
    next=ticks()+ticks_ms(3000);
    if(!profile_exists()){
        static int prompted;
        unsigned a[3];
        if(!paired_usb||prompted||boot_loading)return;
        if(ws_ready()?ws_stat(profile_path,0,a)==2:
           quz.dev&&quz_boot_image&&ticks()-network_epoch>ticks_ms(15000)){
            prompted=1;
            if(enroll_join())return;
            if(!prompt_wifi.name[0]){
                if(foreground()<0)nav_open(GO_SETTINGS+SEC_WIFI);
                if(!wlan.count)wifi_load(WIFI_UI_SCAN);
                desk.dirty=1;
            }
        }
        return;
    }
    profile_checked=1;
    int result=ui_wifi_profile(NULL,0);
    profile_state=!result?'L':result<0?'F':'A';
    if(!result){
        nav_open(GO_SETTINGS+SEC_WIFI);
        wireless_profile(WIFI_UNLOCK);
        desk.dirty=1;
    }
}
static void wifi_reconnect(void){
    radio_checkpoint();
    wifi_restore();
    static UINT64 retry;
    if(!profile_auto||!radio||radio->busy()||pending_profile[0]||!ws_idle()){
        retry=0;
        return;
    }
    UINT64 now=ticks();
    if(!retry)retry=now+ticks_ms(10000);
    if(tick_before(now,retry))return;
    retry=now+ticks_ms(30000);
    if(!ui_wifi_profile(NULL,0))profile_auto=0;
}
// A single authenticated console owns the TCP stack until its link goes down.
static int wireless_online(void){
    UINT32 ip=wireless_ip();
    if(!ip||!provisioned||boot_loading)return 0;
    radio_checkpoint();
    wired.addr=ip;
    tcp_mac=quz.ip?quz_local():sta.local;
    wireless.active=1;
    if(paired_usb){
        extern void lab_wifi_notice(const UINT8 *,UINT32,UINT8 *);
        lab_wifi_notice(console_keys,ip,wireless.notice);
    }
    online_loop();
    zero((UINT8 *)&wireless,sizeof wireless);
    tcp_mac=mac;
    wired.addr=0;
    ui_network(bar?NET_LINK:NET_ABSENT,0);
    return 1;
}
// Start the PHY and let it settle while USB, charts and counters run.
// Preserve the controller's reset sequence even when no cable is present.
static void network_loop(void) __attribute__((noreturn));
static void network_loop(void){
    if(!bar||paired_usb){
        ui_network(NET_ABSENT,0);
        usb_online();
        for(;;){
            engine_dispatch();
            wifi_reconnect();
            if(!wireless_online())engine_wait(0,0);
        }
    }
    UINT16 cmd=nic_prepare();
    UINT64 settled=ticks()+ticks_ms(750),limit=settled+5*hz;
    usb_online();
    while(ticks()<limit){
        engine_dispatch();
        UINT64 t=ticks();
        if(t>=settled){
            if(wireless_ip())break;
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
        if(!speed||wired.phase==NET_RETRY){
            wifi_reconnect();
            if(wireless_online()){forget_lease();continue;}
        }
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
