// FORK PATCH: #26: Windows system tray icon with menu (Shell_NotifyIconW + TrackPopupMenuEx).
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
#include <shellapi.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TRAY_MAX_ITEMS     64u
#define TRAY_EV_CAP        64u
#define TRAY_ICON_UID      1u
#define WM_APP_TRAY_CB     (WM_APP + 41)
#define WM_APP_TRAY_TIP    (WM_APP + 42)
#define WM_APP_TRAY_CLOSE  (WM_APP + 43)
#define WM_APP_TRAY_NOTIFY (WM_APP + 44) // FORK PATCH: #28

typedef struct {
    uint32_t id;
    uint32_t flags; // bit 0: enabled, bit 1: checked, bit 2: separator
    wchar_t  label[160];
} WinTrayItem;

typedef struct {
    uint32_t kind; // 1 = activate, 2 = menu
    uint32_t id;
} WinTrayEv;

typedef struct {
    uint64_t      handle;
    HWND          hwnd;
    HANDLE        thread;
    HANDLE        ready_ev;
    volatile LONG init_ok;
    volatile LONG closing;
    HICON         hicon;
    bool          owns_icon;
    UINT          wm_taskbar;
    wchar_t       tooltip[128];
    wchar_t       notif_title[64]; // FORK PATCH: #28
    wchar_t       notif_body[256]; // FORK PATCH: #28
    WinTrayItem   items[TRAY_MAX_ITEMS];
    uint32_t      item_n;
    WinTrayEv     evs[TRAY_EV_CAP];
    uint32_t      ev_head;
    uint32_t      ev_tail;
    SRWLOCK       lock;
} WinTray;

static SRWLOCK  g_wtray_lock = SRWLOCK_INIT;
static WinTray *g_wtray = NULL;
static uint64_t g_wtray_seq = 0u;
static INIT_ONCE g_wtray_cls_once = INIT_ONCE_STATIC_INIT;

// FORK PATCH: #28: persistent hidden notify icon for standalone toasts when no tray icon is open.
static HWND     g_notif_hwnd = NULL;
static HICON    g_notif_icon = NULL;
static bool     g_notif_owns_icon = false;
static bool     g_notif_added = false;
static bool     g_notif_atexit_reg = false;

static void utf8_to_wide_clamped(const uint8_t *src, uint64_t len, wchar_t *dst, size_t cap) {
    if (cap == 0u) return;
    dst[0] = L'\0';
    if (!src || len == 0u) return;
    int slen = len > 4096uLL ? 4096 : (int)len;
    int need = MultiByteToWideChar(CP_UTF8, 0, (const char *)src, slen, NULL, 0);
    if (need <= 0) return;
    if ((size_t)need < cap) {
        int got = MultiByteToWideChar(CP_UTF8, 0, (const char *)src, slen, dst, (int)cap - 1);
        if (got < 0) got = 0;
        dst[got] = L'\0';
        return;
    }
    wchar_t *tmp = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!tmp) return;
    int got = MultiByteToWideChar(CP_UTF8, 0, (const char *)src, slen, tmp, need);
    if (got > 0) {
        size_t take = (size_t)got < cap - 1u ? (size_t)got : cap - 1u;
        // Avoid splitting a UTF-16 surrogate pair at the truncation boundary.
        if (take > 0u && tmp[take - 1u] >= 0xD800u && tmp[take - 1u] <= 0xDBFFu) {
            take--;
        }
        if (take > 0u) memcpy(dst, tmp, take * sizeof(wchar_t));
        dst[take] = L'\0';
    }
    free(tmp);
}

static uint32_t parse_win_menu_items(const uint8_t *buf, uint64_t len, WinTrayItem *out, uint32_t cap) {
    uint32_t n = 0u;
    uint64_t i = 0u;
    while (i < len && n < cap) {
        uint64_t line_end = i;
        while (line_end < len && buf[line_end] != '\n') line_end++;
        if (line_end > i) {
            uint64_t t1 = i;
            while (t1 < line_end && buf[t1] != '\t') t1++;
            uint64_t t2 = t1 < line_end ? t1 + 1u : line_end;
            while (t2 < line_end && buf[t2] != '\t') t2++;
            if (t1 < line_end && t2 < line_end) {
                uint32_t id = 0u, flags = 0u;
                for (uint64_t k = i; k < t1; k++) {
                    if (buf[k] >= '0' && buf[k] <= '9') id = id * 10u + (uint32_t)(buf[k] - '0');
                }
                for (uint64_t k = t1 + 1u; k < t2; k++) {
                    if (buf[k] >= '0' && buf[k] <= '9') flags = flags * 10u + (uint32_t)(buf[k] - '0');
                }
                out[n].id = id;
                out[n].flags = flags;
                utf8_to_wide_clamped(buf + t2 + 1u, line_end - (t2 + 1u), out[n].label, 160u);
                n++;
            }
        }
        i = line_end < len ? line_end + 1u : len;
    }
    return n;
}

