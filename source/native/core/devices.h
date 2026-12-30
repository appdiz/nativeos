// Core 0 driver bindings. Foreground and suspended callers share the
// same work list. Only the foreground starts topology and audio control.
// A checkpoint is narrower still. It can only borrow idle transport rings.
// The radio owns its RX ring until its entire command sequence finishes.
// No stack or time read is needed when the radio is offline.
static void radio_turn(UINT64 now,int foreground){
    if(!wifi.scanning||radio_busy()||wifi_delay(now,1)||io_busy(&wifi))return;
    if(!task_start(&radio_task,&wifi,wifi_service))
        wifi_drain(now,foreground);
}
static inline UINT64 radio_window(UINT64 now,UINT64 delay){
    return radio_busy()?delay:wifi_delay(now,delay);
}
static inline UINT64 tcp_retry(UINT64 us){
    // A runnable socket with no TX credit cannot make progress by spinning.
    if(tx_blocked&&(!us||us>100))return 100;
    return us;
}
// The suspended caller retains the filesystem, any open host transfer
// and its live stack. Background control must own independent resources.
static int transport_ready(void){
    return transport_step&&!rx_held&&!wireless.held&&!session_ended&&(bar||wireless.active);
}
static unsigned io_dispatching;
// A pending command can borrow TCP processing, never the SSH future.
// Keep the first requested wake across unrelated device interrupts.
static void transport_progress(Engine *e){
    if(wireless.active){
        if(wireless.rx.count||!transport_due||!tick_before(e->now,transport_due))
            transport_due=e->now+ticks_us(transport_step(transport_arg));
        engine_due(e,transport_due);
        return;
    }
    UINT64 irq=ether_irqs;
    if(!transport_due||!tick_before(e->now,transport_due)||irq!=transport_irq||
       (tx_blocked?!(ring->t[wr].flags&OWN):!(ring->r[rd].flags&OWN))){
        transport_irq=irq;
        UINT64 us=tcp_retry(transport_step(transport_arg));
        if(!msi_live&&us>100)us=100;
        UINT64 delay=ticks_us(us);
        transport_due=e->now+delay;
        if(delay<e->delay)e->delay=delay;
    }else engine_due(e,transport_due);
}
static void engine_progress(Engine *e,void *owner,unsigned backlog){
    if(io_dispatching)return;
    io_dispatching=1;
    if(transport_ready())transport_progress(e);
    // An IRQ is shared by all controllers. Sleeping hardware needs no ring
    // walk on unrelated network, timer or storage interrupts.
    static UINT64 seen;
    UINT64 irq=usb_irqs;
    if(xhost_count&&(irq!=seen||backlog||usb_polling)){
        seen=irq;
        usb_progress(owner);
    }
    io_dispatching=0;
}

// NULL wait denotes the ordinary foreground. It samples time only for
// active work. A parked request already supplied its time and delay cap.
static inline void device_advance(Engine *wait,void *owner,unsigned backlog){
    if(wait){
        engine_progress(wait,owner,backlog);
        // An anonymous register wait may itself own the codec.
        if(owner&&!audio_busy()&&ha_active()){
            ha_progress(wait->now);
            wait->delay=ha_delay(wait->now,wait->delay);
        }
    }else if(trial.due)gpu_service();
    if(wifi.scanning&&owner!=&wifi&&(wait||!power_pending))
        radio_turn(wait?wait->now:ticks(),!wait);
    if(io_work){
        Engine local;
        if(!wait)local=(Engine){ticks(),0};
        io_advance(wait?wait:&local);
    }
    if(!wait)return;
    if(owner!=&wifi&&!wifi.deferred)wait->delay=radio_window(wait->now,wait->delay);
    if(repeat_due){
        usb_repeats(wait->now);
        engine_due(wait,repeat_due);
    }
    if(trial.due){
        uint64_t outer=draw_budget;
        draw_budget=0;
        gpu_service();
        draw_budget=outer;
    }
}
// Keep the command wake boundary between streams, after app dispatch.
static inline int device_streams(unsigned was_awake){
    audio_service();
    if(!was_awake&&timers.woke)return 1;
    usb_service();
    return !was_awake&&timers.woke;
}
static UINT64 device_delay(UINT64 now,UINT64 delay,int reserve){
    // A queued device completion keeps the foreground runnable.
    delay=usb_window(now,delay,reserve);
    if(!power_pending){
        delay=audio_delay(now,delay);
        delay=radio_window(now,delay);
        if(quz.ip)delay=remaining(now,delay,quz.next);
    }else if(!power_active)delay=remaining(now,delay,power_deadline);
    return io_work?io_window(now,delay):delay;
}
