static int painting;
enum { FRAME_BAR=1,FRAME_TRAY,FRAME_ICONS,FRAME_WINDOWS,FRAME_BODY,
       FRAME_OVERLAY,FRAME_DAMAGE,FRAME_PIXELS };
static int frame_item;
static void desktop_present(int result){
    if(result<0){painting=FRAME_PIXELS;return;}
    painting=0;
    panel_valid=result;
#ifdef NATIVE_OUTPUT
    if(panel_valid)gpu_present();
#endif
    if(panel_valid)desk.presents++;else desk.errors++;
}
// Record the next scene in small pieces. A pending frame holds the input
// queue until presentation, and later invalidations stay in desk.dirty.
static void desktop_resume(void){
    frame_work.cursor.wake=DISPLAY_WAKE();
    if(painting==FRAME_PIXELS){
        desktop_present(present_continue(&frame_work,raster_span,live_frames));
        return;
    }
    if(live_frames&&DISPLAY_DUE())return;
    do{
        switch(painting){
        case FRAME_BAR:
            begin_frame();
            viewport=desktop_view;
            desktop_bar();
            painting=FRAME_TRAY;
            break;
        case FRAME_TRAY:
            desktop_tray();
            frame_item=0;
            painting=FRAME_ICONS;
            break;
        case FRAME_ICONS:
            if(frame_item<desktop_entries()){
                desktop_icon(frame_item++);
                break;
            }
            viewport=desktop_view;
            frame_item=0;
            for(int j=APPS-1;j>=0;j--){
                int id=desk.order[j];
                if(shown(id)&&desk.windows[id].full){frame_item=j;break;}
            }
            painting=FRAME_WINDOWS;
            break;
        case FRAME_WINDOWS:
            while(frame_item<APPS&&!shown(desk.order[frame_item]))frame_item++;
            if(frame_item==APPS){painting=FRAME_OVERLAY;break;}
            int id=desk.order[frame_item];
            window_frame(id,desk.windows[id].b,foreground()==id);
            body_row=0;
            painting=FRAME_BODY;
            break;
        case FRAME_BODY:{
            int app=desk.order[frame_item];
            if(!apps[app].body(desk.windows[app].b))return;
            frame_item++;
            painting=FRAME_WINDOWS;
            break;
        }
        case FRAME_OVERLAY:
            draw_popup();power_draw();viewport=(Damage){0};draw_pointer(&panel);
            painting=FRAME_DAMAGE;
            break;
        case FRAME_DAMAGE:
            desktop_present(present_start(&frame_work,!panel_valid,raster_span,live_frames));
            return;
        }
    }while(frame_ready());
}
static void desktop_draw(void){
    if(!desk.showing)return;
    if(painting){desk.dirty=1;return;}
#ifdef NATIVE_OUTPUT
    if(!gpu_begin()){desk.dirty=1;return;}
#endif
    frame_work.cursor=(StripCursor){0};
#ifdef NATIVE_TIMER_H
    sandbox_snapshot();
#endif
#ifdef NATIVE_ELAPSED_HOST_H
    elapsed_snapshot();
#endif
    store_snapshot();
    desk.dirty=0;
#ifdef NATIVE_SAVER_H
    // Let gpu_begin service hotplug even while blank. Switch only between
    // complete frames, and invalidate the scene on both scanout pages.
    if(saver.drawn!=saver.blank){
        saver.drawn=saver.blank;
        surface->initialized=surface->valid=panel_valid=0;
    }
    if(saver.blank){
        if(surface->valid&&panel_valid)return;
        begin_frame();
        emit_op(0,0,screen.width,screen.height,FILL,0,0);
        painting=FRAME_DAMAGE;
        desktop_resume();
        return;
    }
#endif
    painting=FRAME_BAR;
    desktop_resume();
}

// Power messages take ownership of the scene buffers. An I/O completion
// during shutdown must never resume a cursor into the replaced scene.
static inline void desktop_quiesce(void){
    wireless_cancel();
#ifdef NATIVE_OUTPUT
    gpu_shutdown();
#endif
    if(painting==FRAME_PIXELS)panel_valid=0;
    desk.showing=painting=0;
    viewport=(Damage){0};
}

