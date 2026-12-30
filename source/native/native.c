// Native composition and post-UEFI startup. Hardware brokers remain in the host.
#include <efi.h>
#include <efilib.h>
#include "network/wire.h"
#include "../display/gop.h"
#include "../display/metrics.h"
#include "core/engine.h"
#include "core/timers/tsc.h"
#include "core/timers/ordered.h"
#include "core/timers/timer.h"
#include "core/io.h"
extern volatile UINT64 clock_irqs,foreground_irqs;
#define DISPLAY_WAKE() (clock_irqs+foreground_irqs)
#define DISPLAY_DUE() (timers.head&&timer_near(ticks()))
#include "drivers/gpu/output.h"
static void web_request(void);
#define STORE_ONLINE_REFRESH() web_request()
static int native_x64_run(const unsigned char *,unsigned,unsigned,int *);
#define NATIVE_X64_HOST 1
#include "apps/x64/image.h"
static const char *nx_reason;
static char nx_output[NX_OUTPUT_SIZE];
#include "ui/panel.h"

static void stop(const char *why) __attribute__((noreturn));
static void stop(const char *why){
#ifdef NATIVE_VM_TEST
    for(const char *a=why;*a;a++)__asm__ volatile("outb %0,$0xe9"::"a"(*a));
#endif
    note(why);
    for(;;)__asm__ volatile("cli; hlt");
}
static void fence(void){__asm__ volatile("mfence":::"memory");}
#include "core/memory/pages.h"
#include "core/task.h"
static void save_frequency(unsigned target);
#include "core/cpu/telemetry.h"
#include "core/memory/cache.h"
#include "core/memory/dma_pages.h"
#include "drivers/ethernet/controller.h"
static unsigned nv_selected_reader(void);
static int nv_workers_idle(void);
static int nv_worker_read(unsigned core,uint32_t rel,unsigned count,uint8_t *dst);
#define NV_WORKER_IDLE nv_workers_idle
#define NV_WORKER_SELECTED nv_selected_reader
#define NV_WORKER_READ nv_worker_read
#include "drivers/nvme/storage.h"
#include "platform/discover.h"
#include "platform/pci.h"
#include "drivers/gpu/firmware.h"
#include "ui/adapters/displays.h"
#include "drivers/gpu/layout.h"
static int gpu_begin(void);
static int gpu_switching(void);
static void gpu_present(void);
static void gpu_shutdown(void);
static void gpu_detect_later(void);
static const char *gpu_name(const Device *d);
static void save_display(void);
static void save_mode(unsigned id,unsigned millihz);
static void save_desktop(void);
static void save_sound(void);
static int recall_display(MonitorList *list);
static void restore_display(void);
static const char *settings_warning;
#include "platform/reset.h"
#include "boot/bootvars.h"
#include "boot/dell.h"
#include "core/cpu/cores.h"
#include "core/cpu/port.h"
#include "ui/adapters/telemetry.h"
#define LAB_INPUT_STORAGE 1
#include "input_prefs.h"
#include "boot/provision.h"
#include "boot/deferred.h"
#include "services/console.h"
#include "core/interrupts/device_irq.h"
#include "drivers/nvme/nv_irq.h"
#include "drivers/nvme/owners.h"
#include "platform/platform.h"
#include "drivers/audio/hda.h"



