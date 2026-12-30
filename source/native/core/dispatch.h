#include "devices.h"
#include "clients.h"
// Check the same admission rule before dispatch and before sleeping.
// An alarm can fire while a driver borrows the stack. Retain its ready bit
// until the outer foreground is clear of both I/O ownership and deadlines.
static inline int app_ready(void){return elapsed.ready||sandbox_ready();}
static inline int app_can_run(UINT64 now){
    return !executing&&!io_granted&&!pending_io&&
        !desk.borrowed&&!timers.dispatching&&!timers.woke&&
        (!timers.head||(INT64)(timers.head->due-now)>(INT64)turn_budget);
}
// Driver bindings for the boot CPU.
static int engine_dispatch(void){
    // A wake-only timer has no callback to rearm it. Give its owner
    // this turn before starting a frame. Idle may be skipped on RX,
    // so only a fresh wake can defer service, never the wake latch.
    unsigned was_awake=timers.woke;
    int dispatched=timer_dispatch(ticks());
    if(dispatched==TIMER_WOKE)return 1;
    if(dell_limit&&ticks()>=dell_limit&&!power_pending){
        // One bounded record per failed paired trial, consumed by ProjectOS.
        static int recorded;
        if(!recorded&&paired_usb&&perf.trial&&RT&&RT->SetVariable){
            recorded=1;
            UINT8 record[192]={0};
            Report report={record,0,sizeof record-3};
            radio_report(&report,1);
            if(report.n>=60&&enroll_offer(record+61)){
                record[59]=' ';record[60]='K';report.n=189;
            }
            if(report.n==report.cap){record[report.n++]=13;record[report.n]=10;}
            int irq=firmware_enter();
            RT->SetVariable(L"DellRadio",&dell_guid,7,sizeof record,record);
            firmware_leave(irq);
        }
        lab_reboot();
    }
    ps2_poll();
    quz_service();wireless_progress();profile_commit();
    device_advance(NULL,NULL,0);
    if(!was_awake&&timers.woke)return 1;
    if(!power_active&&(pending_settings.due||power_pending)){
        int saving=settings_dispatch();
        if(saving&&power_pending)return 0;
    }
    if(power_pending){power_service();return 0;}
    if(app_ready()&&app_can_run(ticks())){
        // Alternate when both hosts have work. Never run two app events
        // on a single foreground turn, even after a burst of key presses.
        static unsigned last_local;
        if(sandbox_ready()&&(!elapsed.ready||!last_local)){
            sandbox_dispatch();last_local=1;
        }else{
            elapsed_dispatch();last_local=0;
        }
        if(timers.head&&!tick_before(ticks(),timers.head->due)){
            if(timers.head==&command_wake)return 1;
            if(!dispatched){
                dispatched=timer_dispatch(ticks());
                if(dispatched==TIMER_WOKE)return 1;
            }
        }
    }
    if(device_streams(was_awake))return 1;
    if(refresh_status){
        refresh_status=paint_charts=0;
        ui_update();
        desk.dirty=1;
        if(!was_awake&&timers.woke)return 1;
    }else if(paint_charts){
        paint_charts=0;
        desk.dirty=1;
    }
    if(!gpu_switching())desktop_service();
    if(!was_awake&&timers.woke)return 1;
    // A callback may have become due ahead of the waiting command during
    // a device turn. Keep the limit of one callback batch per dispatch.
    if(!timers.head)return 0;
    UINT64 now=ticks();
    if(tick_before(now,timers.head->due))return 0;
    if(timers.head==&command_wake)return 1;
    return !dispatched&&timer_dispatch(now)==TIMER_WOKE;
}
static UINT64 engine_delay(UINT64 now,UINT64 until,UINT64 lease_due){
    if(timers.woke){timers.woke=0;return 0;}
    // The final timer batch may have advanced a flip or woken link training
    // after this turn's display service. Only runnable work prevents idle.
    if(power_runnable()||remote_call.ready||trial.due||
       (!power_active&&pending_settings.due&&!desktop_job.run))return 0;
    if(!power_pending){
        if(painting||refresh_status||paint_charts||(app_ready()&&app_can_run(now)))return 0;
        if(web_state==WEB_PENDING||(web_state==WEB_READY&&!desktop_job.run&&!store_busy&&ws_idle()))return 0;
        if(!desktop_job.run&&!gpu_switching()&&
           (desk.head!=desk.tail||(desk.dirty&&desk.showing&&!gpu.pending)))return 0;
    }
    Engine e={now,timer_delay(now,hz)};
    engine_due(&e,until);
    engine_due(&e,lease_due);
    return device_delay(now,e.delay,0);
}
// All core 0 waits, including suspended I/O, use the same IRQ path.
static void engine_idle(UINT64 start,UINT64 delay,int network){
    if(ps2.active)delay=remaining(start,delay,ps2.next);
    if(dell_limit)delay=remaining(start,delay,dell_limit);
    if(!delay)return;
    if(network&&!wireless.active){
        delay=ether_delay(start,delay);
        // A latched status bit may need acknowledgement even when the last
        // RX descriptor has already returned to hardware.
        if(!delay){transport_due=0;return;}
    }
    if(!clock_ready){
        // The delivery probe itself cannot rely on an interrupt.
        __asm__ volatile("pause");
        probe_waits++;
        return;
    }
    UINT64 elapsed=clock_wait(start,delay);
    if(elapsed){idle_ticks+=elapsed;wait_ticks+=elapsed;idle_waits++;}
}
static void engine_wait(UINT64 until,int network){
    UINT64 now=ticks();
    engine_idle(now,engine_delay(now,until,0),network);
}
// Admit ordinary work only if a whole turn fits. A device interrupt may
// wake us early. Never extend the first deadline across such a wake.
static UINT64 deferred_until,tcp_due;
static int defer_turn(void){
    if(!timers.head||!turn_budget||timers.woke||rx_held||session_ended)return 0;
    UINT64 now=ticks(),due=timers.head->due,left=due-now;
    if(!left||left>turn_budget)return 0;
    if(deferred_until&&tick_before(deferred_until,due))return 0;
    if(remaining(now,left,lease_due)<left||remaining(now,left,tcp_due)<left||
       device_delay(now,left,1)<left)return 0;
    deferred_until=due;
    // One active wait, interruptible by any device. No PCIe register access here.
    engine_idle(now,left,0);
    return 1;
}
// -1 retries the executor, 1 resumes a timer owner and 2 services only
// the transport until the power task releases ownership.
int lab_service(int resume){
    if(resume&&defer_turn())return -1;
    // Only the owner that can defer a packet may yield a frame early.
    draw_budget=resume?turn_budget:0;
    int wake=engine_dispatch();
    draw_budget=0;
    // Keep the transport running but fence new SSH work while devices close.
    if(power_active)return 2;
    if(resume&&!wake&&defer_turn())return -1;
    deferred_until=tcp_due=0;
    if(!wake||!resume)return 0;
    timers.woke=0;
    return 1;
}
void lab_wait(uint64_t tcp_us){
    tcp_us=tcp_retry(tcp_us);
    if(!tcp_us||(wireless.active&&wireless.rx.count&&wireless.tx.count<WLAN_QUEUE))return;
    UINT64 now=ticks(),tcp=now+ticks_us(tcp_us<1000000?tcp_us:1000000);
    tcp_due=tcp;
    UINT64 delay=engine_delay(now,tcp,lease_due);
    engine_idle(now,delay,1);
}
uint32_t lab_irqs(uint64_t *v){
    v[0]=clock_ready?(tsc_mode?2:1):0;v[1]=hz;v[2]=clock_irqs;
    for(unsigned i=0;i<3;i++)v[3+i]=speed_ready?speed_pages[i][AP_TIMER_COUNT/4]:0;
    v[6]=ether_irqs;v[7]=other_irqs;v[8]=irq_stage;
    v[9]=idle_waits;v[10]=idle_ticks/(hz/1000);v[11]=probe_waits;v[12]=usb_irqs;
    v[13]=clock_ready&&interrupts_enabled();v[14]=foreground_irqs;
    v[15]=timers.fired;v[16]=timers.last_late;v[17]=timers.worst_late;v[18]=worker_irqs;
    // Resolve only for a report. No addresses or timer references cross the ABI.
    if(!worst_callback)return 0;
    if(worst_callback==sample_load)return 1;
    if(worst_callback==sample_status)return 2;
    if(worst_callback==io_test_alarm)return 3;
    return 4;
}

#include "reactor.h"

// Benchmarks do not hold any storage or device locks. Service the
// desktop too, outside timed work. Limit redraw checks to once per ms.
static void benchmark_turn(void){
    if(executing){task_yield(NULL);return;}
    static UINT64 next;
    UINT64 now=ticks();
    if(next&&tick_before(now,next)){
        if(timers.head)timer_dispatch(now);
        return;
    }
    next=now+ticks_ms(1);
    Engine e={now,0};
    engine_progress(&e,NULL,usb_more);
    engine_dispatch();
}
