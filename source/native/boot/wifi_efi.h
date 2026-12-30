#include "wifi_tpm.h"
// EFI_TCG2_PROTOCOL through SubmitCommand (EDK II MdePkg/Include/Protocol/Tcg2Protocol.h).
typedef struct WifiTcg2 WifiTcg2;
struct WifiTcg2 {
    void *get_capability,*get_event_log,*hash_log_extend_event;
    EFI_STATUS (EFIAPI *submit)(WifiTcg2 *,UINT32,UINT8 *,UINT32,UINT8 *);
};
static int wifi_efi_submit(void *ctx,uint8_t *p,unsigned n,uint8_t *r,unsigned cap){
    WifiTcg2 *tcg=ctx;
    return !EFI_ERROR(tcg->submit(tcg,n,p,cap,r));
}
static void wifi_prepare_key(void){
    EFI_GUID guid={0x607f766c,0x7455,0x42be,{0x93,0x0b,0xe4,0xd7,0x6d,0xb2,0x72,0x0f}};
    WifiTcg2 *tcg=NULL;
    if(EFI_ERROR(BS->LocateProtocol(&guid,NULL,(void **)&tcg))||!tcg||!tcg->submit)return;
    WifiTpm t={.submit=wifi_efi_submit,.ctx=tcg};
    machine_ready=wifi_tpm_key(&t,machine_key);
    sta_clear(&t,sizeof t);
}
