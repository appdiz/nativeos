#ifndef NATIVE_WIFI_LINUX_IDS
#define NATIVE_WIFI_LINUX_IDS
// Linux v6.12 drivers/net/wireless/mediatek/mt76/mt7921/{pci,usb}.c.
// Only the ID matching subset is supported. Do not claim a device without a transport.
#include <stdint.h>
struct pci_device_id { unsigned vendor,device; const char *driver_data; };
struct usb_device_id {
    uint16_t idVendor,idProduct;
    uint8_t bInterfaceClass,bInterfaceSubClass,bInterfaceProtocol;
};
#define PCI_DEVICE(v,d) .vendor=(v),.device=(d)
#define USB_DEVICE_AND_INTERFACE_INFO(v,p,c,s,i) .idVendor=(v),.idProduct=(p), \
    .bInterfaceClass=(c),.bInterfaceSubClass=(s),.bInterfaceProtocol=(i)
static inline const char *mt792x_pci(unsigned id){
    static const struct pci_device_id table[]={
        {PCI_DEVICE(0x14c3,0x7961),.driver_data="MediaTek MT7921"},
        {PCI_DEVICE(0x14c3,0x0608),.driver_data="MediaTek MT7921"},
        {PCI_DEVICE(0x14c3,0x7922),.driver_data="MediaTek MT7922"},
        {PCI_DEVICE(0x14c3,0x0616),.driver_data="MediaTek MT7922"},
        {PCI_DEVICE(0x14c3,0x7920),.driver_data="MediaTek MT7920"}
    };
    for(unsigned i=0;i<sizeof table/sizeof table[0];i++)
        if(table[i].vendor==(id&65535)&&table[i].device==(id>>16))return table[i].driver_data;
    return 0;
}
// mt76u_set_endpoints uses descriptor order, not endpoint number.
// Store xHCI device context indices: RX data, RX events, MCU commands, ACs and HCCA.
typedef struct {uint8_t in[2],out[6];unsigned packet;} MtEndpoints;
static inline int mt7921_usb(unsigned vid,unsigned pid,const uint8_t *a,unsigned n,MtEndpoints *ep){
    static const struct usb_device_id table[]={
        {USB_DEVICE_AND_INTERFACE_INFO(0x0e8d,0x7961,255,255,255)},
        {USB_DEVICE_AND_INTERFACE_INFO(0x3574,0x6211,255,255,255)},
        {USB_DEVICE_AND_INTERFACE_INFO(0x0846,0x9060,255,255,255)}
    };
    if(n<18||n>4096||a[0]!=9||a[1]!=2||n!=(a[2]|(unsigned)a[3]<<8))return 0;
    for(unsigned i=0;i<sizeof table/sizeof table[0];i++){
        const struct usb_device_id *d=table+i;
        if(vid!=d->idVendor||pid!=d->idProduct)continue;
        int match=0;
        unsigned inputs=0,outputs=0,seen=0;
        MtEndpoints ports={0};
        for(unsigned j=9;j<n;j+=a[j]){
            if(n-j<2||a[j]<2||a[j]>n-j)return 0;
            if(a[j+1]==4){
                if(a[j]<9)return 0;
                match=!a[j+3]&&a[j+5]==d->bInterfaceClass&&a[j+6]==d->bInterfaceSubClass&&
                    a[j+7]==d->bInterfaceProtocol;
                if(match&&(inputs||outputs))return 0;
            }else if(match&&a[j+1]==5){
                if(a[j]<7)return 0;
                if((a[j+3]&3)!=2)continue;
                unsigned addr=a[j+2],dc=(addr&15)*2+(addr>>7);
                unsigned size=a[j+4]|(unsigned)a[j+5]<<8;
                if(dc<2||(addr&0x70)||(seen&(1u<<dc)))return 0;
                if((size!=512&&size!=1024)||(ports.packet&&size!=ports.packet))return 0;
                ports.packet=size;seen|=1u<<dc;
                if(dc&1){
                    if(inputs==2)return 0;
                    ports.in[inputs++]=dc;
                }else{
                    if(outputs==6)return 0;
                    ports.out[outputs++]=dc;
                }
            }
        }
        if(inputs!=2||outputs!=6)return 0;
        *ep=ports;
        return 1;
    }
    return 0;
}
#undef PCI_DEVICE
#undef USB_DEVICE_AND_INTERFACE_INFO
#endif
