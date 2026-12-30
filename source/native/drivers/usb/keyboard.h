// USB HID boot reports carry the GUI keys only in the modifier byte.
// Keep tap tracking local to each keyboard. A shortcut cancels the tap
// even when its regular key is released before the modifier.
typedef struct {
    unsigned char held[6],mods,gui_tap,repeat,wake_held;
    uint64_t due;
} BootKeyboard;

#include "keys.h"
#include "../../input_prefs.h"
#include "core/timers/units.h"
static int repeatable(unsigned k){
    return (k>=HID_A&&k<=HID_0)||k==HID_BACKSPACE||(k>=HID_SPACE&&k<=HID_SLASH)||(k>=HID_HOME&&k<=HID_KP_PLUS)||
           (k>=HID_KP_1&&k<=HID_ISO)||k==HID_KP_EQUAL;
}
static void keyboard_tick(BootKeyboard *kb,uint64_t now,uint64_t rate){
    if(!kb->due||tick_before(now,kb->due))return;
    desktop_key(kb->repeat,kb->mods|KEY_REPEAT);
    kb->due=now+ticks_for(rate,1,15+15*controls[7]);
}
static unsigned keyboard_report(BootKeyboard *kb,const unsigned char data[8],uint64_t now,uint64_t rate){
    unsigned mods=data[0],gui=mods&MOD_GUI,actions=0;
    int busy=0,previous=0,held=0;
    // A rollover report has no reliable key array. Preserve held keys
    // until a valid report so recovery cannot synthesize a second press.
    for(unsigned j=2;j<8;j++)if(data[j]&&data[j]<4){
        kb->due=kb->gui_tap=0;kb->mods=mods;return 0;
    }
    for(unsigned j=0;j<6;j++){
        busy|=data[j+2];
        previous|=kb->held[j];
        if(data[j+2]==kb->repeat)held=1;
    }
#ifdef NATIVE_SAVER_H
    // Consume the entire waking chord, including modifiers and GUI release.
    // The next ordinary press starts with no tap or repeat in flight.
    if(kb->wake_held||((busy||mods||previous||kb->mods)&&saver_input())){
        *kb=(BootKeyboard){.wake_held=!!(busy||mods)};
        return 0;
    }
#endif
    if(!gui){
        if(kb->gui_tap&&!busy&&!mods){
            desktop_key(kb->gui_tap==8?HID_LEFT_GUI:HID_RIGHT_GUI,0);
            actions++;
        }
        kb->gui_tap=0;
    }else if(busy||previous||mods!=gui||gui==MOD_GUI){
        kb->gui_tap=0;
    }else if(!kb->mods){
        kb->gui_tap=gui;
    }else if(kb->mods!=mods){
        kb->gui_tap=0;
    }
    if(!held||(mods&MOD_SHORTCUT))kb->due=0;
    kb->mods=mods;
    for(unsigned j=2;j<8;j++){
        unsigned k=data[j],seen=0;
        for(unsigned t=0;t<6;t++)if(k==kb->held[t])seen=1;
        for(unsigned t=2;t<j;t++)if(k==data[t])seen=1;
        if(k>=HID_A&&k<0xe0&&!seen){
            kb->repeat=k;
            kb->due=repeatable(k)&&!(mods&MOD_SHORTCUT)?now+ticks_for(rate,200+200*controls[6],1000):0;
            desktop_key(k,mods);actions++;
        }
    }
    for(unsigned j=0;j<6;j++)kb->held[j]=data[j+2];
    return actions;
}
