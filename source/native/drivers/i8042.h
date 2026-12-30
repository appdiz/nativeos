// ACPI FADT IA-PC boot architecture bit 1. Poll only after ExitBootServices.
// The keyboard controller translates set 2 into set 1. Reuse the USB HID
// state machine for modifiers, repeat, GUI taps and screensaver wake.
static struct {
    BootKeyboard keys;
    UINT8 report[8],extended,pause,packet[3],count,buttons,waking;
    unsigned active,aux,presses,motions;
    UINT64 next;
} ps2;

static void ps2_key(UINT8 byte,UINT64 now){
    static const UINT8 normal[128]={
        [1]=HID_ESC,30,31,32,33,34,35,36,37,38,HID_0,HID_MINUS,HID_EQUAL,HID_BACKSPACE,HID_TAB,
        HID_Q,HID_W,HID_E,HID_R,HID_T,HID_Y,HID_U,HID_I,HID_O,HID_P,47,48,HID_ENTER,224,
        HID_A,HID_S,HID_D,HID_F,HID_G,HID_H,HID_J,HID_K,HID_L,51,52,53,225,49,
        HID_Z,HID_X,HID_C,HID_V,HID_B,HID_N,HID_M,54,55,HID_SLASH,229,85,226,HID_SPACE,HID_CAPS_LOCK,
        HID_F1,HID_F2,HID_F3,HID_F4,HID_F5,HID_F6,HID_F7,HID_F8,HID_F9,HID_F10,
        HID_NUM_LOCK,HID_SCROLL_LOCK,95,96,97,HID_KP_MINUS,92,93,94,HID_KP_PLUS,89,90,91,98,99,
        [86]=HID_ISO,HID_F11,HID_F12,[0x73]=135
    };
    static const UINT8 extended[128]={
        [0x1c]=HID_KP_ENTER,[0x1d]=228,[0x35]=HID_KP_DIV,[0x38]=230,
        [0x47]=HID_HOME,HID_UP,HID_PAGE_UP,[0x4b]=HID_LEFT,[0x4d]=HID_RIGHT,
        [0x4f]=HID_END,HID_DOWN,HID_PAGE_DOWN,HID_INSERT,HID_DELETE,
        [0x5b]=HID_LEFT_GUI,HID_RIGHT_GUI,HID_MENU
    };
    if(ps2.pause){ps2.pause--;return;}
    if(byte==0xe1){ps2.pause=5;ps2.extended=0;return;}
    if(byte==0xe0){ps2.extended=1;return;}
    unsigned k=(ps2.extended?extended:normal)[byte&127];
    ps2.extended=0;
    if(!k)return;
    UINT8 *r=ps2.report;
    if(k>=224){
        unsigned mask=1u<<(k-224);
        if(byte&128)r[0]&=~mask;else r[0]|=mask;
    }else{
        unsigned free_slot=0;
        for(unsigned i=2;i<8;i++){
            if(!r[i]&&!free_slot)free_slot=i;
            if(r[i]!=k)continue;
            if(!(byte&128))return; // Ignore controller typematic repeats.
            r[i]=0;
        }
        if(!(byte&128)&&free_slot)r[free_slot]=k;
    }
    if(!(byte&128)&&ps2.presses<65535)ps2.presses++;
    keyboard_report(&ps2.keys,r,now,hz);
}

static void ps2_pointer(UINT8 byte){
    if(!ps2.count&&!(byte&8))return;
    ps2.packet[ps2.count++]=byte;
    if(ps2.count<3)return;
    ps2.count=0;
    unsigned flags=ps2.packet[0],buttons=flags&7;
    int dx=(flags&64)?0:ps2.packet[1]-((flags&16)?256:0);
    int dy=(flags&128)?0:((flags&32)?256:0)-byte;
    if(!dx&&!dy&&buttons==ps2.buttons)return;
    if((dx||dy)&&ps2.motions<65535)ps2.motions++;
    ps2.buttons=buttons;
    if(ps2.waking||saver_input()){ps2.waking=!!buttons;return;}
    if(!panel.pointer)output_center(&panel.mx,&panel.my);
    panel.pointer=1;
    output_move(&panel.mx,&panel.my,dx,dy);
    panel.buttons=buttons;
    desktop_mouse(panel.mx,panel.my,buttons,0);
}

static UINT8 ps2_in(unsigned port){
    UINT8 value;
    __asm__ volatile("inb %w1,%0":"=a"(value):"d"(port));
    return value;
}
static int ps2_out(unsigned port,UINT8 value){
    UINT64 until=ticks()+ticks_ms(10);
    do{
        if(!(ps2_in(0x64)&2)){
            __asm__ volatile("outb %0,%w1"::"a"(value),"d"(port));
            return 1;
        }
        __asm__ volatile("pause");
    }while(tick_before(ticks(),until));
    return 0;
}
static int ps2_reply(unsigned aux){
    UINT64 until=ticks()+ticks_ms(40);
    do{
        unsigned s=ps2_in(0x64);
        if(s==255)return -1;
        if(s&1){
            unsigned data=ps2_in(0x60);
            if(!(s&0xc0)&&!!(s&32)==aux)return data;
        }
        __asm__ volatile("pause");
    }while(tick_before(ticks(),until));
    return -1;
}
static int ps2_aux_command(UINT8 cmd){
    return ps2_out(0x64,0xd4)&&ps2_out(0x60,cmd)&&ps2_reply(1)==0xfa;
}
static void ps2_start(void){
    if(!boot_fadt)return;
    // A Dell 3511 may omit the legacy controller flag. Require a live status port.
    if(!(boot_fadt[109]&2)&&(__builtin_memcmp(manufacturer,"Dell",4)||
       (__builtin_memcmp(model_name,"Inspiron 15 3511",17)&&__builtin_memcmp(model_name,"Inspiron 3511",14))))return;
    if(ps2_in(0x64)==255)return;
    if(!ps2_out(0x64,0xad)||!ps2_out(0x64,0xa7))return;
    for(unsigned i=0;i<32&&(ps2_in(0x64)&1);i++)ps2_in(0x60);
    if(!ps2_out(0x64,0x20))return;
    int config=ps2_reply(0);
    if(config<0||!ps2_out(0x64,0x60)||!ps2_out(0x60,(config|0x70)&~3))return;
    if(!ps2_out(0x64,0xae))return;
    ps2.active=1;
    if(ps2_out(0x60,0xf4))ps2_reply(0);
    // Only a basic relative PS/2 device. I2C HID requires its own driver.
    if(ps2_out(0x64,0xa8)&&ps2_aux_command(0xf6)&&ps2_aux_command(0xf4))ps2.aux=1;
    else ps2_out(0x64,0xa7);
}
static void ps2_poll(void){
    if(!ps2.active)return;
    UINT64 now=ticks();
    if(tick_before(now,ps2.next))return;
    ps2.next=now+ticks_ms(4);
    for(unsigned i=0;i<32;i++){
        unsigned s=ps2_in(0x64);
        if(s==255){ps2.active=0;break;}
        if(!(s&1))break;
        UINT8 b=ps2_in(0x60);
        if(s&0xc0){
            if(s&32)ps2.count=0;
            else {ps2.keys=(BootKeyboard){0};zero(ps2.report,8);ps2.extended=ps2.pause=0;}
        }else if(!(s&32))ps2_key(b,now);
        else if(ps2.aux)ps2_pointer(b);
    }
    keyboard_tick(&ps2.keys,now,hz);
}
