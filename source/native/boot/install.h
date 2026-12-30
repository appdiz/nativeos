// Portable builds only. This chooser runs before ExitBootServices. The
// default path never enumerates installation targets or opens a write handle.
#define MEDIA_FLAG L"\\EFI\\NativeOS\\Live.txt"
#define BOOT_FILE L"\\EFI\\BOOT\\BOOTX64.EFI"
#define PROFILE_FILE L"\\EFI\\NativeOS\\Volume.bin"
#define MEDIA_CATALOG L"\\EFI\\NativeOS\\Native.cat"
typedef struct {
    EFI_HANDLE device;
    NativeProfile profile;
    UINTN bus,slot,function;
    UINT32 media,unit;
} InstallTarget;
#include "panel.h"
static EFI_HANDLE setup_source;
#include "disk/device.h"
static int setup_present(const EFI_BLOCK_IO_MEDIA *m,int partition){
    return m&&m->MediaPresent&&!m->ReadOnly&&!m->RemovableMedia&&m->LogicalPartition==partition&&
           m->BlockSize==512&&m->LastBlock!=UINT64_MAX&&m->IoAlign<=sizeof setup->buffer&&
           (!m->IoAlign||!((UINTN)setup->buffer%m->IoAlign));
}
static EFI_BLOCK_IO *setup_io(EFI_HANDLE device,int partition){
    EFI_BLOCK_IO *io=NULL;
    if(EFI_ERROR(BS->HandleProtocol(device,&BlockIoProtocol,(VOID**)&io)))return NULL;
    return io&&setup_present(io->Media,partition)?io:NULL;
}
static const uint8_t *setup_sector(uint64_t lba){
    EFI_BLOCK_IO *io=setup->disk;
    if(!io||lba>io->Media->LastBlock||
       EFI_ERROR(io->ReadBlocks(io,setup->media,lba,512,setup->buffer)))return NULL;
    return setup->buffer;
}
static int setup_layout(EFI_BLOCK_IO *io,UINT32 media,BootDisk *d,uint32_t *serial){
    setup->disk=io;
    setup->media=media;
    int ok=portable_layout(d,serial);
    setup->disk=NULL;
    return ok;
}
static int setup_partition(EFI_HANDLE device,InstallTarget *out){
    EFI_BLOCK_IO *part=setup_io(device,1);
    if(!part)return 0;
    EFI_DEVICE_PATH *path=DevicePathFromHandle(device),*node=setup_controller(path,out);
    EFI_HANDLE disk=NULL;
    BootDisk d={.bytes=512,.read_one=setup_sector};
    if(!storage_partition(node,&d)||d.count!=part->Media->LastBlock+1)return 0;
    // Locate the containing namespace, never a controller with a similar name.
    EFI_DEVICE_PATH *copy=DuplicateDevicePath(path);
    if(!copy)return 0;
    EFI_DEVICE_PATH *end=(void*)((UINT8*)copy+((const UINT8*)node-(const UINT8*)path));
    SetDevicePathEndNode(end);
    EFI_DEVICE_PATH *rest=copy;
    int ok=!EFI_ERROR(BS->LocateDevicePath(&BlockIoProtocol,&rest,&disk))&&rest==end;
    FreePool(copy);
    if(!ok||!setup_other_disk(disk))return 0;
    EFI_BLOCK_IO *io=setup_io(disk,0);
    if(!io)return 0;
    d.blocks=io->Media->LastBlock+1;
    uint32_t serial=0;
    if(!setup_layout(io,io->Media->MediaId,&d,&serial))return 0;
    NativeProfile *m=&out->profile;
    setup_profile(m,&d,m->ns,serial);
    out->device=device;
    out->media=part->Media->MediaId;
    return profile_matches(&d,m);
}
static int write_new(EFI_FILE_HANDLE root,CHAR16 *path,const void *bytes,UINTN size){
    EFI_FILE_HANDLE f=NULL;
    EFI_STATUS r=root->Open(root,&f,path,EFI_FILE_MODE_READ,0);
    if(!EFI_ERROR(r)){f->Close(f);return 0;}
    if(r!=EFI_NOT_FOUND)return 0;
    UINT64 mode=EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE|EFI_FILE_MODE_CREATE;
    if(EFI_ERROR(root->Open(root,&f,path,mode,bytes?0:EFI_FILE_DIRECTORY)))return 0;
    int ok=1;
    if(bytes){
        UINTN n=size;
        ok=!EFI_ERROR(f->Write(f,&n,(VOID*)bytes))&&n==size&&!EFI_ERROR(f->Flush(f));
    }
    if(EFI_ERROR(f->Close(f)))ok=0;
    if(!ok||!bytes)return ok;
    if(EFI_ERROR(root->Open(root,&f,path,EFI_FILE_MODE_READ,0)))return 0;
    EFI_FILE_INFO *info=LibFileInfo(f);
    ok=info&&info->FileSize==size;
    if(info)FreePool(info);
    for(UINTN pos=0;ok&&pos<size;){
        UINTN n=size-pos<sizeof(setup->buffer)?size-pos:sizeof(setup->buffer),actual=n;
        ok=!EFI_ERROR(f->Read(f,&actual,setup->buffer))&&actual==n&&
            eq(setup->buffer,(const UINT8*)bytes+pos,n);
        pos+=n;
    }
    f->Close(f);
    return ok;
}
#include "choice.h"
#include "update.h"

