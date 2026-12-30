extern int wifi_pmk(const char *,const char *,UINT8 *);
extern int wifi_profile(int,const char *,UINT8 *,UINT8 *,void *,const UINT8 *);
static UINT8 machine_key[32];
static int machine_ready;
static int ui_wifi_can_join(void){return radio&&radio->join;}
static int ui_wifi_busy(void){return radio&&radio->busy();}
static UINT8 pending_profile[153];
static int profile_auto,profile_checked;
static void ui_wifi_stop(void){
    profile_checked=1;profile_auto=0;
    sta_clear(pending_profile,sizeof pending_profile);
    if(radio)radio->stop("Wi-Fi disconnected");
}

// shortcut: one profile per workspace, use a versioned index for multiple networks.
static const char profile_path[]="/workspace/wifi.wpf";
static const char profile_temp[]="/workspace/wifi.wpf.new";
static int profile_exists(void){
    unsigned a[3];
    return ws_idle()&&!ws_stat(profile_path,0,a)&&a[0]==153&&!a[2];
}
static int profile_crypt(int seal,const char *master,UINT8 record[153],UINT8 payload[65]){
    UINT64 seed[4];
    const UINT8 *kek=machine_ready?machine_key:NULL;
    if(seal==2)return kek&&wifi_profile(2,master,record,payload,NULL,kek);
    if(seal==1){
        if(!new_seed(seed))return 0;
        cp(record+4,(UINT8 *)seed,28);
        sta_clear(seed,sizeof seed);
    }
    UINTN base=pages_get(19*256,0);
    if(!base)return 0;
    int ok=wifi_profile(seal,master,record,payload,(void *)base,kek);
    pages_put(base);
    return ok;
}
static int profile_io(int write,UINT8 record[153]){
    unsigned h,n=0,a[3];
    if(!ws_idle())return 0;
    if(write&&ws_stat(profile_path,0,a)!=2)return 0;
    if(ws_open(write?profile_temp:profile_path,write?2|8|32:1,&h))return 0;
    int ok=write||(!ws_stat(NULL,h,a)&&a[0]==153&&!a[2]);
    ok=ok&&!ws_io(h,write,0,record,153,&n)&&n==153;
    if(ws_close(h))ok=0;
    if(!write)return ok;
    if(ok&&!ws_change(18,profile_temp,profile_path))return 1;
    ws_change(13,profile_temp,NULL);
    return 0;
}
static int ui_wifi_profile(const char *master,int forget){
    UINT8 record[153],payload[65]={0};
    static const char empty[64]={0};
    if(!profile_io(0,record)||!profile_crypt(master?0:2,master?master:empty,record,payload))return 0;
    payload[32]=0;
    int ok;
    if(forget)ok=!ws_change(13,profile_path,NULL);
    else ok=lab_wifi_join(payload,str_count((char *)payload),payload+33)?1:-1;
    sta_clear(payload,sizeof payload);
    if(ok){profile_checked=1;profile_auto=!forget&&machine_ready;}
    return ok;
}
static void profile_commit(void){
    if(!pending_profile[0])return;
    if(sta.phase!=STA_UP&&sta.phase!=STA_IDLE)return;
    if(sta.phase==STA_UP||quz.ip){
        if(!profile_io(1,pending_profile)){
            wireless_error="Connected. Profile not saved";
#ifdef LAB_INPUT_STORAGE
            if(profile_state=='N'&&defer_file(L"LabWifi",pending_profile,153))
                wireless_error="Connected. Save pending until next boot";
#endif
        }
        else{
            profile_checked=1;profile_auto=machine_ready;
            if(!machine_ready)wireless_error="Saved. Master password required at boot";
        }
    }
    sta_clear(pending_profile,sizeof pending_profile);
    desk.dirty=1;
}
static int ui_wifi_join(const char name[33],const char password[64],const char *master){
    UINT8 payload[65]={0},record[153]={0};
    cp(payload,(const UINT8 *)name,33);
    if(!wifi_pmk(name,password,payload+33))return 0;
    int ok=!master||profile_crypt(1,master,record,payload);
    if(ok)ok=lab_wifi_join(payload,str_count(name),payload+33);
    sta_clear(payload,sizeof payload);
    if(ok&&master)cp(pending_profile,record,sizeof record);
    return ok;
}