static void wtray_push_ev(WinTray *t, uint32_t kind, uint32_t id) {
    AcquireSRWLockExclusive(&t->lock);
    uint32_t next = (t->ev_tail + 1u) % TRAY_EV_CAP;
    if (next == t->ev_head) t->ev_head = (t->ev_head + 1u) % TRAY_EV_CAP;
    t->evs[t->ev_tail].kind = kind;
    t->evs[t->ev_tail].id = id;
    t->ev_tail = next;
    ReleaseSRWLockExclusive(&t->lock);
}

static HICON create_icon_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (!rgba || w == 0u || h == 0u || w > 256u || h > 256u) return NULL;
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = (LONG)w;
    bi.bV5Height = -(LONG)h;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;

    HDC hdc = GetDC(NULL);
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(hdc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0u);
    ReleaseDC(NULL, hdc);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        return NULL;
    }
    size_t npx = (size_t)w * (size_t)h;
    uint8_t *dst = (uint8_t *)bits;
    for (size_t i = 0u; i < npx; i++) {
        dst[i * 4u + 0u] = rgba[i * 4u + 2u];
        dst[i * 4u + 1u] = rgba[i * 4u + 1u];
        dst[i * 4u + 2u] = rgba[i * 4u + 0u];
        dst[i * 4u + 3u] = rgba[i * 4u + 3u];
    }
    HBITMAP mask = CreateBitmap((int)w, (int)h, 1u, 1u, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON icon = mask ? CreateIconIndirect(&ii) : NULL;
    if (mask) DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

static void wtray_add_icon(WinTray *t) {
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = t->hwnd;
    nid.uID = TRAY_ICON_UID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY_CB;
    nid.hIcon = t->hicon;
    AcquireSRWLockShared(&t->lock);
    wcsncpy_s(nid.szTip, sizeof(nid.szTip) / sizeof(nid.szTip[0]), t->tooltip, _TRUNCATE);
    ReleaseSRWLockShared(&t->lock);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        (void)Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
}

static void wtray_show_menu(WinTray *t) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AcquireSRWLockShared(&t->lock);
    for (uint32_t i = 0u; i < t->item_n; i++) {
        const WinTrayItem *it = &t->items[i];
        if ((it->flags & 4u) != 0u) {
            AppendMenuW(menu, MF_SEPARATOR, 0u, NULL);
        } else {
            UINT fl = MF_STRING;
            if ((it->flags & 1u) == 0u) fl |= MF_GRAYED;
            if ((it->flags & 2u) != 0u) fl |= MF_CHECKED;
            AppendMenuW(menu, fl, (UINT_PTR)it->id, it->label);
        }
    }
    ReleaseSRWLockShared(&t->lock);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(t->hwnd);
    UINT cmd = (UINT)TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        pt.x, pt.y, t->hwnd, NULL
    );
    DestroyMenu(menu);
    if (InterlockedCompareExchange(&t->closing, 0L, 0L) != 0L) return;
    if (t->hwnd && IsWindow(t->hwnd)) PostMessageW(t->hwnd, WM_NULL, 0u, 0);
    if (cmd > 0u) wtray_push_ev(t, 2u, (uint32_t)cmd);
}

