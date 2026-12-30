#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "drivers/wifi/linux_ids.h"
int main(void){
    assert(!strcmp(mt792x_pci(0x796114c3),"MediaTek MT7921"));
    assert(!mt792x_pci(0x24fd8086)&&!mt792x_pci(0x79618086));
    uint8_t a[74]={9,2,74,0,1,1,0,128,50,9,4,0,0,8,255,255,255,0};
    uint8_t addr[]={0x84,0x85,8,4,5,6,7,9};
    MtEndpoints ep;
    for(unsigned i=0;i<8;i++){
        uint8_t b[]={7,5,addr[i],2,0,2,0};
        memcpy(a+18+7*i,b,7);
    }
    assert(mt7921_usb(0x0e8d,0x7961,a,sizeof a,&ep));
    assert(ep.in[0]==9&&ep.in[1]==11&&ep.out[0]==16&&ep.out[1]==8&&ep.packet==512);
    assert(!mt7921_usb(0x0e8d,0x7962,a,sizeof a,&ep));
    for(unsigned i=0;i<sizeof a;i++)assert(!mt7921_usb(0x0e8d,0x7961,a,i,&ep));
    a[27]=a[20];assert(!mt7921_usb(0x0e8d,0x7961,a,sizeof a,&ep));
    a[27]=0x85;a[16]=1;assert(!mt7921_usb(0x0e8d,0x7961,a,sizeof a,&ep));
    a[16]=255;a[9]=0;assert(!mt7921_usb(0x0e8d,0x7961,a,sizeof a,&ep));
    puts("PASS MediaTek PCI IDs, USB endpoint mapping, duplicates and malformed descriptors");
}
