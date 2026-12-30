// Patched in RAM before signing a single trial. Only ciphertext reaches disk.
static const volatile UINT8 enroll_packet[233]="OptiPlex-Enroll-v1";
extern void enroll_public(const UINT8 *,const UINT8 *,const UINT8 *,UINT8 *);
extern int enroll_open(const UINT8 *,const UINT8 *,UINT8 *,UINT8 *);
static int enrollment_mode(void){
    return paired_usb&&machine_ready&&perf.trial&&dell_session.phase=='T'?enroll_packet[31]:0;
}
static int enroll_offer(UINT8 *out){
    if(enrollment_mode()!=1||profile_state!='N')return 0;
    int irq=firmware_enter();
    EFI_STATUS rc=RT->SetVariable(L"LabTicket",&dell_guid,7,16,dell_session.id);
    firmware_leave(irq);
    if(rc)return 0;
    enroll_public(machine_key,dell_session.id,console_keys,out);
    return 1;
}
static int enroll_join(void){
    if(enrollment_mode()!=2||profile_state!='N')return 0;
    UINT8 ticket[16],packet[201],record[153]={0},payload[65]={0};
    for(unsigned i=0;i<201;i++)packet[i]=enroll_packet[32+i];
    UINTN n=16;UINT32 a=0;
    int irq=firmware_enter();
    int ok=!RT->GetVariable(L"LabTicket",&dell_guid,&a,&n,ticket)&&a==7&&n==16&&
        eq(ticket,packet,16)&&!RT->SetVariable(L"LabTicket",&dell_guid,0,0,NULL);
    firmware_leave(irq);
    if(!ok||!enroll_open(machine_key,packet,record,payload)){profile_state='X';return 0;}
    payload[32]=0;
    ok=lab_wifi_join(payload,str_count((char *)payload),payload+33);
    sta_clear(payload,sizeof payload);
    if(ok)cp(pending_profile,record,153);
    else profile_state='F';
    return ok;
}