#include "core/host.h"
void *native_pages(unsigned n){return (void*)(UINTN)pages_get(n,0);}
void native_release(void *p){pages_put((UINTN)p);}
#include "core/timers/calendar.h"
#include "apps/pins.h"
#include "dev/cc.h"
#include "packages/store.h"
#include "drivers/wifi/radio.h"
#include "network/web.h"
#ifdef NATIVE_PORTABLE
#include "boot/catalogue.h"
#endif
#include "ui/desktop/saver.h"
#include "drivers/usb/xhci.h"
#include "drivers/wifi/mt7921/usb_mcu.h"
static unsigned mt_usb_devices(XSlot **first){
    unsigned count=0;
    for(unsigned i=0;i<xhost_count;i++){
        XHost *hc=xhosts+i;
        if(hc->state!=X_RUNNING)continue;
        for(unsigned j=0;j<hc->used;j++){
            XSlot *s=hc->slots_used[j];
            if(s&&!s->retiring&&s->mt_chip==0x7961){
                if(!count&&first)*first=s;
                count++;
            }
        }
    }
    return count;
}
static unsigned mt_usb_count(void){return mt_usb_devices(NULL);}
static const char *mt_first_usb_boot(const MtBlob *patch,const MtBlob *wm,int scan){
    XSlot *s=NULL;
    if(!mt_usb_devices(&s))return "MT7921U removed";
    return mt_usb_boot(s,patch,wm,scan);
}
#include "drivers/audio/router.h"
#include "ui/adapters/native.h"
#include "ui/adapters/usb.h"
#include "boot/display_cache.h"
#include "core/memory/large.h"
#include "drivers/gpu/driver.h"
#include "ui/adapters/settings.h"
#include "drivers/i8042.h"
#include "boot/enroll.h"
#include "services/board.h"
static int module_shutdown(void);
#include "core/dispatch.h"
#include "apps/x64/runtime.h"
// Only unowned functions may accept a local PCI driver. Ignore the
// binding being considered here so replacement rechecks built-in ownership.
static int module_reserved(const Device *d){
    return !d||gpu_name(d)||(d->key==nic_key&&bar)||(d->key==nv.pci&&d->id==nv.id)||
           xhost_for(d)||wifi.dev==d||(d->class_rev>>16)==0x0403;
}
#include "drivers/modules/runtime.h"
#include "drivers/modules/check.h"
#include "network/dhcp.h"
#ifdef NATIVE_VM_TEST
#include "tests/vm/boot.h"
#endif
// Startup uses the same resumable stack as later local file actions.
// USB ownership and the Ethernet PHY can progress during NVMe validation.
static __attribute__((cold)) void boot_devices(void){
    storage_start();
    turbo_state=start_turbo(platform_power_allowed(nv.stage,nv.id));
    cpu_monitor_start();
#ifdef NATIVE_VM_TEST
    UINT64 before_ap=idle_waits;
    if(!clock_ready||!before_ap||!nv_irqs)stop("VM storage before alarm or MSI");
    speed_init(1);
    if(idle_waits==before_ap)stop("VM AP timer wake");
#else
    speed_init(0);
#endif
    nv_bind_workers();
    store_init();
#ifdef NATIVE_PORTABLE
    if(online_requested&&web_complete(&web_response))web_commit();
    else if(online_requested)store_status="Firmware HTTPS unavailable. Using local catalogue.";
#endif
    settings_load();
#ifdef NATIVE_PORTABLE
    if(!lab_enabled){
        settings_warning="Installed volume unavailable. Check drive and partition identity.";
        store_status="Installed volume unavailable. No changes saved.";
    }
#endif
    places_start();
    ui_begin();
    wifi_restore();
    bench_turn=benchmark_turn;
    boot_loading=0;
}
static void run(void) __attribute__((noreturn));
static void run(void){
    simd_setup(&boot_simd);
    copy_select(boot_simd.verified);
    network_epoch=ticks();
    clock_begin();
    wifi_probe();
    audio_probe();
    ui_first_frame();
    io_start();
    clock_prepare();
    dell_start();
    ps2_start();
    if(!task_start_pages(&desktop_job,&desktop_job,boot_devices,32))boot_devices();
#ifdef NATIVE_VM_TEST
    while(boot_loading){
        engine_dispatch();
        if(boot_loading)engine_wait(0,0);
    }
    vm_check();
#endif
    live_frames=1;
    network_loop();
}
#include "boot/wifi_efi.h"
#include "boot/entry.h"
