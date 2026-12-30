// Exercise only a disposable swtpm socket created by check-tpm.sh.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "boot/wifi_tpm.h"
static int submit(void *ctx,uint8_t *p,unsigned n,uint8_t *r,unsigned cap){
    int s=*(int *)ctx;
    assert(n<=256&&write(s,p,n)==n);
    assert(recv(s,r,10,MSG_WAITALL)==10);
    unsigned size=tpm_word(r+2);
    assert(size>=10&&size<=cap);
    if(size>10)assert(recv(s,r+10,size-10,MSG_WAITALL)==size-10);
    if(tpm_word(r+6))fprintf(stderr,"cmd %x failed: %x\n",tpm_word(p+6),tpm_word(r+6));
    return 1;
}
static void measure(WifiTpm *t,unsigned index){
    tpm_begin(t,0x182,1);tpm_add(t,index,4);tpm_auth(t,0x40000009);
    tpm_add(t,1,4);tpm_add(t,11,2);
    for(unsigned i=0;i<32;i++)tpm_add(t,i,1);
    assert(tpm_send(t,10));
}
int main(void){
    struct sockaddr_un addr={.sun_family=AF_UNIX,.sun_path="sim.sock"};
    int s=socket(AF_UNIX,SOCK_STREAM,0);
    assert(s>=0&&!connect(s,(void *)&addr,sizeof addr));
    WifiTpm t={.submit=submit,.ctx=&s};
    uint8_t a[32],b[32];
    assert(!wifi_tpm_key(&t,a));
    measure(&t,4);measure(&t,7);
    assert(wifi_tpm_key(&t,a)&&wifi_tpm_key(&t,b)&&!memcmp(a,b,32));
    measure(&t,4);
    assert(wifi_tpm_key(&t,b)&&memcmp(a,b,32));
    close(s);
    puts("PASS measured boot key, no key for empty PCRs, changed EFI measurement");
}
