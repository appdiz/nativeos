static int control_row,control_key;
static int input_page(void){return desk.section==SEC_MOUSE||desk.section==SEC_KEYBOARD;}
static int input_rows(void){return desk.section==SEC_MOUSE?5:4;}
static void change_control(int row,int delta){
    int base=desk.section==SEC_MOUSE?0:5;
    if(row<0||row>input_rows())return;
    control_row=row;
    if(row==input_rows()){
        static const unsigned char defaults[]={1,0,0,0,1,0,1,1,1};
        for(int i=base;i<base+row;i++)controls[i]=defaults[i];
    }else{
        int i=base+row,n=control_max[i]+1;
        controls[i]=(controls[i]+delta+n)%n;
    }
    control_note="Session only";
#ifdef LAB_INPUT_STORAGE
    if(paired_usb)control_note=queue_controls()?"Save pending / next boot":"Could not queue save";
#endif
    desk.dirty=1;
}
enum { OPEN_MONITOR, WALL_ALPINE, WALL_SOLID, TOGGLE_CLOCK, SCREEN_SAVER, OPEN_FILES,
       OPEN_DEVICES, CPU_MONITOR, CPU_DOWN, CPU_UP, CPU_MAX };
// Keyboard shortcuts, pointer targets and labels share a single action list.
typedef struct {uint8_t section,key;Button bounds;char label[20];} SettingAction;
static const SettingAction settings_actions[]={
    [OPEN_MONITOR]={SEC_SYSTEM,HID_ENTER,{0,230,146},"Open Monitor"},
    [OPEN_DEVICES]={SEC_SYSTEM,0,{156,230,175},"Device Manager"},
    [WALL_ALPINE] ={SEC_DISPLAY,HID_A,{0,0,80},"Alpine"},
    [WALL_SOLID]  ={SEC_DISPLAY,HID_S,{89,0,73},"Solid"},
    [TOGGLE_CLOCK]={SEC_DISPLAY,HID_C,{171,0,114},"Hide clock"},
    [SCREEN_SAVER]={SEC_DISPLAY,HID_B,{294,0,218},"Screen saver (B)   "},
    [OPEN_FILES]  ={SEC_STORAGE,HID_ENTER,{0,180,128},"Computer"},
    [CPU_MONITOR] ={SEC_CPU,HID_ENTER,{UI_FREQ_CONTROL?355:0,UI_FREQ_CONTROL?150:110,120},"Monitor"},
#ifndef NATIVE_PORTABLE
    [CPU_DOWN]    ={SEC_CPU,HID_LEFT,{0,150,116},"-" PROFILE_TEXT(PLATFORM_FREQ_STEP) " MHz"},
    [CPU_UP]      ={SEC_CPU,HID_RIGHT,{125,150,116},"+" PROFILE_TEXT(PLATFORM_FREQ_STEP) " MHz"},
    [CPU_MAX]     ={SEC_CPU,HID_M,{250,150,96},"Max"},
#endif
};
enum { SETTING_ACTIONS=sizeof settings_actions/sizeof settings_actions[0] };
static Bounds settings_body(Bounds b){
    return (Bounds){b.x+SIDE+26,b.y+CONTENT_Y+88,b.w-SIDE-44,b.h-CONTENT_Y-118};
}
#include "sound.h"
#include "wireless.h"
static void settings_visit(int n,int history){
    if(desk.section==SEC_DISPLAY&&timing.remaining)return;
    if(!history&&(n<0||n>=SECTIONS||n==desk.section))return;
    wireless_cancel();
    about.next=0;
    if(n>=0){
        if(n==SEC_ABOUT&&!history)about.offset=0;
        desk.last_section=history<0?-1:desk.section;
        desk.next_section=history<0?desk.section:-1;
        desk.section=n;control_row=control_key=0;
    }
    sound_action(desk.section==SEC_SOUND?SOUND_OPEN:SOUND_CLOSE,0,0);
    device_sync();
}
static void select_section(int n){settings_visit(n,0);}
static void settings_history(int forward){
    settings_visit(forward?desk.next_section:desk.last_section,forward?1:-1);
}
static void change_wall(int solid){
    desk.solid=solid||!desk.wall;
    canvas_background(desk.solid?NULL:desk.wall);
}
static void settings_action(int action){
    switch(action){
    case OPEN_DEVICES:nav_open(GO_SETTINGS+SEC_DEVICES);break;
    case OPEN_MONITOR:case CPU_MONITOR:nav_open(APP_MONITOR);break;
    case WALL_ALPINE:if(desk.wall)change_wall(0);break;
    case WALL_SOLID:change_wall(1);break;
    case TOGGLE_CLOCK:desk.clock_off=!desk.clock_off;break;
    case SCREEN_SAVER:{
        unsigned next=blank_index(desk.blank_minutes)+1;
        desk.blank_minutes=next<sizeof blank_options?blank_options[next]:0;
        break;
    }
    case OPEN_FILES:nav_open(GO_COMPUTER);break;
    case CPU_DOWN:case CPU_UP:case CPU_MAX:
        if(UI_FREQ_CONTROL&&desk.last_target){
            int step=action==CPU_UP?PLATFORM_FREQ_STEP:-PLATFORM_FREQ_STEP;
            int target=clamp_value(desk.last_target+step,PLATFORM_FREQ_MIN,PLATFORM_FREQ_MAX);
            ui_frequency(action==CPU_MAX?PLATFORM_FREQ_MAX:target);
        }
        break;
    }
#ifdef NATIVE_OUTPUT
    if(action==WALL_SOLID||action==TOGGLE_CLOCK||action==SCREEN_SAVER||
       (action==WALL_ALPINE&&desk.wall))save_desktop();
#endif
}
static Scroll settings_scroll(Bounds b){
    if(desk.section==SEC_WIFI)return wireless_scroll(settings_body(b));
    if(desk.section==SEC_ABOUT)return about_scroll(b);
    if(desk.section==SEC_DEVICES)return device_scroll(b);
    return (Scroll){0};
}
static int settings_wheel(Bounds b,int wheel,int x){
    if(x>=b.x+SIDE&&(desk.section==SEC_ABOUT||desk.section==SEC_DEVICES||desk.section==SEC_WIFI))return 0;
    select_section(clamp_value(desk.section-wheel,0,SECTIONS-1));
    return 1;
}
static int settings_close(void){
    wireless_cancel();
    if(desk.section==SEC_DISPLAY&&timing.remaining){
        mode_confirm(0);
        if(timing.remaining)return 0;
    }
    sound_action(SOUND_CLOSE,0,0);about.next=0;about.offset=0;return 1;
}
static void settings_key(int key,int mods){
    if(desk.section==SEC_DISPLAY&&timing.remaining){
        if(!(mods&KEY_REPEAT)&&(key==HID_ESC||key==HID_K))mode_confirm(key==HID_K);
        return;
    }
    if(desk.drag==DRAG_MONITOR){
        if(key==HID_ESC)desk.drag=DRAG_NONE;
        return;
    }
    if(desk.section==SEC_DISPLAY&&(mods&MOD_SHIFT)&&(key==HID_UP||key==HID_DOWN)){
        display_key(key,mods);return;
    }
    if((mods&KEY_REPEAT)&&desk.section==SEC_CPU&&(key==HID_RIGHT||key==HID_LEFT||key==HID_M))return;
    if(desk.section==SEC_WIFI&&prompt_wifi.name[0]&&wireless_key(key,mods))return;
    if(input_page()&&!(mods&MOD_SHORTCUT)){
        control_key=key;desk.dirty=1;
        int n=input_rows()+1;
        if(key==HID_UP||key==HID_DOWN){control_row=(control_row+(key==HID_UP?n-1:1))%n;return;}
        if(key==HID_LEFT||key==HID_RIGHT||key==HID_ENTER){
            if(!(mods&KEY_REPEAT))change_control(control_row%n,key==HID_LEFT?-1:1);
            return;
        }
    }
    if(key==HID_ESC){win_action(APP_SETTINGS,WIN_CLOSE);return;}
    if(desk.section==SEC_DEVICES&&!(mods&(MOD_ALT|MOD_CTRL))){
        if(key==HID_S&&!(mods&(KEY_REPEAT|MOD_SHORTCUT))){store_focus(device_package());return;}
        if((mods&KEY_REPEAT)&&(key==HID_SPACE||key==HID_ENTER))return;
        if(tree_key(&manager.tree,device_area(desk.windows[APP_SETTINGS].b),key))return;
    }
    if(desk.section==SEC_ABOUT&&!(mods&(MOD_ALT|MOD_CTRL))){
        Bounds b=desk.windows[APP_SETTINGS].b;
        if(key==HID_SPACE){if(!(mods&KEY_REPEAT))about_toggle(b);return;}
        if(scroll_key(about_scroll(b),key))return;
    }
    if(desk.section==SEC_WIFI&&!(mods&(MOD_ALT|MOD_CTRL))&&wireless_key(key,mods))return;
    int section=desk.section;
    int row_keycode=key==HID_PAGE_UP?HID_UP:key==HID_PAGE_DOWN?HID_DOWN:key;
    if(cycle_row(&section,SECTIONS,row_keycode,mods))select_section(section);
    else if((mods&MOD_ALT)&&(key==HID_LEFT||key==HID_RIGHT))settings_history(key==HID_RIGHT);
    else if(desk.section==SEC_SOUND)sound_key(key,mods);
    else{
        if(desk.section==SEC_DISPLAY)display_key(key,mods);
        for(int i=0;key&&i<SETTING_ACTIONS;i++){
            const SettingAction *a=settings_actions+i;
            if(a->section!=desk.section||a->key!=key)continue;
            if(i==SCREEN_SAVER&&(mods&(KEY_REPEAT|MOD_SHORTCUT)))return;
            settings_action(i);return;
        }
    }
}
static void settings_location(char *s){
    append_text(append_text(s,"Settings  /  "),sections[desk.section]);
}
static int settings_row(int i,char *title,int *selected){
    if(i>=SECTIONS)return 0;
    append_text(title,sections[i]);*selected=desk.section==i;return 1;
}
static void settings_button(int action){
    if(action==NAV_BACK||action==NAV_NEXT)settings_history(action==NAV_NEXT);
    else if(action==NAV_UP)select_section(SEC_SYSTEM);
    else if(action==NAV_ACTION)nav_open(GO_DESKTOP);
}
static int settings_enabled(int action){
    if(desk.section==SEC_DISPLAY&&timing.remaining)return 0;
    if(action==NAV_BACK)return desk.last_section>=0;
    if(action==NAV_NEXT)return desk.next_section>=0;
    if(action==NAV_UP)return desk.section!=SEC_SYSTEM;
    return action==NAV_ACTION;
}
static const NavPane settings_nav={"Desktop",NAV_DESKTOP,SECTIONS,settings_location,settings_row,select_section,settings_button,settings_enabled};
static void settings_click(Bounds b,int x,int y){
    if(desk.section==SEC_DEVICES){
        if(contains(device_package_button(b),x,y))store_focus(device_package());
        else tree_click(&manager.tree,device_area(b),x,y);
        return;
    }
    if(desk.section==SEC_ABOUT){
        if(contains(button_rect(b,about_play),x,y))about_toggle(b);
        else about.next=0;
        return;
    }
    Bounds body=settings_body(b);
    if(desk.section==SEC_DISPLAY){
        if(display_click(body,x,y))return;
        body=display_controls(body,1);
    }
    if(input_page()){
        if(y>=body.y&&x>=body.x&&x<body.x+body.w)
            change_control((y-body.y)/33,x<body.x+body.w/2?-1:1);
        return;
    }
    if(desk.section==SEC_WIFI){wireless_click(body,x,y);return;}
    if(desk.section==SEC_SOUND){sound_click(body,x,y);return;}
    for(int i=0;i<SETTING_ACTIONS;i++){
        const SettingAction *a=settings_actions+i;
        if(a->section==desk.section&&contains(button_rect(body,a->bounds),x,y)){
            settings_action(i);return;
        }
    }
}
