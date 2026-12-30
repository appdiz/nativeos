#pragma once
// Indices for speed, acceleration, scroll, primary, double click,
// layout, repeat delay, repeat rate and startup Num Lock.
static unsigned char controls[9]={1,0,0,0,1,0,1,1,1};
static const unsigned char control_max[9] __attribute__((unused))={2,1,1,1,2,1,2,2,1};
static const char *control_note __attribute__((unused));
#ifdef LAB_INPUT_STORAGE
static int queue_controls(void);
#endif