static LRESULT CALLBACK wtray_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinTray *t = (WinTray *)(LONG_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (t && msg == WM_APP_TRAY_CB) {
        UINT ev = LOWORD(lp);
        if (ev == WM_LBUTTONUP || ev == NIN_SELECT || ev == NIN_KEYSELECT) {
            wtray_push_ev(t, 1u, 0u);
        } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
            wtray_show_menu(t);
        }
        return 0;
    }
    if (t && msg == WM_APP_TRAY_TIP) {
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = TRAY_ICON_UID;
        nid.uFlags = NIF_TIP | NIF_SHOWTIP;
        AcquireSRWLockShared(&t->lock);
        wcsncpy_s(nid.szTip, sizeof(nid.szTip) / sizeof(nid.szTip[0]), t->tooltip, _TRUNCATE);
        ReleaseSRWLockShared(&t->lock);
        (void)Shell_NotifyIconW(NIM_MODIFY, &nid);
        return 0;
    }
    if (t && msg == WM_APP_TRAY_NOTIFY) {
        // FORK PATCH: #28: show native Windows 10/11 toast via Shell_NotifyIconW NIF_INFO on the live tray icon.
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = TRAY_ICON_UID;
        nid.uFlags = NIF_INFO;
        nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
        nid.hBalloonIcon = t->hicon;
        AcquireSRWLockShared(&t->lock);
        wcsncpy_s(nid.szInfoTitle, sizeof(nid.szInfoTitle) / sizeof(nid.szInfoTitle[0]), t->notif_title, _TRUNCATE);
        wcsncpy_s(nid.szInfo, sizeof(nid.szInfo) / sizeof(nid.szInfo[0]), t->notif_body, _TRUNCATE);
        ReleaseSRWLockShared(&t->lock);
        (void)Shell_NotifyIconW(NIM_MODIFY, &nid);
        return 0;
    }
    if (t && msg == WM_APP_TRAY_CLOSE) {
        if (InterlockedExchange(&t->closing, 1L) == 0L) {
            NOTIFYICONDATAW nid;
            memset(&nid, 0, sizeof(nid));
            nid.cbSize = sizeof(nid);
            nid.hWnd = hwnd;
            nid.uID = TRAY_ICON_UID;
            (void)Shell_NotifyIconW(NIM_DELETE, &nid);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
            PostQuitMessage(0);
        }
        return 0;
    }
    if (t && t->wm_taskbar != 0u && msg == t->wm_taskbar) {
        wtray_add_icon(t);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL CALLBACK register_wtray_cls(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wtray_wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"BloodUiTrayWindow";
    (void)RegisterClassExW(&wc);
    return TRUE;
}

static DWORD WINAPI wtray_thread_proc(LPVOID param) {
    WinTray *t = (WinTray *)param;
    InitOnceExecuteOnce(&g_wtray_cls_once, register_wtray_cls, NULL, NULL);
    t->wm_taskbar = RegisterWindowMessageW(L"TaskbarCreated");
    t->hwnd = CreateWindowExW(
        0u, L"BloodUiTrayWindow", L"", WS_POPUP,
        0, 0, 0, 0, NULL, NULL, GetModuleHandleW(NULL), t
    );
    if (!t->hwnd) {
        SetEvent(t->ready_ev);
        return 1u;
    }
    wtray_add_icon(t);
    InterlockedExchange(&t->init_ok, 1L);
    SetEvent(t->ready_ev);

    MSG m;
    while (GetMessageW(&m, NULL, 0u, 0u) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0u;
}

static void wtray_destroy(WinTray *t) {
    if (!t) return;
    if (t->hwnd) {
        // Cancel any active modal TrackPopupMenuEx loop before closing the tray window.
        PostMessageW(t->hwnd, WM_CANCELMODE, 0u, 0);
        PostMessageW(t->hwnd, WM_APP_TRAY_CLOSE, 0u, 0);
    }
    bool joined = true;
    if (t->thread) {
        DWORD wr = WaitForSingleObject(t->thread, INFINITE);
        joined = (wr == WAIT_OBJECT_0);
        CloseHandle(t->thread);
        t->thread = NULL;
    }
    if (!joined) return;
    if (t->ready_ev) CloseHandle(t->ready_ev);
    if (t->hicon && t->owns_icon) DestroyIcon(t->hicon);
    free(t);
}

uint64_t blood_ui_tray_open(
    const uint8_t *id, uint64_t id_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *tooltip, uint64_t tooltip_len,
    const uint8_t *icon_rgba, uint64_t icon_rgba_len,
    uint32_t icon_w, uint32_t icon_h
) {
    (void)id; (void)id_len;
    WinTray *t = (WinTray *)calloc(1u, sizeof(WinTray));
    if (!t) return 0uLL;
    InitializeSRWLock(&t->lock);
    if (tooltip && tooltip_len > 0u) utf8_to_wide_clamped(tooltip, tooltip_len, t->tooltip, 128u);
    else if (title && title_len > 0u) utf8_to_wide_clamped(title, title_len, t->tooltip, 128u);

    if (icon_rgba && icon_w > 0u && icon_h > 0u &&
        (uint64_t)icon_w * (uint64_t)icon_h * 4uLL == icon_rgba_len) {
        t->hicon = create_icon_from_rgba(icon_rgba, icon_w, icon_h);
        t->owns_icon = t->hicon != NULL;
    }
    if (!t->hicon) {
        HINSTANCE inst = GetModuleHandleW(NULL);
        t->hicon = (HICON)LoadImageW(
            inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR
        );
        t->owns_icon = t->hicon != NULL;
    }
    if (!t->hicon) {
        t->hicon = LoadIconW(NULL, IDI_APPLICATION);
        t->owns_icon = false;
    }

    t->ready_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!t->ready_ev) { wtray_destroy(t); return 0uLL; }
    t->thread = CreateThread(NULL, 0u, wtray_thread_proc, t, 0u, NULL);
    if (!t->thread) { wtray_destroy(t); return 0uLL; }
    WaitForSingleObject(t->ready_ev, INFINITE);
    if (InterlockedCompareExchange(&t->init_ok, 0L, 0L) == 0L) { wtray_destroy(t); return 0uLL; }

    AcquireSRWLockExclusive(&g_wtray_lock);
    t->handle = ++g_wtray_seq;
    WinTray *old = g_wtray;
    g_wtray = t;
    ReleaseSRWLockExclusive(&g_wtray_lock);
    if (old) wtray_destroy(old);
    return t->handle;
}

uint64_t blood_ui_tray_set_tooltip(uint64_t handle, const uint8_t *tooltip, uint64_t tooltip_len) {
    if (handle == 0uLL) return 0uLL;
    HWND target = NULL;
    AcquireSRWLockShared(&g_wtray_lock);
    WinTray *t = (g_wtray && g_wtray->handle == handle) ? g_wtray : NULL;
    if (t) {
        AcquireSRWLockExclusive(&t->lock);
        utf8_to_wide_clamped(tooltip, tooltip_len, t->tooltip, 128u);
        ReleaseSRWLockExclusive(&t->lock);
        target = t->hwnd;
    }
    ReleaseSRWLockShared(&g_wtray_lock);
    if (target) PostMessageW(target, WM_APP_TRAY_TIP, 0u, 0);
    return target ? 1uLL : 0uLL;
}

uint64_t blood_ui_tray_set_menu(uint64_t handle, const uint8_t *items_encoded, uint64_t items_len) {
    if (handle == 0uLL) return 0uLL;
    bool ok = false;
    AcquireSRWLockShared(&g_wtray_lock);
    WinTray *t = (g_wtray && g_wtray->handle == handle) ? g_wtray : NULL;
    if (t) {
        AcquireSRWLockExclusive(&t->lock);
        t->item_n = parse_win_menu_items(items_encoded, items_len, t->items, TRAY_MAX_ITEMS);
        ReleaseSRWLockExclusive(&t->lock);
        ok = true;
    }
    ReleaseSRWLockShared(&g_wtray_lock);
    return ok ? 1uLL : 0uLL;
}

uint64_t blood_ui_tray_poll(uint64_t handle, uint32_t *out, uint64_t out_cap) {
    if (handle == 0uLL || !out || out_cap < 2uLL) return 0uLL;
    uint64_t got = 0uLL;
    AcquireSRWLockShared(&g_wtray_lock);
    WinTray *t = (g_wtray && g_wtray->handle == handle) ? g_wtray : NULL;
    if (t) {
        AcquireSRWLockExclusive(&t->lock);
        if (t->ev_head != t->ev_tail) {
            out[0] = t->evs[t->ev_head].kind;
            out[1] = t->evs[t->ev_head].id;
            t->ev_head = (t->ev_head + 1u) % TRAY_EV_CAP;
            got = 1uLL;
        }
        ReleaseSRWLockExclusive(&t->lock);
    }
    ReleaseSRWLockShared(&g_wtray_lock);
    return got;
}

void blood_ui_tray_close(uint64_t handle) {
    if (handle == 0uLL) return;
    AcquireSRWLockExclusive(&g_wtray_lock);
    WinTray *t = (g_wtray && g_wtray->handle == handle) ? g_wtray : NULL;
    if (t) g_wtray = NULL;
    ReleaseSRWLockExclusive(&g_wtray_lock);
    if (t) wtray_destroy(t);
}

static void wtray_cleanup_standalone_notify(void) {
    AcquireSRWLockExclusive(&g_wtray_lock);
    if (g_notif_added && g_notif_hwnd) {
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_notif_hwnd;
        nid.uID = 2u;
        (void)Shell_NotifyIconW(NIM_DELETE, &nid);
        g_notif_added = false;
    }
    if (g_notif_owns_icon && g_notif_icon) {
        DestroyIcon(g_notif_icon);
        g_notif_icon = NULL;
        g_notif_owns_icon = false;
    }
    if (g_notif_hwnd) {
        DestroyWindow(g_notif_hwnd);
        g_notif_hwnd = NULL;
    }
    ReleaseSRWLockExclusive(&g_wtray_lock);
}

// FORK PATCH: #28: Windows desktop notification via Shell_NotifyIconW NIF_INFO.
// Reuses the active tray icon when open; otherwise maintains a reusable hidden notify icon
// so the toast stays alive instead of being cancelled by an immediate NIM_DELETE.
uint64_t blood_ui_notify(
    const uint8_t *app, uint64_t app_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len
) {
    (void)app; (void)app_len;
    if ((!title || title_len == 0uLL) && (!body || body_len == 0uLL)) return 0uLL;
    HWND target = NULL;
    AcquireSRWLockShared(&g_wtray_lock);
    WinTray *t = g_wtray;
    if (t && t->hwnd) {
        AcquireSRWLockExclusive(&t->lock);
        utf8_to_wide_clamped(title, title_len, t->notif_title, 64u);
        utf8_to_wide_clamped(body, body_len, t->notif_body, 256u);
        ReleaseSRWLockExclusive(&t->lock);
        target = t->hwnd;
    }
    ReleaseSRWLockShared(&g_wtray_lock);
    if (target) {
        PostMessageW(target, WM_APP_TRAY_NOTIFY, 0u, 0);
        return 1uLL;
    }
    AcquireSRWLockExclusive(&g_wtray_lock);
    if (!g_notif_hwnd || !IsWindow(g_notif_hwnd)) {
        g_notif_hwnd = CreateWindowExW(0u, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, GetModuleHandleW(NULL), NULL);
        g_notif_added = false;
    }
    if (!g_notif_hwnd) {
        ReleaseSRWLockExclusive(&g_wtray_lock);
        return 0uLL;
    }
    if (!g_notif_icon) {
        HICON icon = (HICON)LoadImageW(
            GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR
        );
        if (icon) {
            g_notif_icon = icon;
            g_notif_owns_icon = true;
        } else {
            g_notif_icon = LoadIconW(NULL, IDI_APPLICATION);
            g_notif_owns_icon = false;
        }
    }
    if (!g_notif_atexit_reg) {
        atexit(wtray_cleanup_standalone_notify);
        g_notif_atexit_reg = true;
    }
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_notif_hwnd;
    nid.uID = 2u;
    nid.uFlags = NIF_ICON | NIF_INFO;
    nid.hIcon = g_notif_icon;
    nid.hBalloonIcon = g_notif_icon;
    nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
    utf8_to_wide_clamped(title, title_len, nid.szInfoTitle, 64u);
    utf8_to_wide_clamped(body, body_len, nid.szInfo, 256u);
    BOOL ok = FALSE;
    if (g_notif_added) {
        ok = Shell_NotifyIconW(NIM_MODIFY, &nid);
        if (!ok) {
            ok = Shell_NotifyIconW(NIM_ADD, &nid);
            g_notif_added = ok != FALSE;
        }
    } else {
        ok = Shell_NotifyIconW(NIM_ADD, &nid);
        g_notif_added = ok != FALSE;
    }
    ReleaseSRWLockExclusive(&g_wtray_lock);
    return ok ? 1uLL : 0uLL;
}
