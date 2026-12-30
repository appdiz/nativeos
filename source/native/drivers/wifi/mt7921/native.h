#include "mcu.h"
// Linux mt7921 PCI BAR0 windows: 7c060000 -> e0000 and remapped 70010000 -> 40000.
// Probe only on an explicit request. The board may still be owned by firmware.
static Device *mt_pci;
#include "scan.h"
#include "pci.h"
static unsigned mt_rev,mt_probed;
static const char *mt_status;
static int mt_own(volatile UINT32 *lp,int host){
    for(unsigned i=0;i<10;i++){
        *lp=host?2:1;
        for(unsigned j=0;j<50;j++){
            io_delay(ticks_ms(1));
            UINT32 value=*lp;
            if(value==~0u)return 0;
            if((value&4)==(host?0u:4u))return 1;
        }
    }
    return 0;
}
static const char *mt_pci_boot(const MtBlob *patch,const MtBlob *wm,int scan){
    const char *error="MT7921 PCI probe failed";
    if(mt_quarantined)return "MT7921 DMA quarantined";
    Device *d=mt_pci;
    if(!d||!policy.root||!clock_ready||pci_read(d->key,0)!=d->id)return error;
    UINT16 cmd=pci_read(d->key,4);
    if((cmd&4)||(d->bar[0]&8))return "MT7921 PCI busy";
    volatile UINT8 *bar=device_mapping(d,0,0x100000,1);
    if(!bar)return error;
    volatile UINT32 *lp=(volatile UINT32 *)(bar+0xe0010);
    volatile UINT32 *map=(volatile UINT32 *)(bar+0xfe24c);
    UINT32 prior=*lp;
    int ok=0;
    if(prior!=~0u&&(!(prior&4)||mt_own(lp,1))){
        UINT32 saved=*map;
        if(saved!=~0u){
            *map=(saved&0xffff0000)|0x7001;
            if((*map&65535)==0x7001){
                UINT32 chip=mm32(bar,0x40200),bound=mm32(bar,0x40020),rev=mm32(bar,0x40204);
                ok=chip==0x7961&&!(bound&128)&&rev!=~0u;
                if(ok){mt_rev=rev&255;mt_probed=1;}
            }
            *map=saved;
            if(*map!=saved)ok=0;
        }
    }
    if(ok)error=mt_pci_download(bar,cmd,patch,wm,scan);
    if(prior!=~0u&&(prior&4)&&!mt_own(lp,0))error="MT7921 release failed";
    if(!(cmd&2)&&pci_read(d->key,0)==d->id)pci_write16(d->key,4,cmd);
    return error;
}
static int mt_read_image(int patch,MtBlob *blob){
    static const UINT8 hashes[2][32]={
        {0x78,0x70,0x7a,0x2a,0xd2,0x95,0x87,0xcd,0xed,0x86,0x96,0xb1,0x08,0xb9,0xab,0xfb,
         0x88,0xe0,0xea,0x6b,0x60,0xb0,0x8c,0xfa,0x22,0xb3,0xb4,0x2e,0x67,0xde,0xf0,0x0a},
        {0x65,0xbb,0x2b,0x99,0x3e,0xd9,0x88,0x76,0xd6,0xc1,0x15,0xc2,0x95,0xc2,0xc7,0x73,
         0xf7,0x44,0x31,0x76,0x11,0x77,0x13,0x9b,0xea,0x23,0x40,0x91,0x45,0x40,0x2a,0xec}
    };
    const char *path=patch?"/workspace/firmware/WIFI_MT7961_patch_mcu_1_2_hdr.bin":
                           "/workspace/firmware/WIFI_RAM_CODE_MT7961_1.bin";
    unsigned h,a[3],read=0,n=patch?MT_PATCH_SIZE:MT_WM_SIZE;
    if(ws_open(path,1,&h))return 0;
    UINT8 *p=(void *)(UINTN)pages_get((n+4095)/4096,0);
    blob->data=p;
    int ok=p&&!ws_stat(NULL,h,a)&&a[0]==n&&!a[2]&&!ws_io(h,0,0,p,n,&read)&&read==n;
    if(ws_close(h))ok=0;
    if(ok)ok=firmware_sha256(p,n,hashes[patch])&&mt_image(p,n,patch,&blob->image);
    return ok;
}
static unsigned mt_usb_count(void);
static const char *mt_first_usb_boot(const MtBlob *,const MtBlob *,int);
static void mt_check(int start){
    MtBlob patch={0},wm={0};
    if(!ws_idle())mt_status="Storage busy";
    else if(!mt_read_image(1,&patch))mt_status="MT7961 patch missing or invalid";
    else if(!mt_read_image(0,&wm))mt_status="MT7961 firmware missing or invalid";
    else if(!start)mt_status="MT7961 firmware verified";
    else{
        mt_status=mt_usb_count()?mt_first_usb_boot(&patch,&wm,start==WIFI_SCAN||start==WIFI_UI_SCAN):mt_pci_boot(&patch,&wm,start==WIFI_SCAN||start==WIFI_UI_SCAN);
        if(!mt_status)mt_status="MT7921 firmware started / offline";
    }
    if(patch.data)pages_put((UINTN)patch.data);
    if(wm.data)pages_put((UINTN)wm.data);
}
