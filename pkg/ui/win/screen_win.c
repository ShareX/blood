// FORK PATCH: #23: read every display into memory on Windows (pkg/ui/win/screen_win.c).
//
// Uses Per-Monitor V2 DPI awareness and GDI BitBlt (SRCCOPY | CAPTUREBLT) into a top-down 32-bit
// DIB section per monitor, enumerated via EnumDisplayMonitors in the same order as shell_win.c's
// win_list_displays so DisplayShot index `i` always matches Window.open_cover(i). Pictures stay
// in memory and are wiped with SecureZeroMemory before being freed.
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
#include <dwmapi.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Matches `ScreenInfo` in pkg/ui/window/screen.blood.
typedef struct {
    int32_t  origin_x, origin_y;
    double   width_pt, height_pt, scale;
    uint32_t pixel_w, pixel_h;
} UiScreenInfo;

enum {
    SCREEN_OK = 0,
    SCREEN_CANCELLED = 1,
    SCREEN_DENIED = 2,
    SCREEN_UNSUPPORTED = 3,
    SCREEN_UNAVAILABLE = 4
};

#define SCREEN_MAX     16u
#define SCREEN_MAX_DIM 16384u

typedef struct {
    UiScreenInfo info;
    char         name[64];
    uint8_t     *rgba;
} WinShot;

typedef HRESULT (WINAPI *PFN_ScreenGetDpiForMonitor)(HMONITOR, int, UINT *, UINT *);

static INIT_ONCE                  g_scr_init_once = INIT_ONCE_STATIC_INIT;
static PFN_ScreenGetDpiForMonitor g_scr_get_dpi_for_monitor = NULL;

static _Thread_local WinShot  g_shot[SCREEN_MAX];
static _Thread_local uint32_t g_shot_n;
static _Thread_local char     g_reason[200];
static _Thread_local bool     g_only;
static _Thread_local int32_t  g_only_x, g_only_y;
static _Thread_local bool     g_pointer;

static BOOL CALLBACK scr_global_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    (void)SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        g_scr_get_dpi_for_monitor = (PFN_ScreenGetDpiForMonitor)(void *)GetProcAddress(shcore, "GetDpiForMonitor");
    }
    return TRUE;
}

static void ensure_scr_init(void) {
    InitOnceExecuteOnce(&g_scr_init_once, scr_global_init_cb, NULL, NULL);
}

static double scr_monitor_scale(HMONITOR mon) {
    if (mon && g_scr_get_dpi_for_monitor) {
        UINT dx = 96u, dy = 96u;
        // MDT_EFFECTIVE_DPI == 0
        if (SUCCEEDED(g_scr_get_dpi_for_monitor(mon, 0, &dx, &dy)) && dx >= 48u) {
            return (double)dx / 96.0;
        }
    }
    return 1.0;
}

static void shots_free(void) {
    for (uint32_t i = 0u; i < SCREEN_MAX; i++) {
        if (g_shot[i].rgba) {
            size_t n = (size_t)g_shot[i].info.pixel_w * (size_t)g_shot[i].info.pixel_h * 4u;
            SecureZeroMemory(g_shot[i].rgba, n);
            free(g_shot[i].rgba);
        }
        memset(&g_shot[i], 0, sizeof(g_shot[i]));
    }
    g_shot_n = 0u;
}

static int unavailable(const char *why) {
    snprintf(g_reason, sizeof(g_reason), "%s", why);
    return SCREEN_UNAVAILABLE;
}

static bool wanted(int32_t ox, int32_t oy, double w_pt, double h_pt) {
    if (!g_only) return true;
    double px = (double)g_only_x;
    double py = (double)g_only_y;
    return px >= (double)ox && py >= (double)oy &&
           px < (double)ox + w_pt && py < (double)oy + h_pt;
}

typedef struct {
    HMONITOR mon[SCREEN_MAX];
    RECT     rc[SCREEN_MAX];
    double   scale[SCREEN_MAX];
    char     name[SCREEN_MAX][64];
    uint32_t n;
} MonList;

