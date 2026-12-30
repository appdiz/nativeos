#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t UINT8;
typedef uint64_t UINT64;
static UINT64 hz=1000,now;
static UINT64 ticks(void){return now;}
static UINT64 ticks_ms(UINT64 n){return n;}
static unsigned count,key,mods;
static void desktop_key(unsigned k,unsigned m){count++;key=k;mods=m;}
#include "drivers/usb/keyboard.h"

static const UINT8 *boot_fadt;
static char manufacturer[48],model_name[64];
static struct {int mx,my,pointer,buttons;} panel;
static int saver_input(void){return 0;}
static void output_center(int *x,int *y){*x=*y=50;}
static void output_move(int *x,int *y,int dx,int dy){*x+=dx;*y+=dy;}
static void desktop_mouse(int x,int y,int b,int w){assert(x==panel.mx&&y==panel.my&&b==panel.buttons&&!w);}
#define zero(p,n) memset(p,0,n)
#include "drivers/i8042.h"

int main(void){
    // Never access the host's actual I/O ports.
    ps2_start();ps2_poll();assert(!ps2.active);
    ps2_key(0x40,0);assert(key==HID_F6&&count==1);
    ps2_key(0xc0,1);ps2_key(15,2);assert(key==HID_TAB);
    ps2_key(143,3);ps2_key(0x2a,4);ps2_key(0x13,5);
    assert(key==HID_R&&mods==2&&count==3);
    ps2_key(0x13,6);assert(count==3);
    keyboard_tick(&ps2.keys,405,hz);assert(count==4&&(mods&KEY_REPEAT));
    ps2_key(0x93,406);ps2_key(0xaa,407);
    ps2_key(0xe0,408);ps2_key(0x50,409);
    assert(key==HID_DOWN&&!mods);
    ps2_key(0xe0,410);ps2_key(0xd0,411);assert(!ps2.keys.due);
    ps2_key(0x1c,412);assert(key==HID_ENTER);
    ps2_pointer(0);ps2_pointer(0x19);ps2_pointer(254);ps2_pointer(4);
    assert(panel.mx==48&&panel.my==46&&panel.buttons==1);
    ps2_pointer(0x28);ps2_pointer(3);ps2_pointer(255);
    assert(panel.mx==51&&panel.my==47&&!panel.buttons);
    assert(ps2.presses&&ps2.motions);
    puts("PASS PS/2 F6, Tab, Shift, repeats, arrows, Enter, pointer sign and release");
}
