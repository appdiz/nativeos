// xHCI root ports and bounded hub trees. IRQs wake core 0, which drains the event ring,
// debounces connections and frees device DMA only after Disable Slot.
static void desktop_key(unsigned,unsigned);
#include "keyboard.h"
#include "../wifi/linux_ids.h"
#include "config.h"
#include "hid.h"
#include "../../core/dma.h"
typedef struct MouseInput MouseInput;
typedef volatile UINT32 XTrb[4];
typedef struct {XTrb *p;UINT16 tail;UINT8 cycle,ep;unsigned stages;EngineChannel channel;} XRing;
enum { X_RUNNING=10,X_HALTING,X_HALT_FAILED };
enum { X_MOUNTS=8 }; // Filesystem volume names are independent of controller slots.
typedef struct XHost XHost;
typedef struct XCompletion XCompletion;
typedef struct XSlot {
    XHost *host;
    struct UsbAudio *audio;
    unsigned diag,slot,port,speed,vid,pid,wifi_usb,cls,protocol,in,out,ready,keys;
    UINT64 capacity;
    UINT32 sector_size,tag;
    unsigned phase,sense,stalls,writable,ejected,protection,cache,mode;
    unsigned failed_io,failed_phase,failed_lba,failed_result,writes,slowest;
    UINT8 *input,*output,*data;
    XRing ep0,rx,tx;
    MtEndpoints mt_ports;
    XRing mt_ring[8];
    unsigned mt_chip,mt_rev,mt_started;
    UINT64 pending,probe_due;
    unsigned probe_tries,storage_probe;
    unsigned retiring,packet,route,tt,ports,changes,waiting;
    BootKeyboard keyboard;
    unsigned iface,led_sent;
    MouseInput *mouse;
    UINT64 led_pending;
    IoMutex serial;
    unsigned users,ejecting;
} XSlot;
// The xHC can address at most 32 contexts of 64 bytes. Store the CPU-only
// record after that range and release the page last on successful removal.
enum { SLOT_RECORD=32*64 };
_Static_assert(SLOT_RECORD+sizeof(XSlot)<=4096,"slot page overflow");
enum { ROOT_IDLE,ROOT_RESET,ROOT_RECOVER };
typedef struct {UINT64 due;unsigned waiting,phase;} RootPort;
struct XHost {
    Device *dev;
    volatile UINT8 *cap,*op,*db,*intr;
    unsigned ports,slots,stride,head,cycle,state,used,code;
    unsigned mode,changes,attached,removed,quarantined,last_port,last_connected;
    UINT64 seen,due;
    RootPort *root;
    XRing command;
    XTrb *events;
    UINT64 *dcbaa;
    XSlot **slots_used,*address_hub;
    unsigned address_port,cursor;
    XCompletion *waits;
    IoMutex command_lock;
    unsigned command_fault;
    IoTask task;
};
static XHost *xhosts;
static unsigned xhost_count;
static XHost *xhost_for(const Device *d){
    for(unsigned i=0;i<xhost_count;i++)if(xhosts[i].dev==d)return xhosts+i;
    return NULL;
}
static void retire_branch(XHost *,unsigned,unsigned);
static unsigned usb_more,usb_polling,usb_closing,usb_pins,usb_starting;
// A sleeping caller or lock waiter still has a live reference. Retirement
// blocks new users immediately. The last release wakes the topology task.
static int xpin(XSlot *s){
    if(!s||s->retiring)return 0;
    s->users++;usb_pins++;
    return 1;
}
static void xunpin(XSlot *s){
    usb_pins--;
    if(!--s->users&&s->retiring)s->host->due=1;
}
static void xunlock(XSlot *s){
    io_unlock(&s->serial);
    xunpin(s);
}
static int xlock(XSlot *s){
    if(!xpin(s))return 0;
    io_lock(&s->serial);
    if(!s->retiring)return 1;
    xunlock(s);
    return 0;
}
static inline int usb_idle(void){
    if(usb_starting||usb_pins)return 0;
    for(unsigned i=0;i<xhost_count;i++)if(xhosts[i].task.run||xhosts[i].waits)return 0;
    return 1;
}
// Only foreground code changes topology. Maintain one invalidation counter
// instead of summing per-host diagnostics on every network packet.
static unsigned usb_revision;
static void xport_change(XHost *hc,unsigned port,UINT32 st){
    hc->changes++;hc->last_port=port;hc->last_connected=st&1;
    usb_revision++;
}
// No live slot pointer crosses removal. A released key can leave one
// harmless early alarm, but never a repeated key from a retired device.
static UINT64 repeat_due;
static inline void repeat_hint(UINT64 due){
    if(due&&(!repeat_due||tick_before(due,repeat_due)))repeat_due=due;
}
static void usb_repeats(UINT64 now){
    if(!repeat_due||tick_before(now,repeat_due))return;
    repeat_due=0;
    for(unsigned i=0;i<xhost_count;i++){
        XHost *hc=xhosts+i;
        if(hc->state!=X_RUNNING)continue;
        for(unsigned j=0;j<hc->used;j++){
            XSlot *s=hc->slots_used[j];
            if(!s||s->retiring||!s->ready||!s->keyboard.due)continue;
            keyboard_tick(&s->keyboard,now,hz);
            repeat_hint(s->keyboard.due);
        }
    }
}
#include "controller.h"
#include "endpoints.h"
static unsigned xfree_index(XHost *hc){
    unsigned i=0;
    while(i<hc->used&&hc->slots_used[i])i++;
    return i;
}
static XSlot *xfind(XHost *hc,unsigned port,unsigned route){
    for(unsigned i=0;i<hc->used;i++){
        XSlot *s=hc->slots_used[i];
        if(s&&s->port==port&&s->route==route)return s;
    }
    return NULL;
}
// A nonzero address_port reserves address zero until Address Device.
// A NULL hub with a reservation means the owner is a root port.
static void xrelease_address(XHost *hc){
    hc->address_hub=NULL;hc->address_port=0;
}
static void retire_branch(XHost *hc,unsigned root,unsigned route){
    for(unsigned i=0;i<hc->used;i++){
        XSlot *s=hc->slots_used[i];
        if(!s)continue;
        if(s->port==root&&!s->retiring&&usb_branch(route,s->route)){
            if(hc->address_hub==s)xrelease_address(hc);
            xslot_stop(s,0);
            s->probe_due=0;
            s->retiring=1;s->pending=0;s->ready=0;
            if(hc->waits)io_again=1;
        }
    }
    hc->due=1;
}
// PORTSC has mixed access types. Preserve power, indicators and wake enables,
// never echo PED (write one to disable) or strobe a link change.
static void xclear(volatile UINT8 *reg,UINT32 st){
    if(st&0xfe0000){
        xwr(reg,0,st&(0xe000e00u|0xfe0000u));
        (void)mm32(reg,0);
    }
}
static void xchange(XHost *hc,unsigned port){
    if(!port||port>hc->ports)return;
    volatile UINT8 *reg=xport(hc,port);
    UINT32 st=mm32(reg,0);
    if(st==0xffffffff)return;
    xclear(reg,st);
    if(hc->state!=X_RUNNING)return;
    RootPort *p=hc->root+port;
    if(!(st&(1u<<17))){
        // A Port Reset Change normally arrives well before the watchdog.
        if(p->phase==ROOT_RESET&&(st&(1u<<21))&&!(st&16)){
            p->phase=ROOT_RECOVER;p->due=ticks()+ticks_ms(20);hc->due=1;
        }
        return;
    }
    if(p->phase!=ROOT_IDLE)xrelease_address(hc);
    xport_change(hc,port,st);
    // A quick replug can produce just one latched change with CCS already set.
    retire_branch(hc,port,0);
    *p=(RootPort){.due=(st&1)?ticks()+ticks_ms(100):0};
    hc->due=1;
}
#include "pointer.h"
static void xinput_post(XSlot *s){
    XRing *ring=s->mouse?&s->tx:&s->rx;
    if(s->retiring||!channel_begin(&ring->channel,0))return;
    UINT8 *buf=s->data+(s->cls==USB_HUB?3072:KEY_DATA);
    s->pending=xpush(ring,(UINTN)buf,s->packet,(1<<10)|32|4);
    xkick(s,s->in);
}
// Asynchronous HID SET_REPORT. Keep OUT data separate from interrupt IN.
static unsigned lock_leds=1;
static void xled(XSlot *s){
    if(s->led_pending||s->led_sent==lock_leds||s->retiring||s->cls!=USB_HID||!(s->protocol&1)||
       channel_busy(&s->ep0.channel))return;
    s->data[3072]=lock_leds;s->led_sent=lock_leds;
    s->led_pending=xcontrol_post(s,0x921,0x200,s->iface,s->data+3072,1);
    UINT64 due=s->ep0.channel.end;
    if(s->led_pending&&(!s->host->due||tick_before(due,s->host->due)))s->host->due=due;
}
static void ui_locks(unsigned locks){
    lock_leds=locks;
    for(unsigned j=0;j<xhost_count;j++){
        XHost *hc=xhosts+j;
        for(unsigned i=0;i<hc->used;i++)if(hc->slots_used[i]&&hc->slots_used[i]->ready)xled(hc->slots_used[i]);
    }
}
#include "audio.h"
static void xinput_event(XHost *hc,UINT64 ptr,unsigned slot,unsigned ep,unsigned result,unsigned left){
    if(!slot||slot>hc->used||(!ptr&&result!=14&&result!=15))return;
    XSlot *s=hc->slots_used[slot-1];
    if(!s||s->slot!=slot||s->retiring)return;
    if(s->audio){ua_event(s,ptr,ep,result,left);return;}
    if(!ptr)return;
    if(ep==1){
        if(!s->led_pending||(ptr!=s->led_pending&&!xcontrol_fault(&s->ep0,ptr,result)))return;
        if(result!=1)xcancel(&s->ep0);
        s->led_pending=0;
        if(channel_retire(&s->ep0.channel,channel_ticket(&s->ep0.channel)))xled(s);
        return;
    }
    if(s->mouse&&ep==s->mouse->endpoint){
        if(s->ready)mouse_input(s,ptr,result,left);
        return;
    }
    if(s->pending!=ptr||ep!=s->in)return;
    EngineChannel *c=s->mouse?&s->tx.channel:&s->rx.channel;
    if(!channel_retire(c,channel_ticket(c)))return;
    s->pending=0;
    if((result!=1&&result!=13)||left>s->packet){
        s->ready=0;s->diag=result;
        if(s->cls==USB_HUB)retire_branch(hc,s->port,s->route);
        return;
    }
    unsigned got=s->packet-left;
    if(s->cls==USB_HUB){
        if(got)s->changes|=(s->data[3072]|(got>1?s->data[3073]<<8:0))&((2u<<s->ports)-1);
        hc->due=1;
        return; // Re-arm after class requests acknowledge all changes.
    }
    if(got==8){
        s->keys+=keyboard_report(&s->keyboard,s->data+KEY_DATA,ticks(),hz);
        repeat_hint(s->keyboard.due);
    }
    xinput_post(s);
}
#include "bind_hid.h"
#include "mass_storage.h"
// Enumeration runs only on attachment. Keep it out of the hot event path.
static __attribute__((cold)) void xbind(XHost *,unsigned,unsigned,unsigned,unsigned,unsigned);
#include "hub.h"
#include "../wifi/mt7921/usb.h"
static __attribute__((cold)) int xconfigure(XSlot *s){
    UINT8 *a=s->data;
    if(!xctrl(s,0x680,0x200,0,9)||a[0]!=9||a[1]!=2)return 0;
    unsigned n=u16le(a+2),cfg=a[5];
    if(n<18||n>4096||!cfg||!xctrl(s,0x680,0x200,0,n))return 0;
    s->wifi_usb=mt7921_usb(s->vid,s->pid,a,n,&s->mt_ports);
    if(s->wifi_usb){
        mt_usb_probe(s,cfg);
        return 0; // Endpoints alone do not provide a connected station.
    }
    UsbConfig config;
    if(!usb_config(&config,a,n,s->speed,s->route))return 0;
    UsbInterface f=config.function;
    s->cls=f.cls;s->in=f.in;s->out=f.out;s->protocol=f.protocol;
    switch(s->cls){
    case USB_HID:return xhid(s,&config,cfg);
    case USB_AUDIO:return ua_bind(s,config.audio,cfg);
    case USB_STORAGE:return xstorage_bind(s,f,cfg);
    case USB_HUB:return xhub_bind(s,f,cfg);
    default:return 0;
    }
}
// Use hardware slot IDs as the event index. Enable Slot may choose any
// free ID, so move a failed probe with no ID back to our provisional cell.
static int xassign(XHost *hc,unsigned index,unsigned id){
    if(!id||id>hc->slots)return 0;
    XSlot *s=hc->slots_used[index],*prior=hc->slots_used[id-1];
    if(prior&&prior->slot)return 0;
    hc->slots_used[index]=prior;
    hc->slots_used[id-1]=s;
    if(id>hc->used)hc->used=id;
    s->slot=id;
    return 1;
}
static void xbind(XHost *hc,unsigned index,unsigned port,unsigned route,unsigned speed,unsigned tt){
    if(index>=hc->slots||hc->slots_used[index])return;
    UINT8 *page=xpage(1);
    if(!page)return;
    XSlot *s=(void *)(page+SLOT_RECORD);
    s->host=hc;s->output=page;
    hc->slots_used[index]=s;
    if(index==hc->used)hc->used++;
    hc->attached++;usb_revision++;
    s->port=port;s->speed=speed;s->route=route;s->tt=tt;
    if(!s->speed||s->speed>5)return;
    s->input=xpage(1);s->data=xpage(1);
    if(!s->input||!s->data||!xring(&s->ep0))return;
    unsigned id=0;
    if(!xcommand(hc,s,9<<10,0,&id)||!xassign(hc,index,id))return;
    if(s->retiring)return;
    hc->dcbaa[s->slot]=(UINTN)s->output;
    UINT32 *ctl=(void *)s->input;
    xcontext(s,0,0);
    unsigned packet=s->speed>=4?512:s->speed==3?64:8;
    xendpoint(s,&s->ep0,1,X_CONTROL,packet,0);
    if(!xep_command(s,11,0,(UINTN)ctl))return;
    if(!s->retiring)s->probe_due=ticks()+ticks_ms(5);
}
static __attribute__((cold)) int xdescribe(XSlot *s){
    XHost *hc=s->host;
    UINT32 *ctl=(void *)s->input;
    if(s->retiring||!xctrl(s,0x680,0x100,0,8))return 0;
    if(s->speed==1&&s->data[7]!=8){
        unsigned m=s->data[7];if(m!=16&&m!=32&&m!=64)return 0;
        ctl[1]=2;
        cp(s->input+2*hc->stride,s->output+hc->stride,hc->stride);
        UINT32 *ep=(void *)(s->input+2*hc->stride);
        ep[1]=(ep[1]&65535)|(m<<16);
        if(!xep_command(s,13,0,(UINTN)ctl))return 0;
    }
    if(!xctrl(s,0x680,0x100,0,18)||s->data[0]!=18||s->data[1]!=1)return 0;
    s->vid=u16le(s->data+8);s->pid=u16le(s->data+10);
    return !s->retiring&&xconfigure(s);
}
// Resume only an addressed slot. A storage device may schedule another
// readiness check. Never expose a half-configured or disconnected disk.
static __attribute__((cold)) void xprobe(XSlot *s){
    s->probe_due=0;
    int ok=s->cls==USB_STORAGE?xcapacity(s):xdescribe(s);
    if(s->retiring||s->probe_due)return;
    s->storage_probe=0;
    s->ready=ok;
    usb_revision++;
    if(ok)xmount(s);
    else if(!s->diag&&s->host->code!=1)s->diag=s->host->code;
}
static int root_allowed(const XHost *hc,unsigned port){
    return !hc->address_port||(!hc->address_hub&&hc->address_port==port);
}
static void xattach(XHost *hc,unsigned port){
    RootPort *p=hc->root+port;
    volatile UINT8 *reg=xport(hc,port);
    UINT32 st=mm32(reg,0);
    if(st!=0xffffffff&&(st&(1u<<17))){xchange(hc,port);return;}
    unsigned phase=p->phase;
    *p=(RootPort){0};
    if(phase!=ROOT_IDLE)xrelease_address(hc);
    if(!(st&1)||st==0xffffffff||xfind(hc,port,0))return;
    unsigned index=xfree_index(hc);
    if(index>=hc->slots){p->waiting=1;return;}
    if(phase==ROOT_RESET){
        // Lost interrupt: check once on timeout, with the same recovery
        // interval as the interrupt path. Do not restart a stuck reset.
        if((st&18)!=2)return;
        xclear(reg,st);
        hc->address_port=port;
        p->phase=ROOT_RECOVER;p->due=ticks()+ticks_ms(20);
        return;
    }
    if(!(st&2)){
        if(phase!=ROOT_IDLE)return;
        hc->address_port=port;
        p->phase=ROOT_RESET;p->due=ticks()+hz;
        xwr(reg,0,(st&0xe000e00)|16);
        return;
    }
    xbind(hc,index,port,0,(st>>10)&15,0);
}
static void xdetach(XHost *hc,unsigned index){
    XSlot *s=hc->slots_used[index];
    unsigned id=s->slot;
    // xHCI 4.6.4: consume outstanding transfer events before Disable Slot.
    int disabled=!id||(xstop_endpoint(s,&s->rx)&&xstop_endpoint(s,&s->tx)&&
                       xstop_endpoint(s,&s->ep0)&&xcmd(hc,10,id,0,NULL));
    usb_revision++;
    if(s->audio)ua_disconnect(s);
    if(s->mouse){panel.pointer=panel.buttons=0;desktop_mouse(panel.mx,panel.my,0,0);}
    for(unsigned i=0;i<X_MOUNTS;i++)if(s==usb_disk[i]){
        ws_usb_remove(i);usb_disk[i]=NULL;
    }
    s->pending=0;
    if(!disabled){
        // A timeout does not prove that the controller stopped bus mastering.
        // Never release those pages or reuse this entry until a controller reset.
        s->retiring=2; s->port=256;hc->quarantined++;return;
    }
    xslot_stop(s,1);
    if(id){hc->dcbaa[id]=0;fence();}
    if(s->audio)for(unsigned in=0;in<2;in++)pages_put((UINTN)s->audio->stream[in].pipe.dma);
    for(unsigned j=0;j<8;j++)if(s->mt_ring[j].p)pages_put((UINTN)s->mt_ring[j].p);
    pages_put((UINTN)s->input);
    pages_put((UINTN)s->data);pages_put((UINTN)s->ep0.p);
    pages_put((UINTN)s->rx.p);pages_put((UINTN)s->tx.p);
    hc->slots_used[index]=NULL;
    pages_put((UINTN)s->output);
    while(hc->used&&!hc->slots_used[hc->used-1])hc->used--;
    hc->removed++;
    for(unsigned j=0;j<hc->used;j++){
        XSlot *u=hc->slots_used[j];
        if(!u)continue;
        if(!u->retiring&&u->waiting){u->changes|=u->waiting;u->waiting=0;}
    }
    for(unsigned i=1;i<=hc->ports;i++)if(hc->root[i].waiting){
        hc->root[i].waiting=0;hc->root[i].due=ticks()+ticks_ms(100);
    }
}
static int xheld(const UINT64 *held,unsigned port){
    return (held[port>>6]>>(port&63))&1;
}
// Keep a held branch intact until the last user leaves. Other root ports
// can still advance. Retire children before parents.
// Rebuild the deadline after each action because a command can drain port
// changes, retire other slots or release address zero. Never cache a pointer.
static unsigned xpick(XHost *hc,UINT64 now){
    unsigned item=0,depth=0;
    // xHCI root port IDs are eight bits. Mark pinned branches once.
    UINT64 held[4]={0};
    if(usb_pins)for(unsigned i=0;i<hc->used;i++){
        XSlot *s=hc->slots_used[i];
        if(s&&s->users&&s->retiring==1)held[s->port>>6]|=1ULL<<(s->port&63);
    }
    hc->due=1;
    for(unsigned i=0;i<hc->used;i++){
        XSlot *s=hc->slots_used[i];
        if(!s||s->retiring!=1||xheld(held,s->port))continue;
        unsigned d=usb_depth(s->route);
        if(!item||d>depth){item=hc->ports+1+i;depth=d;}
    }
    if(item)return item;
    unsigned span=hc->ports+hc->used;
    item=hc->cursor;
    UINT64 next=0;
    for(unsigned n=0;n<span;n++){
        item=item<span?item+1:1;
        UINT64 due;
        if(item<=hc->ports){
            if(!root_allowed(hc,item)||xheld(held,item))continue;
            due=hc->root[item].due;
        }else{
            XSlot *s=hc->slots_used[item-hc->ports-1];
            if(!s||s->retiring||xheld(held,s->port))continue;
            due=s->led_pending?s->ep0.channel.end:s->ready&&s->cls==USB_HUB?hub_due(s):s->probe_due;
        }
        if(!due)continue;
        if(due<=now)return item;
        if(!next||due<next)next=due;
    }
    hc->due=next;
    return 0;
}
static __attribute__((cold)) void xtopology(XHost *hc){
    unsigned item=xpick(hc,ticks());
    if(item){
        hc->cursor=item;
        if(item<=hc->ports)xattach(hc,item);
        else{
            unsigned i=item-hc->ports-1;
            XSlot *s=hc->slots_used[i];
            if(s->retiring)xdetach(hc,i);
            else if(s->led_pending){
                // A wedged SET_REPORT must not hold up keyboard input.
                // Leave EP0 fenced until slot release.
                xcancel(&s->ep0);
                s->led_pending=0;
                if(!xstop_endpoint(s,&s->ep0))retire_branch(hc,s->port,s->route);
            }
            else if(s->probe_due)xprobe(s);
            else xhub_service(s);
        }
        xpick(hc,ticks());
    }
    if(xpending(hc))hc->due=1;
}
static void xtopology_run(void){
    xtopology(executing->work.owner);
}
static UINT64 xdelay(XHost *hc,UINT64 now,UINT64 delay,int reserve){
    if(hc->state!=X_RUNNING)return delay;
    // An IRQ is sticky in the per-host sequence until usb_events drains it.
    // An imminent timer can go first. Keep all actual deadlines below.
    if(!reserve&&hc->seen!=usb_irqs)return 0;
    if(!hc->mode&&delay>ticks_ms(1))delay=ticks_ms(1);
    return hc->task.run||usb_closing?delay:remaining(now,delay,hc->due);
}
static int usb_events(XHost *hc,unsigned backlog){
    if(hc->state!=X_RUNNING)return 0;
    UINT64 irq=usb_irqs;
    if(hc->mode&&hc->seen==irq&&!backlog&&
       (hc->task.run||usb_closing||!hc->due||ticks()<hc->due))return 0;
    hc->seen=irq;
    xdrain(hc,NULL);
    return !hc->task.run&&!usb_closing&&hc->due&&ticks()>=hc->due;
}
// A shared wake vector only increments usb_irqs. Each host observes that
// sequence independently and consumes only its own event ring on core 0.
static inline UINT64 usb_window(UINT64 now,UINT64 delay,int reserve){
    if(usb_more)return 0;
    delay=remaining(now,delay,repeat_due);
    for(unsigned i=0;i<xhost_count&&delay;i++)delay=xdelay(xhosts+i,now,delay,reserve);
    return delay;
}
static inline UINT64 usb_delay(UINT64 now,UINT64 delay){
    return usb_window(now,delay,0);
}
// Preserve exclusive foreground claims. Parked USB requests register
// their TRBs instead, so any pass can also drain HID and isochronous data.
static void usb_progress(void *owner){
    for(unsigned i=0;i<xhost_count;i++){
        XHost *hc=xhosts+i;
        if(hc==owner||hc->state!=X_RUNNING)continue;
        if(xpending(hc))xdrain(hc,NULL);
    }
}
// Drain every notified ring before starting a topology action. A busy hub
// cannot consume another host's turn or defer HID and audio completions.
static XHost *usb_ready_host(unsigned backlog){
    static unsigned next;
    unsigned winner=xhost_count;
    for(unsigned i=0;i<xhost_count;i++)
        if(usb_events(xhosts+i,backlog)&&(winner==xhost_count||(winner<next&&i>=next)))winner=i;
    if(winner==xhost_count)return NULL;
    next=winner+1;
    return xhosts+winner;
}
static void usb_service(void){
    unsigned backlog=usb_more;
    usb_more=0;
    XHost *hc=usb_ready_host(backlog);
    if(hc){
        if(!io_park)xtopology(hc);
        else if(!task_start(&hc->task,hc,xtopology_run))hc->due=ticks()+ticks_ms(50);
    }
    if(repeat_due)usb_repeats(ticks());
}
// The startup task alone touches a controller until its DMA rings and
// vector are live and the first command completes. Other hosts can run
// during ownership handoff, reset and the command wait.
static __attribute__((cold)) void xonline(XHost *hc){
    if(xstart(hc)){
        xdrain(hc,NULL);
        UINT64 settled=ticks()+ticks_ms(100);
        for(unsigned i=1;i<=hc->ports;i++){
            volatile UINT8 *reg=xport(hc,i);
            UINT32 st=mm32(reg,0);
            if(st==0xffffffff)continue;
            xclear(reg,st);
            if(st&1)hc->due=hc->root[i].due=settled;
        }
        hc->state=X_RUNNING;
        usb_polling|=!hc->mode;
        usb_revision++;
    }else if(hc->state==5){
        // Keep every page reserved even if a failed start cannot halt.
        xwr(hc->op,0,0);
        if(xwait(hc->op,4,1,1))channel_quiesce(&hc->command.channel);
    }
    usb_starting--;
}
static void xonline_run(void){
    xonline(executing->work.owner);
}
static __attribute__((cold)) void usb_online(void){
    if(xhosts||usb_closing)return;
    unsigned n=0;
    for(unsigned i=0;i<device_count;i++)if((devices[i].class_rev>>8)==0x0c0330)n++;
    if(!n)return;
    xhosts=xpage((n*sizeof(*xhosts)+4095)/4096);
    if(!xhosts)return;
    for(unsigned i=0;i<device_count;i++){
        Device *d=devices+i;
        if((d->class_rev>>8)!=0x0c0330)continue;
        XHost *hc=xhosts+xhost_count++;
        hc->dev=d;hc->state=1;
    }
    usb_starting=n;
    // io_submit prepends tasks. Queue in reverse PCI order for cold boot.
    while(n){
        XHost *hc=xhosts+--n;
        if(!io_park)xonline(hc);
        else if(!task_start(&hc->task,hc,xonline_run)){
            hc->state=0;usb_starting--;
        }
    }
}
// Flush while the controller can still complete transfers. A failed eject
// must reach the power caller before it tears down the desktop or drivers.
static int usb_flush_all(void){
    extern void ws_end(void);
    ws_end();
    for(unsigned i=0;i<X_MOUNTS;i++)if(usb_disk[i]&&!usb_eject(i))return 0;
    return 1;
}
static int usb_halt_probe(void *ctx){
    (void)ctx;
    int result=IO_DONE;
    for(unsigned i=0;i<xhost_count;i++){
        XHost *hc=xhosts+i;
        if(hc->state!=X_HALTING)continue;
        UINT32 status=mm32(hc->op,4);
        if(status==~0u)hc->state=X_HALT_FAILED;
        else if(status&1){
            channel_quiesce(&hc->command.channel);
            for(unsigned j=0;j<hc->used;j++)if(hc->slots_used[j])xslot_stop(hc->slots_used[j],1);
            hc->state=0;
        }
        else result=IO_PENDING;
    }
    return result;
}
static void usb_quiesce(void){
    usb_closing=1;
    usb_polling=usb_more=0;
    repeat_due=0;
    // Failed starts already requested a halt in xonline. Stop every live
    // host before parking, so even several hung controllers cost one timeout.
    unsigned started=0;
    for(unsigned i=0;i<xhost_count;i++){
        XHost *hc=xhosts+i;
        if(hc->state!=X_RUNNING)continue;
        hc->state=X_HALTING;
        xcancel(&hc->command);
        // The earlier usb_closing fence still permits flush and audio
        // teardown. Revoke device access only when RUN will be cleared.
        for(unsigned j=0;j<hc->used;j++){
            XSlot *s=hc->slots_used[j];
            if(!s)continue;
            if(!s->retiring)s->retiring=1;
            xslot_stop(s,0);
        }
        xwr(hc->op,0,0);
        started++;
    }
    if(!started||io_probe(usb_halt_probe,NULL,NULL,ticks()+hz,ticks_ms(1))==IO_DONE)return;
    // A timeout or missing MMIO never proves that DMA has stopped. Keep
    // all rings, slot contexts and transfer pages reserved through reset.
    for(unsigned i=0;i<xhost_count;i++)
        if(xhosts[i].state==X_HALTING)xhosts[i].state=X_HALT_FAILED;
}
