static int quz_read(EFI_LOADED_IMAGE *src,UINT8 **image){
    UINTN n=0;
    int status=read_bounded(src,L"\\EFI\\NativeOS\\iwlwifi-QuZ-a0-jf-b0-77.ucode",
                            image,QUZ_BYTES,QUZ_BYTES,&n);
    if(status==1&&!quz_valid(*image,n)){
        FreePool(*image);
        *image=NULL;
        return BOOT_IO;
    }
    return status;
}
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
    provisioned=read_keys(installed);
    if(installed)storage_prepare(installed);
    visit_pci(pci_firmware);
    unsigned firmware_pages=0;
    if(quz_present()&&quz_read(loaded,&quz_firmware)==1)
        firmware_pages=(QUZ_BYTES+4095)/4096;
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
    boot_pages=firmware_pages+wall_pages+(canvas_bytes()+4095)/4096+sizeof(Area)/4096+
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