#include "disk/target.h"
enum { INSTALL_WALL_BYTES=1920*1080*4 };
typedef struct {BaseSystem base;UINT8 *app,*wall,*quz;} InstallMedia;
static int install_load(EFI_LOADED_IMAGE *src,InstallMedia *m){
    UINTN n;
    return read_bounded(src,BOOT_FILE,&m->app,512,SYSTEM_MAX,&n)==1&&
           system_base(src,m->app,n,&m->base)&&setup_loadable(src,m->app,n)&&
           quz_read(src,&m->quz)>=0&&
           read_bounded(src,PLATFORM_WALLPAPER,&m->wall,INSTALL_WALL_BYTES,INSTALL_WALL_BYTES,&n)>=0;
}
static void install_free(InstallMedia *m){
    if(m->app)FreePool(m->app);
    if(m->quz)FreePool(m->quz);
    if(m->wall)FreePool(m->wall);
}
// One ordered manifest. A directory has no payload, and the boot file is last.
static const char *install_publish(const InstallMedia *m,const NativeProfile *profile,
                                   EFI_FILE_HANDLE root,InstallSink *sink,UINT8 *scratch){
    InstallFile files[11]={
        {.path="0:\\workspace"},{.path="0:\\EFI"},{.path="0:\\EFI\\NativeOS"},{.path="0:\\EFI\\BOOT"},
        {"0:\\EFI\\NativeOS\\Volume.bin",profile,sizeof *profile},
        {"0:\\EFI\\NativeOS\\Base.bin",&m->base,sizeof m->base}
    };
    unsigned count=6;
    if(m->quz)files[count++]=(InstallFile){"0:\\EFI\\NativeOS\\iwlwifi-QuZ-a0-jf-b0-77.ucode",m->quz,QUZ_BYTES};
    if(m->wall)files[count++]=(InstallFile){"0:\\EFI\\NativeOS\\Alpine.bgrx",m->wall,INSTALL_WALL_BYTES};
    if(seed_size)files[count++]=(InstallFile){"0:\\workspace\\native.cat",seed_data,seed_size};
    files[count]=(InstallFile){"0:\\EFI\\BOOT\\BOOTX64.EFI",m->app,m->base.bytes};
    if(sink)return install_fat(sink,files,scratch);
    for(const InstallFile *v=files;v->path;v++){
        CHAR16 name[64];
        SPrint(name,sizeof name,L"%a",v->path+2); // The root handle already selects the volume.
        if(!write_new(root,name,v->data,v->bytes))return "File creation failed";
    }
    return NULL;
}
static int install_copy(EFI_LOADED_IMAGE *src,const SetupVolume *selected){
    InstallMedia media __attribute__((cleanup(install_free)))={0};
    if(!install_load(src,&media))return 0;
    SetupVolume fresh;
    EFI_FILE_HANDLE root=setup_volume(selected->disk.device,&fresh,NULL,selected);
    if(!root)return 0;
    int ok=!install_publish(&media,&fresh.disk.profile,root,NULL,NULL);
    root->Close(root);
    return ok;
}
#include "disk/menu.h"
#include "screen.h"
// A true result ends the installer session; never reuse stale handles.
static int setup_install(EFI_LOADED_IMAGE *src){
    setup_title(L"Install");
    if(!store_seed_ok(seed_data,seed_size)){
        setup_note(L"   Invalid signed Store catalogue. No changes made.\r\n");
        setup_pause();
        return 0;
    }
    SetupVolume targets[SETUP_TARGETS];
    unsigned found=setup_targets(targets,NULL,0);
    if(!found){
        setup_note(L"   No eligible target. No changes made.\r\n\r\n"
              L"   Prepared volumes need an empty FAT32 ESP labelled NATIVEOS.\r\n");
    }else setup_note(L"\r\n   Select an empty partition by number.\r\n");
    setup_note(L"   [D] Partition a drive    [Esc] Cancel\r\n");
    CHAR16 key=setup_key(0);
    if(key=='D')return drive_install(src);
    if(key<'1'||key>'0'+found)return 0;
    SetupVolume *t=targets+(key-'1');
    setup_note(L"\r\n   Target %c   NATIVEOS    %g\r\n"
          L"   Create EFI\\BOOT\\BOOTX64.EFI, EFI\\NativeOS and workspace.\r\n"
          L"   Existing partitions and boot order stay unchanged.\r\n",key,t->disk.profile.guid);
    if(!setup_confirm(L"INSTALL"))return 0;
    setup_title(L"Install   /   Save");
    setup_note(L"\r\n   Copying and verifying...\r\n");
    setup_panel();
    if(!install_copy(src,t)){
        setup_note(L"   Install stopped. Inspect the target for incomplete files.\r\n");
        setup_pause();
        return 0;
    }
    setup_complete(&t->disk.profile);
    return 1;
}
static EFI_STATUS setup_menu(EFI_LOADED_IMAGE *src,EFI_HANDLE win){
    unsigned delay=live_mode?8:2;
    for(;;){
        CHAR16 key=setup_choice(win!=NULL,delay);
        delay=0;
        if(!key)return EFI_SUCCESS;
        if(key=='U'){net_collect();return EFI_SUCCESS;}
        if(key==27)return EFI_ABORTED;
        if(!live_mode){
            if(key=='N'||key=='1')return EFI_SUCCESS;
            if(win&&(key=='W'||key=='2')){
                EFI_STATUS r=setup_start_windows(win);
                setup_title(L"Windows Boot Manager");
                Print(L"   Returned to NativeOS (%r). Press any key.\r\n",r);
                setup_key(0);
            }
            continue;
        }
        if(key=='L')return EFI_SUCCESS;
        if(key=='A'||key=='R')setup_system(src,key=='R');
        if((key=='D'&&drive_install(src))||(key=='I'&&setup_install(src))){
            setup_note(L"\r\n   Remove the installation media before restarting.\r\n\r\n"
                       L"   [R] Restart\r\n"
                       L"   [Esc] Return to firmware\r\n");
            do{key=setup_key(0);}while(key!='R'&&key!=27);
            if(key=='R')RT->ResetSystem(EfiResetCold,EFI_SUCCESS,0,NULL);
            return EFI_ABORTED;
        }
    }
}
static EFI_STATUS portable_select(EFI_HANDLE image,EFI_LOADED_IMAGE *src){
    if(!src||!src->DeviceHandle)return EFI_UNSUPPORTED;
    setup_source=src->DeviceHandle;
    setup_image=image;
    setup_secure=setup_flag(L"SecureBoot");
    if(setup_secure==1&&setup_flag(L"SetupMode")!=0)setup_secure=-1;
    UINTN n=0;
    UINT8 flag[8];
    BS->SetWatchdogTimer(0,0,0,NULL);
    if(!read_local(src,MEDIA_FLAG,flag,sizeof flag,&n)){
        if(!read_local(src,PROFILE_FILE,(UINT8*)&binding,sizeof binding,&n)||
           n!=sizeof binding||!profile_valid(&binding))return EFI_LOAD_ERROR;
        if(system_child(src))return EFI_SUCCESS;
    }else{
        if(n!=sizeof flag||!eq(flag,(const UINT8*)"NATIVE21",8))return EFI_LOAD_ERROR;
        seed_size=read_local(src,MEDIA_CATALOG,seed_data,sizeof seed_data,&n)?(unsigned)n:0;
        live_mode=1;
    }
    setup=setup_pages(sizeof *setup);
    if(!setup)return EFI_OUT_OF_RESOURCES;
    EFI_STATUS choice=setup_menu(src,live_mode?NULL:setup_windows());
    BS->FreePages((UINTN)setup,EFI_SIZE_TO_PAGES(sizeof *setup));
    setup=NULL;
    if(choice==EFI_SUCCESS&&!live_mode)system_boot(src);
    return choice;
}
