// Composition order for the firmware and the host fixtures.
#include "platform/profile.h"
#include "../../input_prefs.h"
#ifdef NATIVE_PORTABLE
extern int portable_live(void);
enum { UI_FREQ_CONTROL=0 };
#else
enum { UI_FREQ_CONTROL=1 };
#endif
// Favor size when composing the UI. Pixel processing and hardware drivers
// are outside this scope and retain the build's speed optimizations.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize ("Os")
#endif
#include "../adapters/displays.h"
#include "state.h"
#include "../../apps/sandbox.h"
#ifdef NATIVE_ELAPSED_PINS_H
#include "../../apps/elapsed.h"
#endif
// One frame owns the command list. Save just the next row on an IRQ or
// deadline and resume the same window before accepting new input.
static FrameWork frame_work;
static int live_frames,body_row;
static inline int frame_ready(void){
    return !live_frames||(DISPLAY_WAKE()==frame_work.cursor.wake&&!DISPLAY_DUE());
}
static int body_pause(int next){
    if(frame_ready())return 0;
    body_row=next;
    return 1;
}
#include "../input/events.h"
#include "../input/text.h"
#include "../controls/layout.h"
#include "../controls/draw.h"
#include "../controls/edit.h"
#include "../controls/scroll.h"
#include "../controls/tree.h"
#include "../controls/menubar.h"
#include "../apps/files/browser.h"
#include "../controls/navigation.h"
#include "../windows/view.h"
#include "../apps/files/view.h"
#include "../apps/notepad/editor.h"
#include "../apps/notepad/menus.h"
#include "../apps/console/console.h"
#include "../apps/monitor/monitor.h"
#include "../apps/settings/about.h"
#include "../adapters/inventory.h"
#include "../apps/settings/displays.h"
#include "../apps/settings/devices.h"
#include "../apps/settings/actions.h"
#include "../apps/settings/view.h"
#include "../apps/window_menus.h"
#include "../apps/elapsed.h"
#include "../apps/sandbox.h"
#include "../apps/store.h"
#include "../apps/apps.h"
#include "../windows/frame.h"
#include "../windows/manager.h"
#include "../windows/navigation.h"
#include "background.h"
#include "power.h"
#include "menu.h"
#include "../input/keyboard.h"
#include "../input/mouse.h"
#include "../input/progress.h"
#include "shell.h"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
