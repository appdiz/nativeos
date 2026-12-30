// Fixed destinations only. No paths or plaintext credentials in NVRAM.
typedef struct {UINT8 media[16],bytes[153];UINT32 checksum;} Deferred;
static UINT8 paired_media[16];
static unsigned probe_result;
static char profile_state='?';
static UINT32 deferred_sum(const Deferred *d){
    UINT32 h=2166136261u;
    const UINT8 *p=(const UINT8 *)d;
    for(unsigned i=0;i<169;i++)h=(h^p[i])*16777619u;
    return h;
}
static int defer_file(CHAR16 *key,const UINT8 *data,unsigned n){
    if(!paired_usb||!RT||!RT->SetVariable||n>153)return 0;
    Deferred d={0};
    cp(d.media,paired_media,16);cp(d.bytes,data,n);d.checksum=deferred_sum(&d);
    int irq=firmware_enter();
    EFI_STATUS rc=RT->SetVariable(key,&dell_guid,7,sizeof d,&d);
    firmware_leave(irq);
    return rc==EFI_SUCCESS;
}
static int queue_controls(void){return defer_file(L"LabInput",controls,sizeof controls);}
static int deferred_read(CHAR16 *key,Deferred *d){
    UINTN n=sizeof *d;UINT32 flags=0;
    return RT&&RT->GetVariable&&!RT->GetVariable(key,&dell_guid,&flags,&n,d)&&
        flags==7&&n==sizeof *d&&eq(d->media,paired_media,16)&&d->checksum==deferred_sum(d);
}
static int read_exact(EFI_FILE_HANDLE root,CHAR16 *path,void *data,UINTN size){
    UINT8 *p=data;UINTN n=0;
    return boot_read_file(root,path,&p,size,size,&n);
}
static int disk_save(EFI_FILE_HANDLE root,CHAR16 *path,void *data,UINTN size){
    EFI_FILE_HANDLE f=NULL;
    UINT8 check[sizeof(Deferred)];
    if(size>sizeof check)return 0;
    UINTN n=size;
    if(root->Open(root,&f,path,EFI_FILE_MODE_CREATE|EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE,0))return 0;
    int ok=!f->Write(f,&n,data)&&n==size&&!f->Flush(f);
    return !f->Close(f)&&ok&&read_exact(root,path,check,size)==1&&eq(check,data,size);
}
static int input_valid(Deferred *d){
    if(!eq(d->media,paired_media,16)||d->checksum!=deferred_sum(d))return 0;
    for(unsigned i=0;i<9;i++)if(d->bytes[i]>control_max[i])return 0;
    return 1;
}
// Bind promotion to a second signed trial, never to an ordinary reboot.
typedef struct {LabUpdate prior,candidate;UINT8 next[16];} LiveRequest;
static LabUpdate prior_live;
static int valid_marker(const LabUpdate *u){
    return u->magic==LAB_UPDATE_MAGIC&&(u->slot==1||u->slot==2)&&u->size>=512&&u->size<=4194304;
}
int lab_live(const UINT8 *next){
    if(!perf.trial||dell_session.phase!='T'||!dell_limit||ticks()>=dell_limit||
       !valid_marker(&prior_live)||!valid_marker(&perf.update)||prior_live.slot==perf.update.slot||
       eq(next,dell_session.id,16))return 0;
    LiveRequest request={prior_live,perf.update,{0}};
    cp(request.next,next,16);
    return defer_file(L"LabLive",(const UINT8 *)&request,sizeof request);
}
static void live_boot(EFI_FILE_HANDLE root){
    CHAR16 *path=L"\\EFI\\OptiPlexLab\\Live.bin";
    LabUpdate old;
    Deferred d;
    DellBoot boot;
    if(read_exact(root,path,&old,sizeof old)!=1||!valid_marker(&old))return;
    prior_live=old;
    if(!deferred_read(L"LabLive",&d)||!dell_read(L"DellBoot",6,&boot)||
       boot.phase!='T'||boot.os!='O')return;
    LiveRequest request;
    cp((UINT8 *)&request,d.bytes,sizeof request);
    if(!eq(boot.id,request.next,16)||!valid_marker(&perf.update)||old.slot==perf.update.slot||
       !eq((UINT8 *)&old,(UINT8 *)&request.prior,sizeof old)||
       !eq((UINT8 *)&perf.update,(UINT8 *)&request.candidate,sizeof old))return;
    if(RT->SetVariable(L"LabLive",&dell_guid,0,0,NULL))return;
    if(!disk_save(root,path,&perf.update,sizeof old))disk_save(root,path,&old,sizeof old);
}
static void deferred_boot(EFI_HANDLE device,const UINT8 *id){
    EFI_FILE_HANDLE root=LibOpenRoot(device);
    if(!root)return;
    UINT8 verify[16];
    if(read_exact(root,L"\\EFI\\OptiPlexLab\\Lab.id",verify,16)!=1||!eq(verify,id,16)){
        root->Close(root);return;
    }
    cp(paired_media,id,16);
    Deferred d={0},bank[2]={0};
    CHAR16 *files[]={L"\\workspace\\input-a.bin",L"\\workspace\\input-b.bin"};
    int latest=-1,state[2];
    for(int i=0;i<2;i++){
        state[i]=read_exact(root,files[i],bank+i,sizeof d);
        if(state[i]==1&&input_valid(bank+i)&&(latest<0||
           (UINT8)(bank[i].bytes[9]-bank[latest].bytes[9])==1))latest=i;
    }
    if(latest>=0)cp(controls,bank[latest].bytes,9);
    if(deferred_read(L"LabInput",&d)&&input_valid(&d)){
        if(latest>=0&&eq(controls,d.bytes,9)){
            RT->SetVariable(L"LabInput",&dell_guid,0,0,NULL);
        }else{
        int target=latest==0?1:0;
        d.bytes[9]=latest<0?1:bank[latest].bytes[9]+1;d.checksum=deferred_sum(&d);
        if((!state[target]||(state[target]==1&&input_valid(bank+target)))&&disk_save(root,files[target],&d,sizeof d)){
            cp(controls,d.bytes,9);
            RT->SetVariable(L"LabInput",&dell_guid,0,0,NULL);
        }else control_note="Save pending / USB error";
        }
    }
    UINT8 profile[153];
    CHAR16 *path=L"\\workspace\\wifi.wpf";
    int have=read_exact(root,path,profile,sizeof profile);
    profile_state=have==0?'N':have==BOOT_IO?'E':have!=1||!eq(profile,(const UINT8*)"WPF1",4)?'I':'P';
    if(deferred_read(L"LabWifi",&d)&&eq(d.bytes,(const UINT8*)"WPF1",4)){
        if((!have&&disk_save(root,path,d.bytes,153))||(have==1&&eq(profile,d.bytes,153))){
            RT->SetVariable(L"LabWifi",&dell_guid,0,0,NULL);profile_state='P';
        }
    }
    if(perf.trial){
        live_boot(root);
        CHAR16 *probe=L"\\workspace\\lab-probe.bin";
        int old=read_exact(root,probe,&d,sizeof d);
        if(!old||(old==1&&input_valid(&d)&&eq(d.bytes+10,(const UINT8*)"TEST",4))){
            int prior=old==1;
            int same=prior&&eq(d.bytes+14,(const UINT8 *)&perf.update.crc,4);
            zero((UINT8 *)&d,sizeof d);cp(d.media,id,16);cp(d.bytes+10,(const UINT8*)"TEST",4);
            cp(d.bytes+14,(const UINT8 *)&perf.update.crc,4);
            d.checksum=deferred_sum(&d);
            if(same)probe_result=3;
            else if(disk_save(root,probe,&d,sizeof d))probe_result=1+prior;
        }
    }
    root->Close(root);
}