static void desktop_start(void){
    display_reflow();
    Bounds area=desktop_area();
    for(int i=0;i<APPS;i++){
        Bounds b=apps[i].initial;
        b.x=area.x+clamp_value(b.x,1,area.w-b.w-1);
        b.y=area.y+clamp_value(b.y,1,area.h-b.h-1);
        desk.order[i]=i;desk.windows[i].b=b;
    }
    desk.icon=-1;desk.locks=LOCK_NUM;
    desk.last_row=desk.last_win=desk.last_section=desk.next_section=-1;
    desk.wall=surface->base;desk.solid=!desk.wall;
    desk.showing=1;
    apps_start();
    ui_metrics();
}

enum { INPUT_BATCH=8 };
// A suspended UI action can borrow the renderer and return mid-build.
// Discard its unsubmitted commands before another action changes window
// order or geometry. A pixel pass already owns immutable scenes and must finish.
static inline void desktop_reclaim(void){
    if(painting&&painting!=FRAME_PIXELS){
        painting=0;
        viewport=(Damage){0};
        desk.dirty=1;
    }
}
static void dispatch_input(void){
    UiInput e=desk.queue[desk.head];desk.head=(desk.head+1)%INPUT_QUEUE;
    int repaint=1;
    if(e.key)repaint=key_event(e.key,e.mods);
    else mouse_event(e);
    desktop_reclaim();
    if(desk.lost_pointer&&desk.head==desk.tail){
        desk.buttons=panel.buttons;desk.drag=DRAG_NONE;desk.lost_pointer=0;repaint=1;
    }
    if(repaint)desk.dirty=1;
    desk.events++;
}
// No volume refresh, command execution or hardware programming here.
// One frame per batch. Never bypass an event that needs the normal stack.
static inline int desktop_progress(void){
#ifdef NATIVE_OUTPUT
    if(gpu_switching())return 0;
#endif
    if(painting){desktop_resume();return painting;}
    if(desk.head==desk.tail&&!paint_charts&&!about.next)return 0;
    if(!desk.showing||desk.requested||(desk.dispatching&&power_dialog.request))return 0;
    unsigned budget=INPUT_BATCH;
    int repaint=desk.dispatching&&desk.dirty;
    desk.borrowed=1;
    while(desk.head!=desk.tail&&budget&&local_input(desk.queue[desk.head])){
        dispatch_input();
        budget--;
    }
    if(!desk.dispatching)apps_after_input();
    // Retain the caller's invalidation across a partially filled list.
    if(paint_charts||(desk.dirty&&(!repaint||budget!=INPUT_BATCH))){
        paint_charts=0;desktop_draw();
    }
    if(repaint)desk.dirty=1;
    desk.borrowed=0;
    return painting||(!budget&&desk.head!=desk.tail&&local_input(desk.queue[desk.head]));
}
static void desktop_tick(void){
#ifdef NATIVE_OUTPUT
    if(gpu_switching())return;
#endif
    if(painting){
        desktop_resume();
        if(painting)return;
    }
    desk.dispatching=1;
    if(desk.requested){
        int r=desk.requested;desk.requested=0;
        if(!power_dialog.request)nav_request(r);
        desktop_reclaim();
        desk.dirty=1;
    }
    apps_media_changed();
    desktop_reclaim();
    for(unsigned i=0;i<INPUT_BATCH&&desk.head!=desk.tail;i++){
        dispatch_input();
#ifdef NATIVE_OUTPUT
        if(gpu_switching())break;
#endif
    }
    apps_after_input();
    if(sound.listening&&(foreground()!=APP_SETTINGS||desk.section!=SEC_SOUND)){
        sound_action(SOUND_CLOSE,1,0);
        desktop_reclaim();
    }
    if(desk.dirty)desktop_draw();
    desk.dispatching=0;
}