static BOOL CALLBACK collect_mon(HMONITOR mon, HDC dc, LPRECT rc, LPARAM lp) {
    (void)dc; (void)rc;
    MonList *l = (MonList *)lp;
    if (l->n >= SCREEN_MAX) return FALSE;
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, (MONITORINFO *)&mi)) return TRUE;
    uint32_t idx = l->n++;
    l->mon[idx] = mon;
    l->rc[idx] = mi.rcMonitor;
    double sc = scr_monitor_scale(mon);
    if (!(sc > 0.0)) sc = 1.0;
    l->scale[idx] = sc;
    const wchar_t *wname = mi.szDevice;
    if (wcsncmp(wname, L"\\\\.\\", 4u) == 0) wname += 4;
    int len = WideCharToMultiByte(CP_UTF8, 0, wname, -1, l->name[idx], (int)sizeof(l->name[idx]), NULL, NULL);
    if (len <= 1) snprintf(l->name[idx], sizeof(l->name[idx]), "DISPLAY%u", idx + 1u);
    return TRUE;
}

static void paint_cursor_on_dc(HDC mem_dc, RECT mon_rc) {
    CURSORINFO ci;
    memset(&ci, 0, sizeof(ci));
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || (ci.flags & CURSOR_SHOWING) == 0u || !ci.hCursor) return;
    if (ci.ptScreenPos.x < mon_rc.left - 256 || ci.ptScreenPos.x > mon_rc.right + 256 ||
        ci.ptScreenPos.y < mon_rc.top - 256 || ci.ptScreenPos.y > mon_rc.bottom + 256) return;
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    int hx = 0, hy = 0;
    if (GetIconInfo(ci.hCursor, &ii)) {
        hx = (int)ii.xHotspot;
        hy = (int)ii.yHotspot;
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
    }
    int cx = (int)(ci.ptScreenPos.x - mon_rc.left) - hx;
    int cy = (int)(ci.ptScreenPos.y - mon_rc.top) - hy;
    // The size of the picture itself, as the hotspot is measured in it; the default size flag would
    // stretch a large or scaled pointer to the system size.
    (void)DrawIconEx(mem_dc, cx, cy, ci.hCursor, 0, 0, 0, NULL, DI_NORMAL);
}

static int capture_monitor(
    HDC screen_dc, RECT rc, double scale, int32_t ox, int32_t oy, const char *name, WinShot *sh
) {
    int64_t pw64 = (int64_t)rc.right - (int64_t)rc.left;
    int64_t ph64 = (int64_t)rc.bottom - (int64_t)rc.top;
    if (pw64 <= 0 || ph64 <= 0 || pw64 > (int64_t)SCREEN_MAX_DIM || ph64 > (int64_t)SCREEN_MAX_DIM) {
        return unavailable("monitor dimensions are out of range");
    }
    uint32_t w = (uint32_t)pw64;
    uint32_t h = (uint32_t)ph64;

    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (!mem_dc) return unavailable("CreateCompatibleDC failed");

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)w;
    bmi.bmiHeader.biHeight = -(LONG)h; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP dib = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0u);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem_dc);
        return unavailable("CreateDIBSection failed");
    }

    HGDIOBJ prev = SelectObject(mem_dc, dib);
    BOOL blt_ok = prev && BitBlt(mem_dc, 0, 0, (int)w, (int)h, screen_dc, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
    if (blt_ok && g_pointer) {
        paint_cursor_on_dc(mem_dc, rc);
    }
    (void)GdiFlush(); // GDI may still hold the drawing back; `bits` is read directly below.

    size_t npx = (size_t)w * (size_t)h;
    size_t nbytes = npx * 4u;
    uint8_t *rgba = NULL;
    if (blt_ok) {
        rgba = (uint8_t *)malloc(nbytes);
        if (rgba) {
            const uint8_t *src = (const uint8_t *)bits;
            for (size_t i = 0u; i < npx; i++) {
                rgba[i * 4u + 0u] = src[i * 4u + 2u];
                rgba[i * 4u + 1u] = src[i * 4u + 1u];
                rgba[i * 4u + 2u] = src[i * 4u + 0u];
                rgba[i * 4u + 3u] = 255u;
            }
        }
    }

    SecureZeroMemory(bits, nbytes);
    if (prev) (void)SelectObject(mem_dc, prev);
    DeleteObject(dib);
    DeleteDC(mem_dc);

    if (!blt_ok) {
        if (rgba) { SecureZeroMemory(rgba, nbytes); free(rgba); }
        return unavailable("BitBlt failed to read the screen");
    }
    if (!rgba) return unavailable("out of memory while reading the screen");

    sh->info.origin_x = ox;
    sh->info.origin_y = oy;
    sh->info.width_pt = (double)w / scale;
    sh->info.height_pt = (double)h / scale;
    sh->info.scale = scale;
    sh->info.pixel_w = w;
    sh->info.pixel_h = h;
    snprintf(sh->name, sizeof(sh->name), "%s", name);
    sh->rgba = rgba;
    return SCREEN_OK;
}

