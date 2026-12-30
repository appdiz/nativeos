#include "drivers/wifi/networks.h"
static const Button scan_button={-112,0,112};
static unsigned wireless_rows(Bounds b){return clamp_value((b.h-44)/32,1,WLAN_LIMIT);}
static Scroll wireless_scroll(Bounds b){
    return scroll_rows(b,b.y+44,32,wireless_rows(b),wlan.count,&wlan.top,0);
}
static const Button cancel_wifi={0,146,112},connect_wifi={124,146,112};
enum { WIFI_ONCE, WIFI_SAVE, WIFI_UNLOCK, WIFI_FORGET };
static struct {char name[33],password[64],network_key[64];unsigned len,mode;} prompt_wifi;
static const char *wireless_error;
static void wireless_cancel(void){
    volatile unsigned char *p=(volatile unsigned char *)&prompt_wifi;
    for(unsigned i=0;i<sizeof prompt_wifi;i++)p[i]=0;
    wireless_error=NULL;
}
static void wireless_connect(void){
    unsigned mode=prompt_wifi.mode;
    if(prompt_wifi.len<(mode?12u:8u)){wireless_error="Password too short";return;}
    int ok=0;
    if(mode>=WIFI_UNLOCK)ok=ui_wifi_profile(prompt_wifi.password,mode==WIFI_FORGET);
    else if(!ui_wifi_busy())ok=ui_wifi_join(prompt_wifi.name,
        mode?prompt_wifi.network_key:prompt_wifi.password,mode?prompt_wifi.password:NULL);
    wireless_cancel();
    if(!ok)wireless_error=mode>=WIFI_UNLOCK?"Cannot unlock saved profile":"Could not start connection";
    else if(ok<0)wireless_error="Saved network unavailable";
    else if(mode==WIFI_FORGET)wireless_error="Saved profile removed";
}
static void wireless_choose(void){
    if(ui_wifi_busy()||wlan.selected>=wlan.count)return;
    WlanEntry *a=wlan.list+wlan.selected;
    wireless_cancel();
    if(!ui_wifi_can_join()){wireless_error="MT7921 scan only";return;}
    if(!a->privacy||!a->rsn_len){wireless_error="WPA2 Personal required";return;}
    copy_text(prompt_wifi.name,sizeof prompt_wifi.name,a->name);
}
static void wireless_profile(unsigned mode){
    wireless_cancel();
    prompt_wifi.mode=mode;
    copy_text(prompt_wifi.name,sizeof prompt_wifi.name,mode==WIFI_FORGET?"Forget saved network":"Unlock saved network");
}
static int wireless_key(int key,int mods){
    int enter=key==HID_ENTER||key==HID_KP_ENTER;
    if(prompt_wifi.name[0]){
        if(key==HID_ESC){wireless_cancel();return 1;}
        if(mods&(MOD_ALT|MOD_GUI|MOD_CTRL))return 1;
        if(key==HID_TAB&&!prompt_wifi.mode&&prompt_wifi.len>=8){
            copy_text(prompt_wifi.network_key,64,prompt_wifi.password);
            for(unsigned i=0;i<64;i++)prompt_wifi.password[i]=0;
            prompt_wifi.len=0;prompt_wifi.mode=WIFI_SAVE;wireless_error=NULL;
            return 1;
        }
        if(enter){if(!(mods&KEY_REPEAT))wireless_connect();return 1;}
        wireless_error=NULL;
        if(key==HID_BACKSPACE){
            if(prompt_wifi.len)prompt_wifi.password[--prompt_wifi.len]=0;
        }else{
            char c=hid_char(key,mods);
            if(c>=32&&c<=126&&prompt_wifi.len<63)prompt_wifi.password[prompt_wifi.len++]=c;
        }
        return 1;
    }
    if(key==HID_U||key==HID_F){
        if(!(mods&KEY_REPEAT)&&!ui_wifi_busy())wireless_profile(key==HID_U?WIFI_UNLOCK:WIFI_FORGET);
        return 1;
    }
    if(enter||key==HID_R){
        if((mods&KEY_REPEAT)||ui_wifi_busy())return 1;
        wireless_error=NULL;
        if(enter&&wlan.count)wireless_choose();
        else wifi_load(WIFI_UI_SCAN);
        return 1;
    }
    if(!wlan.count)return 0;
    Scroll s=wireless_scroll(settings_body(desk.windows[APP_SETTINGS].b));
    if(key==HID_HOME||key==HID_END)return 0; // Navigate Settings sections.
    int i=row_key(key,wlan.selected,s.rows,wlan.count-1);
    if(i<0)return 0;
    wlan.selected=i;
    wlan.top=reveal_row(s.top,i,s.rows);
    return 1;
}
static void wireless_click(Bounds b,int x,int y){
    if(prompt_wifi.name[0]){
        if(contains(button_rect(b,cancel_wifi),x,y))wireless_cancel();
        else if(contains(button_rect(b,connect_wifi),x,y))wireless_connect();
        return;
    }
    wireless_error=NULL;
    if(contains(button_rect(b,scan_button),x,y)){
        if(ui_wifi_busy())ui_wifi_stop();else wifi_load(WIFI_UI_SCAN);
        return;
    }
    if(!hit(x,y,b.x,b.y+44,b.w,wireless_rows(b)*32))return;
    unsigned row=wireless_scroll(b).top+(y-b.y-44)/32;
    if(row<wlan.count){wlan.selected=row;wireless_choose();}
}
static int draw_wireless(Bounds b){
    int end=b.x+b.w;
    if(prompt_wifi.name[0]){
        char mask[64]={0};
        for(unsigned i=0;i<prompt_wifi.len;i++)mask[i]='*';
        label(b.x,b.y+20,end,18,FG,prompt_wifi.name);
        label(b.x,b.y+52,end,16,DESK_DIM,prompt_wifi.mode?"Master password (12-63 characters)":"WPA2 password (8-63 characters)");
        draw_edit((Editor){.pos=prompt_wifi.len,.anchor=prompt_wifi.len},mask,b.x,b.y+84,end,18,1);
        label(b.x,b.y+118,end,16,DESK_DIM,wireless_error?wireless_error:
            !prompt_wifi.mode?"Tab to save with a master password":
            prompt_wifi.mode==WIFI_SAVE?"Creates one encrypted profile":"Esc to cancel");
        paint_button(b,cancel_wifi,"Cancel",0);
        paint_button(b,connect_wifi,prompt_wifi.mode==WIFI_FORGET?"Forget":"Connect",0);
        return 1;
    }
    if(!body_row){
        label(b.x,b.y+20,end-120,17,FG,wireless_error?wireless_error:ui_wifi_status());
        paint_button(b,scan_button,ui_wifi_busy()?"Stop":"Scan",0);
    }
    if(!wlan.count){
        label(b.x,b.y+76,end,17,DESK_DIM,"No networks listed");return 1;
    }
    Scroll scroll=wireless_scroll(b);
    unsigned first=scroll.top;
    if(scroll.limit)end-=26;
    for(unsigned r=body_row;r<wireless_rows(b)&&first+r<wlan.count;r++){
        unsigned i=first+r;
        WlanEntry *a=wlan.list+i;
        int y=b.y+44+32*r;
        if(i==wlan.selected)box(b.x,y,end-b.x,30,DESK_SEL);
        label(b.x+8,y+21,end-188,17,FG,a->name);
        char channel[24];
        number(append_text(channel,"Ch "),a->channel);
        label(end-176,y+21,end-98,16,DESK_DIM,channel);
        label(end-92,y+21,end,16,DESK_DIM,a->rsn_len?"WPA2":a->privacy?"Protected":"Open");
        if(body_pause(r+1))return 0;
    }
    scroll_draw(scroll);
    return 1;
}
