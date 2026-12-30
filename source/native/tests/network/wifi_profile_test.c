// Host fixture: use the same create-new, write, close and rename sequence as Native.
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t UINT8;
typedef uint64_t UINT64;
typedef uintptr_t UINTN;
enum {STA_IDLE,STA_FIND,STA_UP};
static struct {int phase;} sta;
static struct {int dirty;} desk;
static struct {unsigned ip;} quz;
static struct {int (*join)(const UINT8 *,UINTN,const UINT8 *);int (*busy)(void);void (*stop)(const char *);} *radio;
static const char *wireless_error;
static int saved,temp,short_write,fail_rename;
static UINT8 staged[153],file[153];
static int ws_idle(void){return 1;}
static int ws_stat(const char *p,unsigned h,unsigned a[3]){
    (void)p;(void)h;a[0]=sizeof file;a[2]=0;return saved?0:2;
}
static int ws_open(const char *p,unsigned flags,unsigned *h){
    (void)p;*h=1;
    if(flags==1)return !saved;
    assert(flags==(2|8|32));
    if(temp)return 1;
    temp=1;return 0;
}
static int ws_io(unsigned h,int write,unsigned off,UINT8 *p,unsigned n,unsigned *done){
    assert(h==1&&!off&&n==sizeof file);
    if(write)memcpy(staged,p,n);else memcpy(p,file,n);
    *done=n-short_write;return 0;
}
static int ws_close(unsigned h){return h!=1;}
static int ws_change(unsigned op,const char *p,const char *to){
    (void)p;
    if(op==13){assert(!to);temp=0;return 0;}
    assert(op==18&&to&&temp&&!saved);
    if(fail_rename)return 1;
    saved=1;temp=0;memcpy(file,staged,sizeof file);return 0;
}
static void sta_clear(void *p,unsigned n){memset(p,0,n);}
#define cp memcpy
#define str_count strlen
#define new_seed(p) 0
#define pages_get(n,d) 0
#define pages_put(p) ((void)0)
#define lab_wifi_join(a,b,c) 0
#include "ui/adapters/wifi_profile.h"
int main(void){
    assert(!ui_wifi_can_join());
    UINT8 buf[153]={1};
    assert(!profile_exists()&&!profile_io(0,buf));
    short_write=1;assert(!profile_io(1,buf)&&!saved&&!temp);
    short_write=0;fail_rename=1;assert(!profile_io(1,buf)&&!saved&&!temp);
    fail_rename=0;pending_profile[0]=5;sta.phase=STA_FIND;
    profile_commit();assert(!saved&&pending_profile[0]);
    sta.phase=STA_IDLE;profile_commit();assert(!saved&&!pending_profile[0]);
    machine_ready=1;pending_profile[0]=7;sta.phase=STA_UP;profile_commit();
    assert(profile_auto&&profile_checked);
    ui_wifi_stop();assert(!profile_auto&&profile_checked);
    assert(profile_exists()&&!temp&&!pending_profile[0]&&!wireless_error);
    assert(!profile_io(1,buf)&&profile_io(0,buf)&&buf[0]==7);
    puts("PASS Wi-Fi profile commit after DHCP, short write, failed rename, no overwrite");
}
