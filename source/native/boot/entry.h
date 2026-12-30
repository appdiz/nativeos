#include "clock_calibration.h"
#ifdef NATIVE_PORTABLE
// Prefer compact code for the one-time installer and release menus.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("Os")
#endif
#include "install.h"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
#endif
// Record trial entry even when Native cannot mount the paired USB later.
static void radio_entry(EFI_HANDLE device){
    EFI_FILE_HANDLE root=LibOpenRoot(device),file=NULL;
    if(!root)return;
    // All paired boots. quz_run verifies the same digest on both paths.
    UINTN bytes=0;
    boot_read_file(root,L"\\workspace\\firmware\\iwlwifi-QuZ-a0-jf-b0-77.ucode",
                   &quz_boot_image,QUZ_BYTES,QUZ_BYTES,&bytes);
    if(!perf.trial){root->Close(root);return;}
    UINT64 mode=EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE|EFI_FILE_MODE_CREATE;
    if(!EFI_ERROR(root->Open(root,&file,L"\\workspace\\dell-radio.log",mode,0))){
        UINT8 record[192]={0};
        Report report={record,0,sizeof record};
        say(&report,"DellRadio1 crc=");
        rnumber(&report,perf.update.crc,16,8);
        say(&report," status=UEFI entry\r\n");
        UINTN n=sizeof record;
        if(!EFI_ERROR(file->Write(file,&n,record))&&n==sizeof record)file->Flush(file);
        file->Close(file);
    }
    root->Close(root);
}
static void boot_ram(const EFI_MEMORY_DESCRIPTOR *map,UINTN bytes,UINTN stride){
    if(stride<sizeof *map||bytes%stride)return;
    for(UINTN off=0;off<bytes;off+=stride){
        const EFI_MEMORY_DESCRIPTOR *m=(const void *)((const UINT8 *)map+off);
        if(m->Type!=EfiConventionalMemory||!(m->Attribute&EFI_MEMORY_WB)||
           (m->Attribute&EFI_MEMORY_RUNTIME)||(m->PhysicalStart&4095)||
           m->NumberOfPages>((UINT64_MAX-m->PhysicalStart)>>12))continue;
        cache_add_ram(m->PhysicalStart,m->NumberOfPages);
    }
}
EFI_STATUS efi_main(EFI_HANDLE image,EFI_SYSTEM_TABLE *sys){
    InitializeLib(image,sys);
    reset_prepare(sys);
    platform_prepare(sys);
    EFI_LOADED_IMAGE *loaded=NULL;
    if(EFI_ERROR(BS->HandleProtocol(image,&LoadedImageProtocol,(VOID**)&loaded)))loaded=NULL;

    if(loaded&&loaded->LoadOptions&&loaded->LoadOptionsSize==sizeof(PairedBoot)){
        PairedBoot *boot=loaded->LoadOptions;
        if(boot->metrics.update.magic==LAB_UPDATE_MAGIC&&boot->metrics.update.slot<=2){
            extern void ws_portable(const UINT8 *);
            perf=boot->metrics;
            ws_portable(boot->media);
            paired_usb=1;
            deferred_boot(loaded->DeviceHandle,boot->media);
            radio_entry(loaded->DeviceHandle);
            if(boot->unlocked==1){
                cp(machine_key,boot->wifi,sizeof machine_key);
                machine_ready=1;
            }
            cp(console_keys,boot->console,sizeof console_keys);
            sta_clear(boot->console,sizeof boot->console);
            sta_clear(boot->wifi,sizeof boot->wifi);
        }
    }else if(loaded&&loaded->LoadOptions&&loaded->LoadOptionsSize==sizeof perf){
        CopyMem(&perf,loaded->LoadOptions,sizeof perf);
        if(perf.update.magic!=LAB_UPDATE_MAGIC||perf.update.slot>2)ZeroMem(&perf,sizeof perf);
    }
    EFI_LOADED_IMAGE *installed=loaded;
#ifdef NATIVE_PORTABLE
    EFI_STATUS choice=portable_select(image,loaded);
    if(choice!=EFI_SUCCESS)return choice;
    // Live must not provision SSH or take ownership of an installed disk.
    if(portable_live())installed=NULL;
#endif
    if(!screen_open(640,360))return EFI_UNSUPPORTED;
    gpu_firmware();
    EFI_PHYSICAL_ADDRESS frames=0;
    if(EFI_ERROR(BS->AllocatePages(AllocateAnyPages,EfiLoaderData,
        (canvas_bytes()+4095)/4096,&frames)))return EFI_OUT_OF_RESOURCES;
    BootClock calibration={0};
    boot_clock_begin(&calibration);
    canvas_init((UINT32 *)(UINTN)frames);
    unsigned wall_pages=desktop_wallpaper(loaded);
    boot_clock_mark(&calibration,0);
    provisioned=paired_usb||read_keys(installed);
    if(installed&&!paired_usb){storage_prepare(installed);wifi_prepare_key();}
    visit_pci(pci_firmware);
    boot_clock_mark(&calibration,1);
    if(!hz)return EFI_DEVICE_ERROR;
    speed_prepare();
    EFI_PHYSICAL_ADDRESS base=0xffffffffULL;
    EFI_STATUS s=BS->AllocatePages(AllocateMaxAddress,EfiLoaderData,sizeof(Area)/4096,&base);
    if(EFI_ERROR(s))return s;
    ring=(Area *)(UINTN)base;
    zero((UINT8 *)ring,sizeof(Area));
    // Explicit Native allocations only. Do not charge firmware reservations
    // or hardware address holes as RAM consumed by Native.
    boot_pages=wall_pages+(canvas_bytes()+4095)/4096+sizeof(Area)/4096+
               (loaded?(loaded->ImageSize+4095)/4096:0)+
               (nv.dma?sizeof(*nv.dma)/4096:0)+(speed_pages[2]?3:0);
    EFI_MEMORY_DESCRIPTOR *map=NULL;
    UINTN bytes=0,k=0,ds=0;UINT32 ver=0;
    Print(L"Bare Metal " NATIVE_VERSION_W L" - handing off\r\n");
    if(BS->GetMemoryMap(&bytes,NULL,&k,&ds,&ver)!=EFI_BUFFER_TOO_SMALL)goto fail;
    UINTN cap=bytes+65536;
    if(EFI_ERROR(BS->AllocatePool(EfiLoaderData,cap,(VOID**)&map)))goto fail;
    for(int i=0;i<3;i++){
        bytes=cap;
        s=BS->GetMemoryMap(&bytes,map,&k,&ds,&ver);
        if(EFI_ERROR(s))break;
        s=BS->ExitBootServices(image,k);
        if(s==EFI_INVALID_PARAMETER)continue;
        if(EFI_ERROR(s))break;
        __asm__ volatile("cli":::"memory");
        cache_init();
        boot_ram(map,bytes,ds);
        pci_discover();
        display_cache_start();
        ram_large_start();
        identity_root=identity_active();
        gpu_start();
        Device *net=pci_network();
        if(net){nic_key=net->key;bar=(UINT32)pci_base(net,2);}
        run();
    }
    stop("ExitBootServices failed. Power cycle.");
fail:
    BS->FreePages(base,sizeof(Area)/4096);
    return EFI_OUT_OF_RESOURCES;
}
