// One selected adapter owns the station and its PCI function.
typedef struct {
    unsigned id;
    const char *name;
    int (*probe)(Device *);
    void (*load)(int);
    int (*join)(const UINT8 *,UINTN,const UINT8 *);
    void (*stop)(void);
    int (*send)(const UINT8 *,unsigned);
    void (*service)(void);
} RadioDriver;
static const RadioDriver *radio;
static Device *radio_device;
static int radio_cancel;
#include "iwl8265.h"
#ifdef NATIVE_QUZ
#include "quz/native.h"
#endif
static int radio_owns(const Device *d){
    return d&&(wifi.dev==d||(radio_device&&radio_device->key==d->key));
}
static int radio_bind(const RadioDriver *driver,Device *d){
    if(radio_device||d->id!=driver->id||(d->class_rev>>8)!=0x028000||!driver->probe(d))return 0;
    radio=driver;
    radio_device=d;
    return 1;
}
static void wifi_probe(void){
    static const RadioDriver drivers[]={
        {0x24fd8086,"Intel 8265",iwl_probe,iwl_load,sta_select,wifi_quiesce,sta_send,wifi_service},
#ifdef NATIVE_QUZ
        {0xa0f08086,"Intel QuZ",quz_probe,quz_load,quz_join,quz_stop,quz_queue,quz_service},
#endif
    };
    if(radio_device)return;
    for(unsigned i=0;i<device_count;i++){
        Device *d=devices+i;
        if((d->class_rev>>8)!=0x028000)continue;
        for(unsigned j=0;j<sizeof drivers/sizeof drivers[0];j++){
            if(radio_bind(drivers+j,d))return;
        }
    }
}
static void wifi_load(int start){
    if(radio&&!radio_cancel&&!radio_busy()&&!power_pending)radio->load(start);
}
int lab_wifi_join(const UINT8 *name,UINTN size,const UINT8 *pmk){
    return radio&&!radio_cancel&&!power_pending&&!radio_busy()&&radio->join(name,size,pmk);
}
int lab_wifi_select(const UINT8 *name,UINTN size){return lab_wifi_join(name,size,NULL);}
static void radio_disconnect(void){
    if(!radio||radio_closing)return;
    if(!radio_idle(NULL)){radio_cancel=1;return;}
    radio_cancel=0;
    sta_stop("Disconnected");
}
static void radio_stop(void){
    if(radio_closing)return;
    radio_closing=1;
    sta_stop("Radio offline");
}
