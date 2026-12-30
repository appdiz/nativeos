// The pairing utility personalizes this field before the menu is measured.
static const UINT8 signer[32]="OptiPlexLab-pair-key-v1";
static PairedBoot paired;
#define machine_key paired.wifi
#define machine_ready paired.unlocked
static void sta_clear(void *p,UINTN n){
    volatile UINT8 *v=p;
    while(n--)*v++=0;
}
#include "../native/boot/wifi_efi.h"
#undef machine_key
#undef machine_ready
void lab_fault(void){for(;;)__asm__ volatile("pause");}
extern int lab_verify_image(const UINT8 *,const UINT8 *,const void *,UINTN);
static int paired_read(EFI_FILE_HANDLE root,CHAR16 *name,UINT8 *dst,UINTN size){
    EFI_FILE_HANDLE f=NULL;
    if(EFI_ERROR(root->Open(root,&f,name,EFI_FILE_MODE_READ,0)))return 0;
    EFI_FILE_INFO *info=LibFileInfo(f);
    UINTN n=size;
    int ok=info&&info->FileSize==size&&!EFI_ERROR(f->Read(f,&n,dst))&&n==size;
    if(info)FreePool(info);
    f->Close(f);
    return ok;
}
static int paired_prepare(EFI_HANDLE device){
    EFI_FILE_HANDLE root=LibOpenRoot(device);
    if(!root)return 0;
    UINT8 sig[64];
    int ok=paired_read(root,L"\\EFI\\OptiPlexLab\\Lab.id",paired.media,sizeof paired.media)&&
        paired_read(root,L"\\EFI\\OptiPlexLab\\Console.key",paired.console,sizeof paired.console)&&
        paired_read(root,L"\\EFI\\OptiPlexLab\\Console.sig",sig,sizeof sig)&&
        lab_verify_image(signer,sig,paired.console,sizeof paired.console);
    root->Close(root);
    // PCR 4 still measures the stable menu containing the signing key.
    if(ok)wifi_prepare_key();
    return ok;
}
static int paired_verify(EFI_FILE_HANDLE root,UINT32 slot,void *data,UINTN n){
    UINT8 sig[64];
    CHAR16 *name=slot==1?L"\\EFI\\OptiPlexLab\\LabA.sig":
                 slot==2?L"\\EFI\\OptiPlexLab\\LabB.sig":L"\\EFI\\OptiPlexLab\\Native.sig";
    return paired_read(root,name,sig,sizeof sig)&&lab_verify_image(signer,sig,data,n);
}
