// Some BOT targets only implement current page 0. Never infer write
// permission from a failed command, or write-through from a missing page.
static int xprotection(XSlot *s){
    UINT8 a[36]={0};
    for(unsigned k=0;k<2;k++){
        int rc=bot_request(s,0x1a,k?0:0x3f,4,a);
        if(rc<0)return 0;
        if(!rc){if(!bot_sense(s))return 0;continue;}
        s->mode=get32(a);
        if(a[2]&128){s->protection=2;return 1;}
        if(a[0]<3)continue;
        s->protection=1;
        rc=bot_request(s,0x35,0,0,NULL);
        if(rc==1){s->writable=s->cache=1;return 1;}
        if(rc<0||!bot_sense(s))return 0;
        if((s->sense>>16)!=5)return 1;
        // SYNCHRONIZE CACHE rejected as illegal request. Only a complete
        // caching page with an explicit disabled write cache is sufficient.
        rc=bot_request(s,0x1a,8,sizeof a,a);
        if(rc<0)return 0;
        if(!rc)return bot_sense(s);
        unsigned j=4+a[3],end=1+a[0];
        if(!(a[2]&128)&&end<=sizeof a&&j+3<=end&&(a[j]&127)==8&&
           a[j+1]>=1&&j+2+a[j+1]<=end&&!(a[j+2]&4)){
            s->cache=2;s->writable=1;
        }
        return 1;
    }
    return 1;
}
// One readiness attempt per deadline. A slow medium must not monopolize
// the event thread between TEST UNIT READY requests.
static int xcapacity(XSlot *s){
    UINT8 info[36]={0};
    if(!s->probe_tries){
        int inquiry=bot_request(s,0x12,0,sizeof info,info);
        if(inquiry<0||(!inquiry&&!bot_sense(s)))return 0;
    }
    int rc=bot_request(s,0,0,0,NULL);
    if(rc>0)rc=bot_request(s,0x25,0,8,info);
    if(rc>0){
        UINT32 last=get32(info),size=get32(info+4);
        if(last==0xffffffff||!size)return 0;
        s->capacity=((UINT64)last+1)*size;s->sector_size=size;
        return size!=512||xprotection(s);
    }
    if(rc<0||!bot_sense(s)||(s->sense>>8)==0x023a)return 0;
    if(!s->retiring&&++s->probe_tries<8)s->probe_due=ticks()+ticks_for(hz,100,1000);
    return 0;
}
