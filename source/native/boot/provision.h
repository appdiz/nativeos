// Provisioned per installation. Never embed keys in the build.
static UINT8 console_keys[64];
static int paired_usb;

static int provisioned;
// Distinguish absence, wrong size and failed I/O for the update banks.
// A NULL destination requests allocation only after the length is checked.
enum { BOOT_IO=-1, BOOT_SIZE=-2, BOOT_ALLOC=-3 };
static int boot_read_file(EFI_FILE_HANDLE root,CHAR16 *path,UINT8 **buf,UINTN min,UINTN cap,UINTN *size){
    EFI_FILE_HANDLE file=NULL;
    EFI_STATUS s=root->Open(root,&file,path,EFI_FILE_MODE_READ,0);
    if(EFI_ERROR(s))return s==EFI_NOT_FOUND?0:BOOT_IO;
    EFI_FILE_INFO *info=LibFileInfo(file);
    UINT8 *data=*buf;
    UINTN len=cap;
    int ok=BOOT_IO;
    if(info&&!(info->Attribute&EFI_FILE_DIRECTORY)){
        if(info->FileSize<min||info->FileSize>cap)ok=BOOT_SIZE;
        else{
            if(!data){
                len=info->FileSize;
                data=AllocatePool(len);
            }
            if(!data)ok=BOOT_ALLOC;
            else if(!EFI_ERROR(file->Read(file,&len,data))&&len==info->FileSize)ok=1;
        }
    }
    if(ok>0&&!*buf){
        // An exact-sized read alone cannot detect growth since LibFileInfo.
        UINT8 byte;
        UINTN extra=1;
        if(EFI_ERROR(file->Read(file,&extra,&byte))||extra)ok=BOOT_IO;
    }
    if(info)FreePool(info);
    if(EFI_ERROR(file->Close(file))&&ok!=BOOT_ALLOC)ok=BOOT_IO;
    if(ok>0){*buf=data;*size=len;}
    else if(!*buf&&data)FreePool(data);
    return ok;
}
// Optional media may be absent. Allocation failure still stops installation.
static int read_bounded(EFI_LOADED_IMAGE *loaded,CHAR16 *path,UINT8 **buf,UINTN min,UINTN cap,UINTN *size){
    EFI_FILE_HANDLE root=loaded?LibOpenRoot(loaded->DeviceHandle):NULL;
    if(!root)return 0;
    int r=boot_read_file(root,path,buf,min,cap,size);
    root->Close(root);
    return r==BOOT_ALLOC?-1:r==1;
}
static int read_local(EFI_LOADED_IMAGE *loaded,CHAR16 *path,UINT8 *buf,UINTN cap,UINTN *size){
    return buf&&read_bounded(loaded,path,&buf,1,cap,size)==1;
}
static int read_keys(EFI_LOADED_IMAGE *loaded){
    UINTN n=0;
#ifdef NATIVE_PORTABLE
    CHAR16 *path=L"\\EFI\\NativeOS\\Console.key";
#else
    CHAR16 *path=L"\\EFI\\OptiPlexLab\\Console.key";
#endif
    if(!read_local(loaded,path,console_keys,sizeof(console_keys),&n)||
       n!=sizeof(console_keys))return 0;
    UINT8 empty[32]={0};
    return !eq(console_keys,empty,32)&&!eq(console_keys+32,empty,32);
}
