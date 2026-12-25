// FORK PATCH: #34: move the pointer, turn the wheel and press a few keys on Windows (pkg/ui/win/input_win.c).
//
// Matches pkg/ui/win/screen_win.c's Per-Monitor V2 DPI awareness and smallest_scale logical
// desktop coordinate system so input_move(x, y) and input_pointer() align pixel-accurately with
// DisplayShot coordinates across mixed-DPI multi-monitor layouts. Sends wheel and Home/Down/PageDown
// events through Win32 SendInput. Thread-safe via SRWLOCK + InitOnceExecuteOnce.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { INPUT_OK = 0, INPUT_UNSUPPORTED = 3, INPUT_UNAVAILABLE = 4 };
enum { KEY_HOME = 0, KEY_DOWN = 1, KEY_PAGE_DOWN = 2, KEY_COUNT = 3 }; // matches ui.InputKey

#define INPUT_MAX_MONITORS 16u
#define INPUT_MAX_NOTCHES  100

typedef HRESULT (WINAPI *PFN_InGetDpiForMonitor)(HMONITOR, int, UINT *, UINT *);

static INIT_ONCE              g_in_init_once = INIT_ONCE_STATIC_INIT;
static PFN_InGetDpiForMonitor g_in_get_dpi_for_monitor = NULL;
static SRWLOCK                g_in_lock = SRWLOCK_INIT;
static bool                   g_in_open = false;
static char                   g_in_why[200];

static BOOL CALLBACK in_global_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    (void)SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        g_in_get_dpi_for_monitor = (PFN_InGetDpiForMonitor)(void *)GetProcAddress(shcore, "GetDpiForMonitor");
    }
    return TRUE;
}

static void ensure_in_init(void) {
    InitOnceExecuteOnce(&g_in_init_once, in_global_init_cb, NULL, NULL);
}

static double in_monitor_scale(HMONITOR mon) {
    if (mon && g_in_get_dpi_for_monitor) {
        UINT dx = 96u, dy = 96u;
        // MDT_EFFECTIVE_DPI == 0
        if (SUCCEEDED(g_in_get_dpi_for_monitor(mon, 0, &dx, &dy)) && dx >= 48u) {
            return (double)dx / 96.0;
        }
    }
    return 1.0;
}

typedef struct {
    HMONITOR mon[INPUT_MAX_MONITORS];
    RECT     rc[INPUT_MAX_MONITORS];
    double   scale[INPUT_MAX_MONITORS];
    uint32_t n;
} InMonList;

static BOOL CALLBACK in_collect_mon(HMONITOR mon, HDC dc, LPRECT rc, LPARAM lp) {
    (void)dc; (void)rc;
    InMonList *l = (InMonList *)lp;
    if (l->n >= INPUT_MAX_MONITORS) return FALSE;
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return TRUE;
    uint32_t idx = l->n++;
    l->mon[idx] = mon;
    l->rc[idx] = mi.rcMonitor;
    double sc = in_monitor_scale(mon);
    if (!(sc > 0.0)) sc = 1.0;
    l->scale[idx] = sc;
    return TRUE;
}

// Matches screen_win.c's smallest_scale so logical desktop origins align identically.
static double in_smallest_scale(const InMonList *l) {
    double s = l->scale[0];
    for (uint32_t i = 1u; i < l->n; i++) {
        if (l->scale[i] < s) s = l->scale[i];
    }
    return s > 0.0 ? s : 1.0;
}

// ---------------------------------------------------------------------------- Host ABI

uint64_t blood_ui_input_open(void) {
    ensure_in_init();
    AcquireSRWLockExclusive(&g_in_lock);
    g_in_why[0] = '\0';
    g_in_open = true;
    ReleaseSRWLockExclusive(&g_in_lock);
    return (uint64_t)INPUT_OK;
}

void blood_ui_input_close(void) {
    AcquireSRWLockExclusive(&g_in_lock);
    g_in_open = false;
    ReleaseSRWLockExclusive(&g_in_lock);
}

uint64_t blood_ui_input_reason(uint8_t *out, uint64_t out_cap) {
    AcquireSRWLockExclusive(&g_in_lock);
    size_t n = strlen(g_in_why);
    uint64_t copied = 0uLL;
    if (out && n <= out_cap) {
        memcpy(out, g_in_why, n);
        copied = (uint64_t)n;
    }
    ReleaseSRWLockExclusive(&g_in_lock);
    return copied;
}

uint64_t blood_ui_input_keys(void) {
    AcquireSRWLockExclusive(&g_in_lock);
    uint64_t ok = g_in_open ? 1uLL : 0uLL;
    ReleaseSRWLockExclusive(&g_in_lock);
    return ok;
}

