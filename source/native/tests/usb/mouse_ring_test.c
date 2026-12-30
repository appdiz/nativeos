// Drive real completion handling with RAM-backed ring and doorbell registers.
#include <assert.h>
#include <stdio.h>
#include "native.c"
static UINT32 doorbell[4];
static XTrb rx[256],keys[256];
static UINT8 page[4096] __attribute__((aligned(4096)));

static void host_deadlines(void){
    static XHost hosts[MAX_DEVICES];
    xhosts=hosts;xhost_count=MAX_DEVICES;
    assert(usb_window(100,500,0)==500);
    // Unavailable and failed hosts must not hide a later host's wake.
    hosts[0].state=1;
    XHost *a=hosts+1,*b=hosts+MAX_DEVICES-1;
    a->state=b->state=10;a->mode=2;b->mode=1;
    a->due=500;b->due=120;
    assert(usb_window(100,500,0)==20);
    b->due=0;assert(usb_window(100,500,0)==400);
    b->seen=1;assert(!usb_window(100,500,0));
    assert(usb_window(100,500,1)==400&&b->seen==1);
    assert(usb_window(100,8,1)==8&&!usb_window(100,8,0));
    b->due=104;assert(usb_window(100,8,1)==4);
    usb_more=1;assert(!usb_window(100,8,1));
    usb_more=0;b->due=0;
    b->seen=0;b->mode=0;a->due=0;
    assert(usb_window(100,hz,0)==hz/1000);
    xhosts=NULL;xhost_count=0;
    puts("PASS xHCI deadlines across full PCI inventory, failed hosts, shared IRQ and polling");
}
int main(void){
    XHost xc={0};xhosts=&xc;xhost_count=1;
    xc.db=(UINT8 *)doorbell;xc.used=1;
    screen.width=desktop_view.w=1600;screen.height=desktop_view.h=900;
    hz=3000000000ULL;
    XSlot slot={.host=&xc},*s=&slot;xc.slots_used=&s;
    s->cls=3;s->protocol=3;s->slot=1;s->ready=1;
    s->data=page;s->mouse=(void *)(page+MOUSE_STATE);
    s->rx=(XRing){rx,0,1};s->tx=(XRing){keys,0,1};
    s->in=3;s->packet=8;
    MouseInput *m=s->mouse;
    mouse_start(s,(UsbInterface){.in=5,.bytes=64,.interval=0});
    assert(doorbell[1]==5&&m->depth==8&&m->interval_us==125);
    xinput_post(s);
    assert(doorbell[1]==3&&keys[0][0]==(UINT32)(UINTN)(page+KEY_DATA));
    UINT64 kb=s->pending;
    assert(channel_pending(&s->rx.channel)==8&&channel_pending(&s->tx.channel)==1);
    xinput_event(&xc,m->posted[0],1,s->in,13,61);
    xinput_event(&xc,kb,1,m->endpoint,1,0);
    assert(!m->reports&&s->pending==kb&&channel_pending(&s->rx.channel)==8);
    for(unsigned i=0;i<8000;i++){
        unsigned j=i%8;
        UINT64 p=m->posted[j];
        assert(p==(UINTN)rx[i%255]);
        assert(rx[i%255][0]==(UINT32)(UINTN)(page+64*j));
        assert(rx[i%255][2]==64);
        page[64*j+1]=(i&1)?255:1;
        xinput_event(&xc,p,1,m->endpoint,13,61);
        assert(m->posted[j]!=p&&s->pending==kb);
    }
    mouse_rates(m->sample+hz);
    assert(m->rate==8000&&m->reports==8000&&!m->rejected);
    assert(panel.mx==800&&panel.my==450&&!desk.drops);
    // Use real HID completions after placing a shorter screen to the right.
    outputs.count=2;outputs.primary=0;
    outputs.heads[0]=(GpuHead){.fb={.width=800,.height=900}};
    outputs.heads[1]=(GpuHead){.fb={.width=800,.height=600},.x=800,.y=150};
    panel.mx=796;panel.my=149;page[1]=100;
    xinput_event(&xc,m->posted[0],1,m->endpoint,13,61);
    assert(panel.mx==799&&panel.my==149);
    page[65]=0;page[66]=1;
    xinput_event(&xc,m->posted[1],1,m->endpoint,13,61);
    page[129]=100;
    xinput_event(&xc,m->posted[2],1,m->endpoint,13,61);
    assert(panel.mx==899&&panel.my==150);
    outputs.count=0;m->previous=m->reports;
    puts("PASS xHCI mouse reports respect the display seam and cross at the first shared row");
    mouse_rates(m->sample+hz);assert(!m->rate);
    xinput_event(&xc,m->posted[0],1,m->endpoint,13,62);assert(m->rejected==1);
    page[KEY_DATA+2]=HID_A;
    xinput_event(&xc,kb,1,s->in,1,0);assert(s->keys==1&&s->pending!=kb);
    assert(repeat_due&&repeat_due==s->keyboard.due);
    xc.state=X_RUNNING;xc.mode=1;
    UINT64 first=repeat_due;
    unsigned tail=desk.tail;
    assert(usb_window(first-5,100,0)==5);
    usb_repeats(first-1);
    assert(desk.tail==tail);
    usb_repeats(first);
    assert(desk.tail==(tail+1)%INPUT_QUEUE&&desk.queue[tail].key==HID_A);
    assert((desk.queue[tail].mods&KEY_REPEAT)&&repeat_due>first);
    s->retiring=1;
    tail=desk.tail;usb_repeats(repeat_due);
    assert(!repeat_due&&desk.tail==tail);
    puts("PASS one-shot key repeat while parked and cancellation on retirement");
    UINT64 last=m->posted[1];xinput_event(&xc,last,1,m->endpoint,1,0);
    assert(m->posted[1]==last&&m->reports==8003);
    s->retiring=0;s->keyboard=(BootKeyboard){0};
    desk.head=desk.tail;desk.dirty=0;panel.buttons=0;
    desk.blank_minutes=1;
    saver_sample(UINT64_MAX-10);
    saver_sample(saver.deadline-1);assert(!saver.blank);
    saver_sample(saver.deadline);assert(saver.blank);
    page[0]=page[1]=page[2]=0;
    xinput_event(&xc,m->posted[0],1,m->endpoint,13,61);
    assert(saver.blank&&!saver.activity);
    page[0]=1;
    xinput_event(&xc,m->posted[0],1,m->endpoint,13,61);
    assert(!saver.blank&&m->wake_held&&desk.dirty&&desk.tail==tail);
    page[1]=20;xinput_event(&xc,m->posted[0],1,m->endpoint,13,61);
    page[0]=page[1]=0;xinput_event(&xc,m->posted[0],1,m->endpoint,13,61);
    assert(!m->wake_held&&!panel.buttons&&desk.tail==tail);
    saver_sample(100);assert(!saver.blank);
    saver_sample(saver.deadline);assert(saver.blank);
    page[KEY_DATA]=8;page[KEY_DATA+2]=0;
    xinput_event(&xc,s->pending,1,s->in,1,0);
    assert(!saver.blank&&s->keyboard.wake_held);
    page[KEY_DATA+2]=HID_D;xinput_event(&xc,s->pending,1,s->in,1,0);
    page[KEY_DATA]=page[KEY_DATA+2]=0;xinput_event(&xc,s->pending,1,s->in,1,0);
    assert(!s->keyboard.wake_held&&!s->keyboard.due&&desk.tail==tail);
    page[KEY_DATA+2]=HID_A;xinput_event(&xc,s->pending,1,s->in,1,0);
    assert(desk.tail==(tail+1)%INPUT_QUEUE&&desk.queue[tail].key==HID_A);
    puts("PASS idle timeout wrap, stationary reports, wake-only click and GUI chord, normal typing resumes");
    retire_branch(&xc,s->port,s->route);
    assert(channel_draining(&s->rx.channel)&&channel_draining(&s->tx.channel));
    assert(!xring(&s->rx));
    host_deadlines();
    puts("PASS 8000 simulated mouse completions, ring wrap, separate keyboard DMA, rate and disconnect");
}