// Dividing monitor origins by the smallest scale keeps uniform-DPI layouts edge-to-edge and guarantees
// non-overlapping desktop rectangles for every mixed-DPI arrangement.
static double smallest_scale(const MonList *l) {
    double s = l->scale[0];
    for (uint32_t i = 1u; i < l->n; i++) {
        if (l->scale[i] < s) s = l->scale[i];
    }
    return s > 0.0 ? s : 1.0;
}

static int read_windows(void) {
    ensure_scr_init();
    MonList list;
    memset(&list, 0, sizeof(list));
    (void)EnumDisplayMonitors(NULL, NULL, collect_mon, (LPARAM)&list);
    if (list.n == 0u) return unavailable("no display is connected");
    double min_scale = smallest_scale(&list);

    HDC screen_dc = GetDC(NULL);
    if (!screen_dc) return unavailable("GetDC(NULL) failed");

    int status = SCREEN_OK;
    for (uint32_t i = 0u; i < list.n; i++) {
        double sc = list.scale[i];
        int32_t ox = (int32_t)llround((double)list.rc[i].left / min_scale);
        int32_t oy = (int32_t)llround((double)list.rc[i].top / min_scale);
        double w_pt = (double)((int64_t)list.rc[i].right - (int64_t)list.rc[i].left) / sc;
        double h_pt = (double)((int64_t)list.rc[i].bottom - (int64_t)list.rc[i].top) / sc;
        if (!wanted(ox, oy, w_pt, h_pt)) continue;
        status = capture_monitor(screen_dc, list.rc[i], sc, ox, oy, list.name[i], &g_shot[g_shot_n]);
        if (status != SCREEN_OK) break;
        g_shot_n++;
    }
    ReleaseDC(NULL, screen_dc);

    if (status == SCREEN_OK && g_shot_n == 0u) {
        return unavailable("no display is there");
    }
    return status;
}

// ---------------------------------------------------------------------------- Host ABI

uint64_t blood_ui_screen_read(void) {
    shots_free();
    g_reason[0] = '\0';
    int status = read_windows();
    if (status != SCREEN_OK) shots_free();
    return (uint64_t)status;
}

// FORK PATCH: #25
uint64_t blood_ui_screen_read_pointer(void) {
    g_pointer = true;
    uint64_t status = blood_ui_screen_read();
    g_pointer = false;
    return status;
}

uint64_t blood_ui_screen_read_at(int64_t x, int64_t y) {
    if (x < INT32_MIN / 2 || x > INT32_MAX / 2 || y < INT32_MIN / 2 || y > INT32_MAX / 2) {
        shots_free();
        return (uint64_t)unavailable("the coordinates are out of range");
    }
    g_only = true;
    g_only_x = (int32_t)x;
    g_only_y = (int32_t)y;
    uint64_t status = blood_ui_screen_read();
    g_only = false;
    return status;
}

uint64_t blood_ui_screen_read_at_pointer(int64_t x, int64_t y) {
    g_pointer = true;
    uint64_t status = blood_ui_screen_read_at(x, y);
    g_pointer = false;
    return status;
}

uint64_t blood_ui_screen_stay(int64_t x, int64_t y, uint64_t pointer) {
    return pointer ? blood_ui_screen_read_at_pointer(x, y) : blood_ui_screen_read_at(x, y);
}

void blood_ui_screen_stay_ahead(int64_t x, int64_t y, uint64_t pointer) {
    (void)x; (void)y; (void)pointer;
}

void blood_ui_screen_stay_end(void) {
    shots_free();
}

uint64_t blood_ui_screen_count(void) {
    return (uint64_t)g_shot_n;
}

