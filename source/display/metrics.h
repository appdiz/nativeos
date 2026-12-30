#ifndef MENU_METRICS_H
#define MENU_METRICS_H
typedef struct { UINT32 magic,slot,size,crc; } LabUpdate;
#define LAB_UPDATE_MAGIC 0x3155504cu
typedef struct {
    UINT32 magic,frames,fps10,render100,copy100,worst100,late,w,h,video;
    LabUpdate update;
    UINT32 trial;
} MenuMetrics;
typedef struct {
    MenuMetrics metrics;
    UINT8 media[16],wifi[32],console[64];
    UINT32 unlocked;
} PairedBoot;
#define LAB_FPS_MAGIC 0x37465053u
static MenuMetrics perf;
#endif