uint64_t blood_ui_input_move(double x, double y) {
    if (!isfinite(x) || !isfinite(y) || fabs(x) > 1e6 || fabs(y) > 1e6) return 0uLL;
    ensure_in_init();
    AcquireSRWLockExclusive(&g_in_lock);
    if (!g_in_open) {
        ReleaseSRWLockExclusive(&g_in_lock);
        return 0uLL;
    }

    InMonList list;
    memset(&list, 0, sizeof(list));
    (void)EnumDisplayMonitors(NULL, NULL, in_collect_mon, (LPARAM)&list);
    uint64_t ok = 0uLL;
    if (list.n > 0u) {
        double min_scale = in_smallest_scale(&list);
        for (uint32_t i = 0u; i < list.n; i++) {
            double sc = list.scale[i];
            double ox = (double)llround((double)list.rc[i].left / min_scale);
            double oy = (double)llround((double)list.rc[i].top / min_scale);
            double w_pt = (double)((int64_t)list.rc[i].right - (int64_t)list.rc[i].left) / sc;
            double h_pt = (double)((int64_t)list.rc[i].bottom - (int64_t)list.rc[i].top) / sc;
            if (x >= ox && y >= oy && x < ox + w_pt && y < oy + h_pt) {
                long long px = (long long)list.rc[i].left + llround((x - ox) * sc);
                long long py = (long long)list.rc[i].top + llround((y - oy) * sc);
                if (px < (long long)list.rc[i].left) px = (long long)list.rc[i].left;
                if (px >= (long long)list.rc[i].right) px = (long long)list.rc[i].right - 1LL;
                if (py < (long long)list.rc[i].top) py = (long long)list.rc[i].top;
                if (py >= (long long)list.rc[i].bottom) py = (long long)list.rc[i].bottom - 1LL;
                ok = SetCursorPos((int)px, (int)py) ? 1uLL : 0uLL;
                break;
            }
        }
    }

    ReleaseSRWLockExclusive(&g_in_lock);
    return ok;
}

uint64_t blood_ui_input_wheel(int64_t notches) {
    if (notches == 0 || notches > INPUT_MAX_NOTCHES || notches < -INPUT_MAX_NOTCHES) return 0uLL;
    AcquireSRWLockExclusive(&g_in_lock);
    if (!g_in_open) {
        ReleaseSRWLockExclusive(&g_in_lock);
        return 0uLL;
    }

    // Positive notches scroll down in ui.input_wheel; Windows MOUSEEVENTF_WHEEL uses negative delta for down.
    INPUT ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = INPUT_MOUSE;
    ev.mi.dwFlags = MOUSEEVENTF_WHEEL;
    ev.mi.mouseData = (DWORD)(int32_t)(-notches * (int64_t)WHEEL_DELTA);
    UINT sent = SendInput(1u, &ev, (int)sizeof(INPUT));

    ReleaseSRWLockExclusive(&g_in_lock);
    return sent == 1u ? 1uLL : 0uLL;
}

uint64_t blood_ui_input_key(uint64_t key) {
    if (key >= KEY_COUNT) return 0uLL;
    AcquireSRWLockExclusive(&g_in_lock);
    if (!g_in_open) {
        ReleaseSRWLockExclusive(&g_in_lock);
        return 0uLL;
    }

    static const WORD k_vk[KEY_COUNT] = { VK_HOME, VK_DOWN, VK_NEXT };
    WORD vk = k_vk[key];
    WORD sc = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);

    INPUT ev[2];
    memset(ev, 0, sizeof(ev));
    ev[0].type = INPUT_KEYBOARD;
    ev[0].ki.wVk = vk;
    ev[0].ki.wScan = sc;
    ev[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    ev[1].type = INPUT_KEYBOARD;
    ev[1].ki.wVk = vk;
    ev[1].ki.wScan = sc;
    ev[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    UINT sent = SendInput(2u, ev, (int)sizeof(INPUT));

    ReleaseSRWLockExclusive(&g_in_lock);
    return sent == 2u ? 1uLL : 0uLL;
}

uint64_t blood_ui_input_pointer(double *out, uint64_t out_cap) {
    if (!out || out_cap < 2uLL) return 0uLL;
    ensure_in_init();
    AcquireSRWLockExclusive(&g_in_lock);
    if (!g_in_open) {
        ReleaseSRWLockExclusive(&g_in_lock);
        return 0uLL;
    }

    uint64_t ok = 0uLL;
    POINT pt;
    if (GetCursorPos(&pt)) {
        InMonList list;
        memset(&list, 0, sizeof(list));
        (void)EnumDisplayMonitors(NULL, NULL, in_collect_mon, (LPARAM)&list);
        if (list.n > 0u) {
            uint32_t found = list.n;
            for (uint32_t i = 0u; i < list.n; i++) {
                if (pt.x >= list.rc[i].left && pt.x < list.rc[i].right &&
                    pt.y >= list.rc[i].top && pt.y < list.rc[i].bottom) {
                    found = i;
                    break;
                }
            }
            if (found == list.n) {
                HMONITOR home = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
                for (uint32_t i = 0u; i < list.n; i++) {
                    if (list.mon[i] == home) {
                        found = i;
                        break;
                    }
                }
            }
            if (found < list.n) {
                double min_scale = in_smallest_scale(&list);
                double sc = list.scale[found];
                out[0] = (double)llround((double)list.rc[found].left / min_scale) + (double)(pt.x - list.rc[found].left) / sc;
                out[1] = (double)llround((double)list.rc[found].top / min_scale) + (double)(pt.y - list.rc[found].top) / sc;
                ok = 1uLL;
            }
        }
    }

    ReleaseSRWLockExclusive(&g_in_lock);
    return ok;
}
