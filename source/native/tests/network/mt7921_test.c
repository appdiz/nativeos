#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "drivers/wifi/mt7921/mcu.h"
typedef uint8_t UINT8;
#define zero(p,n) memset(p,0,n)
static unsigned wlan;
static void wlan_beacon(const UINT8 *p,unsigned n,unsigned ch,unsigned stamp){
    assert(n==36&&p[0]==128&&ch==11&&!stamp);
    wlan++;
}
#include "drivers/wifi/mt7921/scan.h"
typedef struct {unsigned seq,status,bytes,releases,wrong,fail;} Mock;
static int send_packet(void *bus,int scatter,const UINT8 *p,unsigned n){
    Mock *b=bus;
    if(scatter){
        assert(n&&n<=2048);
        b->bytes+=n;
        return !b->fail;
    }
    assert(mt_word(p,0)==(0x41000000u|n)&&p[37]==160&&p[39]);
    b->seq=p[39];
    b->status=0;
    if(p[36]==16){
        b->status=p[64]?2:3;
        if(!p[64])b->releases++;
    }
    if(p[36]==3)assert(n==1250&&p[38]==1&&!p[66]&&p[64]==mt_scan_id&&p[1174]==255);
    return 1;
}
static int receive_packet(void *bus,UINT8 *p,unsigned n){
    Mock *b=bus;
    assert(n>=36);
    memset(p,0,36);p[0]=36;p[29]=b->wrong?0:b->seq;p[32]=b->status;
    return 36;
}
static void check_mcu(void){
    Mock b={0};
    MtMcu m={&b,send_packet,receive_packet,0};
    UINT8 data[2050]={0};
    MtBlob blob={.image={.count=1,.regions={{.size=sizeof data}}},.data=data};
    assert(!mt_boot_mcu(&m,&blob,&blob)&&b.bytes==4100&&b.releases==1);
    b.fail=1;
    assert(mt_boot_mcu(&m,&blob,&blob)&&b.releases==2);
    b.wrong=1;
    assert(mt_cmd(&m,16,1,0,0)==-1);
    assert(mt_begin_scan(&m));
    UINT8 rx[60]={0};
    mt_put(rx,2u<<27|60);rx[13]=11;rx[24]=128;
    for(unsigned i=0;i<60;i++)assert(!mt_scan_packet(rx,i));
    assert(!wlan&&!mt_scan_packet(rx,60)&&wlan==1);
    mt_put(rx,7u<<27|37);rx[28]=13;
    assert(!mt_scan_packet(rx,37));
    rx[36]=mt_scan_id;
    assert(mt_scan_packet(rx,37));
    puts("PASS MT7921 MCU scatter, patch release, stale ACK, passive scan and RX bounds");
}
static void check_image(const char *dir,int patch){
    char path[1024];
    unsigned n=patch?MT_PATCH_SIZE:MT_WM_SIZE;
    assert(snprintf(path,sizeof path,"%s/%s",dir,patch?"WIFI_MT7961_patch_mcu_1_2_hdr.bin":
        "WIFI_RAM_CODE_MT7961_1.bin")<(int)sizeof path);
    FILE *f=fopen(path,"rb");assert(f);
    uint8_t *p=malloc(n);assert(p&&fread(p,1,n,f)==n&&fgetc(f)==EOF);fclose(f);
    MtImage image;
    assert(mt_image(p,n,patch,&image));
    assert(image.count==(patch?1u:4u));
    if(!patch)assert(image.start==image.regions[0].address);
    assert(!mt_image(p,n-1,patch,&image));
    memset(p+(patch?112:n-236+20),255,4);
    assert(!mt_image(p,n,patch,&image));
    free(p);
}
int main(void){
    check_mcu();
    MtImage image;
    uint8_t p[160]={0};
    for(unsigned i=0;i<=sizeof p;i++){
        assert(!mt_image(p,i,0,&image));
        assert(!mt_image(p,i,1,&image));
    }
    const char *dir=getenv("MT7921_FW");
    if(dir){
        check_image(dir,1);check_image(dir,0);
        puts("PASS MT7961 patch, WM regions, start address and corrupted lengths");
    }
}
