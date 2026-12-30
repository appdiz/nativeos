// TCG TPM 2.0 Library, Parts 2 and 3. All integers on the wire are big endian.
// Use transient handles only. Never provision a hierarchy or change PCRs.
#include <stdint.h>
typedef struct {
    uint8_t request[256],reply[2048];
    unsigned n;
    int (*submit)(void *,uint8_t *,unsigned,uint8_t *,unsigned);
    void *ctx;
} WifiTpm;
static unsigned tpm_word(const uint8_t *p){
    return (unsigned)p[0]<<24|(unsigned)p[1]<<16|(unsigned)p[2]<<8|p[3];
}
static void tpm_add(WifiTpm *t,unsigned x,unsigned bytes){
    while(bytes)t->request[t->n++]=x>>(8*--bytes);
}
static void tpm_begin(WifiTpm *t,unsigned cmd,int auth){
    t->n=0;tpm_add(t,0x8001+auth,2);tpm_add(t,0,4);tpm_add(t,cmd,4);
}
static int tpm_send(WifiTpm *t,unsigned min){
    t->request[4]=t->n>>8;t->request[5]=t->n;
    uint8_t *p=t->reply;
    for(unsigned i=0;i<sizeof t->reply;i++)p[i]=0;
    if(!t->submit(t->ctx,t->request,t->n,p,sizeof t->reply))return 0;
    unsigned n=tpm_word(p+2);
    return p[0]==0x80&&p[1]==t->request[1]&&n>=min&&n<=sizeof t->reply&&!tpm_word(p+6);
}
static void tpm_auth(WifiTpm *t,unsigned handle){
    tpm_add(t,9,4);tpm_add(t,handle,4);tpm_add(t,0,2);
    tpm_add(t,0,1);tpm_add(t,0,2);
}
static void tpm_pcrs(WifiTpm *t){
    tpm_add(t,1,4);tpm_add(t,11,2);tpm_add(t,3,1);
    tpm_add(t,0x90,1);tpm_add(t,0,2); // SHA256 PCR 4 (EFI images), 7 (boot policy)
}
static void tpm_release(WifiTpm *t,unsigned handle){
    tpm_begin(t,0x165,0);tpm_add(t,handle,4);tpm_send(t,10);
}
static int wifi_tpm_key(WifiTpm *t,uint8_t out[32]){
    uint8_t *r=t->reply;
    unsigned session=0,object=0,ok=0;
    // Do not try an empty password if owner authorization has been set.
    tpm_begin(t,0x17a,0);tpm_add(t,6,4);tpm_add(t,0x200,4);tpm_add(t,1,4);
    if(!tpm_send(t,27)||tpm_word(r+11)!=6||tpm_word(r+15)!=1||
        tpm_word(r+19)!=0x200||(tpm_word(r+23)&1))return 0;
    tpm_begin(t,0x17e,0);tpm_pcrs(t);
    if(!tpm_send(t,96)||tpm_word(r+14)!=1||tpm_word(r+18)!=0x000b0390||
       r[22]||r[23]||tpm_word(r+24)!=2)return 0;
    for(unsigned k=28;k<=62;k+=34){
        if(r[k]||r[k+1]!=32)return 0;
        unsigned bits=0;
        for(unsigned i=0;i<32;i++)bits|=r[k+2+i];
        if(!bits)return 0;
    }
    tpm_begin(t,0x17b,0);tpm_add(t,32,2);
    if(!tpm_send(t,44)||r[10]||r[11]!=32)return 0;
    tpm_begin(t,0x176,0); // StartAuthSession, unbound policy session
    tpm_add(t,0x40000007,4);tpm_add(t,0x40000007,4);
    tpm_add(t,32,2);
    for(unsigned i=0;i<32;i++)tpm_add(t,r[12+i],1);
    tpm_add(t,0,2);tpm_add(t,1,1);tpm_add(t,16,2);tpm_add(t,11,2);
    if(!tpm_send(t,16)||r[10]!=3)return 0;
    session=tpm_word(r+10);
    tpm_begin(t,0x17f,0);tpm_add(t,session,4);tpm_add(t,0,2);tpm_pcrs(t);
    if(!tpm_send(t,10))goto done;
    tpm_begin(t,0x189,0);tpm_add(t,session,4);
    if(!tpm_send(t,44)||r[10]||r[11]!=32)goto done;
    // CreatePrimary: fixedTPM, fixedParent, sensitiveDataOrigin, noDA, sign.
    // No userWithAuth: HMAC requires the measured boot policy above.
    tpm_begin(t,0x131,1);tpm_add(t,0x40000001,4);tpm_auth(t,0x40000009);
    tpm_add(t,4,2);tpm_add(t,0,4);
    tpm_add(t,80,2);tpm_add(t,8,2);tpm_add(t,11,2);tpm_add(t,0x40432,4);
    tpm_add(t,32,2);
    for(unsigned i=0;i<32;i++)tpm_add(t,r[12+i],1);
    tpm_add(t,5,2);tpm_add(t,11,2);
    tpm_add(t,32,2);
    for(unsigned i=0;i<32;i++)tpm_add(t,r[12+i],1);
    tpm_add(t,0,2);tpm_add(t,0,4);
    if(!tpm_send(t,18)||r[10]!=0x80)goto done;
    object=tpm_word(r+10);
    static const char label[]="optiplex-lab/wifi/wrap/v1";
    tpm_begin(t,0x155,1);tpm_add(t,object,4);tpm_auth(t,session);
    tpm_add(t,sizeof label-1,2);
    for(unsigned i=0;i<sizeof label-1;i++)tpm_add(t,label[i],1);
    tpm_add(t,11,2);
    if(!tpm_send(t,48)||tpm_word(r+10)!=34||r[14]||r[15]!=32)goto done;
    session=0; // continueSession was clear
    for(unsigned i=0;i<32;i++)out[i]=r[16+i];
    ok=1;
done:
    if(object)tpm_release(t,object);
    if(session)tpm_release(t,session);
    return ok;
}
