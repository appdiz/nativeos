#include "../native/boot/switch.h"
// Separate from both update journals. A missing or torn record selects ProjectOS.
static int dual_default(EFI_HANDLE device,int save){
    EFI_FILE_HANDLE root=LibOpenRoot(device),file=NULL;
    if(!root)return -1;
    UINT64 mode=EFI_FILE_MODE_READ|(save>=0?EFI_FILE_MODE_WRITE:0);
    EFI_STATUS s=root->Open(root,&file,L"\\EFI\\BOOT\\Choice.bin",mode,0);
    root->Close(root);
    if(EFI_ERROR(s))return -1;
    UINT8 record[8]={'D','U','A','L','1',':','P','\n'};
    UINTN n=sizeof record;
    int result=-1;
    if(save>=0){
        record[6]=save?'O':'P';
        if(!EFI_ERROR(file->Write(file,&n,record))&&n==8&&!EFI_ERROR(file->Flush(file)))
            result=save;
    }else if(!EFI_ERROR(file->Read(file,&n,record))&&n==8&&
             !CompareMem(record,"DUAL1:",6)&&record[7]=='\n'){
        if(record[6]=='P')result=0;
        if(record[6]=='O')result=1;
    }
    if(EFI_ERROR(file->Close(file)))return -1;
    return result;
}
static EFI_STATUS projectos(EFI_HANDLE device){
    EFI_DEVICE_PATH *dp=FileDevicePath(device,L"\\EFI\\BOOT\\ProjectOS.efi");
    if(!dp)return EFI_OUT_OF_RESOURCES;
    EFI_HANDLE child=NULL;
    EFI_STATUS s=BS->LoadImage(FALSE,self,dp,NULL,0,&child);
    FreePool(dp);
    if(EFI_ERROR(s)){
        if(child)BS->UnloadImage(child);
        return s;
    }
    return BS->StartImage(child,NULL,NULL);
}
static EFI_STATUS dual_boot(void){
    EFI_LOADED_IMAGE *li=NULL;
    EFI_STATUS s=BS->HandleProtocol(self,&LoadedImageProtocol,(VOID**)&li);
    if(EFI_ERROR(s)||!li)return EFI_NOT_FOUND;
    EFI_HANDLE device=li->DeviceHandle;
    BS->SetWatchdogTimer(0,0,0,NULL);
    int saved=dual_default(device,-1),selected=saved==1;
    DellBoot next={0};
    int trial=0;
    if(saved>=0&&dell_read(L"DellNext",7,&next)&&!CompareMem(&next.pair,signer,16)){
        int to=next.os=='O';
        if(next.phase=='R'){
            int prior=!to;
            if(saved!=prior&&dual_default(device,prior)==prior&&dual_default(device,-1)==prior)
                saved=selected=prior;
            if(saved==prior)next.phase='Q';
        }
        if(next.phase=='C'&&dual_default(device,to)==to&&dual_default(device,-1)==to)
            saved=selected=to;
        if((next.phase=='Q'||(next.phase=='C'&&saved==to))&&RT->SetVariable(L"DellNext",&dell_guid,0,0,NULL)==EFI_SUCCESS
            &&next.phase=='Q'&&saved!=to){
            trial=1;selected=to;
        }
    }
    int remaining=250,redraw=1;
    out->EnableCursor(out,FALSE);
    for(;;){
        if(redraw){
            color(EFI_LIGHTGRAY);out->ClearScreen(out);
            color(EFI_LIGHTCYAN);Print(L"\r\n  DELL   /   USB\r\n\r\n");
            color(selected?EFI_LIGHTGRAY:EFI_WHITE|EFI_BACKGROUND_BLUE);
            Print(L"  1   ProjectOS      \r\n");
            color(selected?EFI_WHITE|EFI_BACKGROUND_BLUE:EFI_LIGHTGRAY);
            Print(L"  2   OptiPlex Lab   \r\n");
            color(EFI_LIGHTGRAY);
            Print(L"\r\n  1 ou 2 para iniciar   |   Setas + Enter   |   Esc para sair\r\n");
            redraw=0;
        }
        if(remaining>0&&!(remaining%50))
            Print(L"\r  Inicio automatico em %d s   ",remaining/50);
        EFI_INPUT_KEY key;
        int start=remaining==0;
        if(ST->ConIn->ReadKeyStroke(ST->ConIn,&key)==EFI_SUCCESS){
            if(key.ScanCode==SCAN_ESC){out->EnableCursor(out,TRUE);return EFI_SUCCESS;}
            if(key.ScanCode==SCAN_UP||key.ScanCode==SCAN_DOWN||key.UnicodeChar=='1'||
               key.UnicodeChar=='2'||key.UnicodeChar==13)trial=0;
            if(key.ScanCode==SCAN_UP||key.ScanCode==SCAN_DOWN){
                selected=!selected;remaining=-1;redraw=1;continue;
            }
            if(key.UnicodeChar=='1'||key.UnicodeChar=='2'){
                selected=key.UnicodeChar=='2';start=1;
            }
            if(key.UnicodeChar==13)start=1;
        }
        if(!start){
            BS->Stall(20000);
            if(remaining>0)remaining--;
            continue;
        }
        if(!trial&&selected!=saved){
            if(dual_default(device,selected)==selected&&dual_default(device,-1)==selected)saved=selected;
            else{
                Print(L"\r\n  Nao foi possivel salvar a escolha.\r\n");
                BS->Stall(1500000);
            }
        }
        out->ClearScreen(out);out->EnableCursor(out,TRUE);
        SetMem(&dell_session,sizeof dell_session,0);
        __builtin_memcpy(&dell_session.pair,signer,16);
        dell_session.start=__builtin_ia32_rdtsc();
        CopyMem(dell_session.magic,"DS1",3);
        dell_session.os=selected?'O':'P';
        dell_session.phase=trial?'T':'I';
        if(trial)CopyMem(dell_session.id,next.id,16);
        int ready=saved>=0&&dell_write(L"DellBoot",6,&dell_session);
        if(trial&&ready)BS->SetWatchdogTimer(180,0x10002,0,NULL);
        s=trial&&!ready?EFI_DEVICE_ERROR:selected?native():projectos(device);
        if(trial){
            BS->SetWatchdogTimer(0,0,0,NULL);
            trial=0;selected=saved;remaining=0;continue;
        }
        if(!EFI_ERROR(s))return s;
        Print(L"\r\n  Falha ao iniciar (%r). Selecione outro sistema.\r\n",s);
        BS->Stall(2500000);
        remaining=-1;redraw=1;
    }
}
