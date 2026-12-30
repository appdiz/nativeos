// Driver-owned records. An owner is the resource with exclusive completion
// rights (for instance a controller ring), not the calling application.
// Link only live records. Each step must return before the list can change.
typedef struct IoWork {
    struct IoWork *next;
    IoStep step;
    void *ctx,*owner;
    UINT64 due;
    int result;
} IoWork;
static IoWork *io_work;
static IoWork *io_incoming;
static void *io_granted;
static int io_in_task,io_again;
// Test before a doorbell or destructive probe. A running task may use
// its own ring and any unclaimed resource. Only a resumable task can
// coordinate child work. A raw step remains restricted to its own ring.
static __attribute__((noinline)) int io_conflict(void *owner){
    if(pending_io&&pending_io->owner==owner)return 1;
    if(io_granted&&(!io_in_task||owner==io_granted))return owner!=io_granted;
    for(IoWork *p=io_work;p;p=p->next)if(p->owner==owner)return 1;
    for(IoWork *p=io_incoming;p;p=p->next)if(p->owner==owner)return 1;
    return 0;
}
static inline int io_busy(void *owner){
    // Keep the list walk out of the common single-caller path.
    if(!owner||!((uintptr_t)io_work|(uintptr_t)pending_io))return 0;
    return io_conflict(owner);
}
static int io_submit(IoWork *w,IoStep step,void *ctx,void *owner){
    if(!owner||!step||(io_granted&&!io_in_task)||(pending_io&&pending_io->owner==owner))return 0;
    for(IoWork *p=io_work;p;p=p->next)
        if(p==w||p->owner==owner)return 0;
    IoWork **queue=io_granted?&io_incoming:&io_work;
    if(io_granted)for(IoWork *p=io_incoming;p;p=p->next)
        if(p==w||p->owner==owner)return 0;
    *w=(IoWork){*queue,step,ctx,owner,0,IO_PENDING};
    *queue=w;
    return 1;
}
// A due value of zero means newly submitted. The owner has not supplied
// a deadline yet. Never inherit a different device's short retry interval.
static inline UINT64 io_window(UINT64 now,UINT64 delay){
    if(io_again)return 0;
    for(IoWork *w=io_work;w&&delay;w=w->next)
        delay=w->due?remaining(now,delay,w->due):0;
    return delay;
}
static void io_advance(Engine *e){
    io_again=0;
    IoWork **at=&io_work;
    int finished=0;
    while(*at){
        IoWork *w=*at;
        Engine turn={e->now,INT64_MAX};
        io_granted=w->owner;
        int rc=w->step(w->ctx,&turn);
        io_granted=NULL;
        if(rc){
            *at=w->next;
            w->next=NULL;
            w->result=rc;
            finished=1;
        }else{
            w->due=turn.now+turn.delay;
            if(turn.delay<e->delay)e->delay=turn.delay;
            at=&w->next;
        }
    }
    // Another owner (including the parked foreground) may have checked
    // this result earlier in the pass. Recheck once before any idle wait.
    while(io_incoming){
        IoWork *p=io_incoming;
        io_incoming=p->next;
        p->next=io_work;
        io_work=p;
        io_again=1;
    }
    if(finished||io_again){
        e->delay=0;
        if(io_work)io_work->due=0;
    }
}
