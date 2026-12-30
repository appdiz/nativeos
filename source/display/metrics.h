#ifndef MENU_METRICS_H
#define MENU_METRICS_H
typedef struct {
    UINT32 magic,frames,fps10,render100,copy100,worst100,late,w,h,video;
} MenuMetrics;
#define LAB_FPS_MAGIC 0x37465053u
static MenuMetrics perf;
#endif