uint64_t blood_ui_screen_info(uint64_t index, UiScreenInfo *out, uint64_t out_cap) {
    if (index >= g_shot_n || !out || out_cap == 0uLL) return 0uLL;
    out[0] = g_shot[index].info;
    return 1uLL;
}

static uint64_t copy_text(const char *s, uint8_t *out, uint64_t cap) {
    size_t n = strlen(s);
    if (!out || n > cap) return 0uLL;
    memcpy(out, s, n);
    return (uint64_t)n;
}

uint64_t blood_ui_screen_name(uint64_t index, uint8_t *out, uint64_t out_cap) {
    return index < g_shot_n ? copy_text(g_shot[index].name, out, out_cap) : 0uLL;
}

uint64_t blood_ui_screen_reason(uint8_t *out, uint64_t out_cap) {
    return copy_text(g_reason, out, out_cap);
}

uint64_t blood_ui_screen_pixels(uint64_t index, uint8_t *dst, uint64_t dst_cap) {
    if (index >= g_shot_n || !dst || !g_shot[index].rgba) return 0uLL;
    size_t n = (size_t)g_shot[index].info.pixel_w * (size_t)g_shot[index].info.pixel_h * 4u;
    if (dst_cap < n) return 0uLL;
    memcpy(dst, g_shot[index].rgba, n);
    return (uint64_t)n;
}

uint64_t blood_ui_screen_area(
    uint64_t index, uint64_t x, uint64_t y, uint64_t w, uint64_t h, uint8_t *dst, uint64_t dst_cap
) {
    if (index >= g_shot_n || !dst || w == 0uLL || h == 0uLL || !g_shot[index].rgba) return 0uLL;
    const WinShot *sh = &g_shot[index];
    if (w > sh->info.pixel_w || h > sh->info.pixel_h ||
        x > sh->info.pixel_w - w || y > sh->info.pixel_h - h) return 0uLL;
    if (dst_cap < w * h * 4uLL) return 0uLL;
    for (uint64_t row = 0uLL; row < h; row++) {
        memcpy(
            dst + row * w * 4uLL,
            sh->rgba + ((y + row) * (uint64_t)sh->info.pixel_w + x) * 4uLL,
            (size_t)(w * 4uLL)
        );
    }
    return w * h * 4uLL;
}

void blood_ui_screen_free(void) {
    shots_free();
}

// FORK PATCH: #24: the window in front, in the same desktop points as the pictures. The answer is 0
// when there is none, else 1 + the length of its title.
uint64_t blood_ui_screen_front_window(double *out, uint64_t out_cap, uint8_t *title, uint64_t title_cap) {
    if (!out || out_cap < 4uLL) return 0uLL;
    ensure_scr_init();
    HWND w = GetForegroundWindow();
    if (!w || !IsWindowVisible(w) || IsIconic(w)) return 0uLL;
    // The visible frame, without the invisible resize border that GetWindowRect adds.
    RECT r;
    if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) && !GetWindowRect(w, &r)) return 0uLL;
    if (r.right <= r.left || r.bottom <= r.top) return 0uLL;
    MonList list;
    memset(&list, 0, sizeof(list));
    (void)EnumDisplayMonitors(NULL, NULL, collect_mon, (LPARAM)&list);
    HMONITOR home = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    uint32_t i = 0u;
    while (i < list.n && list.mon[i] != home) i++;
    if (i == list.n) return 0uLL;
    double min_scale = smallest_scale(&list);
    double sc = list.scale[i];
    out[0] = (double)llround((double)list.rc[i].left / min_scale) + (double)(r.left - list.rc[i].left) / sc;
    out[1] = (double)llround((double)list.rc[i].top / min_scale) + (double)(r.top - list.rc[i].top) / sc;
    out[2] = (double)(r.right - r.left) / sc;
    out[3] = (double)(r.bottom - r.top) / sc;
    wchar_t wide[256];
    int wn = GetWindowTextW(w, wide, 256);
    if (wn <= 0 || !title || title_cap == 0uLL) return 1uLL;
    int cap = title_cap > 1024uLL ? 1024 : (int)title_cap;
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, wn, (char *)title, cap, NULL, NULL);
    return 1uLL + (uint64_t)(n > 0 ? n : 0);
}
