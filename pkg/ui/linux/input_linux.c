// FORK PATCH: #17: move the pointer, turn the wheel and press a few keys for the user.
//
// Wayland: wlr-virtual-pointer and virtual-keyboard where the compositor offers them (Hyprland,
// Sway and other wlroots compositors); GNOME and KDE have neither, so they report "unsupported".
// X11: the XTEST extension. The device exists from blood_ui_input_open to blood_ui_input_close;
// every call returns only after the display server has taken the events, or after a time limit.
// One device per program; any thread may call, one call at a time.
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "ui_linux.h"
#include <stdint.h>
#include <stddef.h>

#if UI_LINUX_HAS_SHELL
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xcb/xcb.h>
#if __has_include(<xcb/xtest.h>)
#include <xcb/xtest.h>
#define INPUT_HAS_XTEST 1
UI_LINUX_DEP_LIB("xcb-xtest");
#else
#define INPUT_HAS_XTEST 0
#endif
#include "third_party/virtual-keyboard-unstable-v1-client-protocol.h"
#include "third_party/wlr-virtual-pointer-unstable-v1-client-protocol.h"
#include "third_party/xdg-output-unstable-v1-client-protocol.h"
UI_LINUX_DEP_LIB("wayland-client");
UI_LINUX_DEP_LIB("xcb");

enum { INPUT_OK = 0, INPUT_UNSUPPORTED = 3, INPUT_UNAVAILABLE = 4 };
enum { KEY_HOME = 0, KEY_DOWN = 1, KEY_PAGE_DOWN = 2, KEY_COUNT = 3 }; // matches ui.InputKey

#define INPUT_MAX_OUTPUTS 16u
#define INPUT_WAIT_MS 3000
#define INPUT_MAX_NOTCHES 100
#define WHEEL_STEP 15 // what one notch of a real wheel sends, in axis units

static char g_why[200];

static int unavailable(const char *why) {
    snprintf(g_why, sizeof(g_why), "%s", why);
    return INPUT_UNAVAILABLE;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

// ---------------------------------------------------------------------------- Wayland

typedef struct {
    struct wl_output      *out;
    struct zxdg_output_v1 *xdg;
    int32_t                gx, gy, mode_w, mode_h, scale, transform;
    int32_t                lx, ly, lw, lh;
} InOutput;

typedef struct {
    struct wl_display                      *dpy;
    struct wl_registry                     *reg;
    struct wl_seat                         *seat;
    struct zxdg_output_manager_v1          *xdg_mgr;
    struct zwlr_virtual_pointer_manager_v1 *ptr_mgr;
    struct zwp_virtual_keyboard_manager_v1 *key_mgr;
    struct zwlr_virtual_pointer_v1         *ptr;
    struct zwp_virtual_keyboard_v1         *kbd;
    InOutput                                out[INPUT_MAX_OUTPUTS];
    uint32_t                                n;
} In;

static In               *g_wl;
static xcb_connection_t *g_x;
static xcb_window_t      g_root;

static void o_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                       int32_t sub, const char *make, const char *model, int32_t transform) {
    (void)o; (void)pw; (void)ph; (void)sub; (void)make; (void)model;
    InOutput *out = d;
    out->gx = x;
    out->gy = y;
    out->transform = transform;
}
static void o_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)o; (void)refresh;
    InOutput *out = d;
    if (flags & WL_OUTPUT_MODE_CURRENT) { out->mode_w = w; out->mode_h = h; }
}
static void o_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void o_scale(void *d, struct wl_output *o, int32_t factor) { (void)o; ((InOutput *)d)->scale = factor; }
static const struct wl_output_listener output_l = {
    .geometry = o_geometry, .mode = o_mode, .done = o_done, .scale = o_scale,
};

static void x_pos(void *d, struct zxdg_output_v1 *x, int32_t px, int32_t py) {
    (void)x;
    InOutput *out = d;
    out->lx = px;
    out->ly = py;
}
static void x_size(void *d, struct zxdg_output_v1 *x, int32_t w, int32_t h) {
    (void)x;
    InOutput *out = d;
    out->lw = w;
    out->lh = h;
}
static void x_done(void *d, struct zxdg_output_v1 *x) { (void)d; (void)x; }
static const struct zxdg_output_v1_listener xoutput_l = {
    .logical_position = x_pos, .logical_size = x_size, .done = x_done,
};

static void r_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    In *in = d;
    if (strcmp(iface, wl_seat_interface.name) == 0 && !in->seat) {
        in->seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && in->n < INPUT_MAX_OUTPUTS) {
        InOutput *out = &in->out[in->n];
        out->scale = 1;
        out->out = wl_registry_bind(reg, name, &wl_output_interface, ver < 2 ? ver : 2);
        if (out->out) {
            wl_output_add_listener(out->out, &output_l, out);
            in->n++;
        }
    } else if (strcmp(iface, zxdg_output_manager_v1_interface.name) == 0 && !in->xdg_mgr) {
        in->xdg_mgr = wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, 1);
    } else if (strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0 && !in->ptr_mgr) {
        in->ptr_mgr = wl_registry_bind(reg, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
    } else if (strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name) == 0 && !in->key_mgr) {
        in->key_mgr = wl_registry_bind(reg, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
    }
}
static void r_remove(void *d, struct wl_registry *reg, uint32_t name) { (void)d; (void)reg; (void)name; }
static const struct wl_registry_listener registry_l = { .global = r_global, .global_remove = r_remove };

static void sync_done(void *d, struct wl_callback *cb, uint32_t serial) {
    (void)cb; (void)serial;
    *(bool *)d = true;
}
static const struct wl_callback_listener sync_l = { .done = sync_done };

// A round trip with a time limit, so a stalled compositor cannot hang the caller.
static bool wl_sync(In *in) {
    uint64_t deadline = now_ms() + INPUT_WAIT_MS;
    bool done = false;
    struct wl_callback *cb = wl_display_sync(in->dpy);
    if (!cb) return false;
    wl_callback_add_listener(cb, &sync_l, &done);
    bool ok = true;
    while (ok && !done) {
        if (wl_display_prepare_read(in->dpy) != 0) {
            ok = wl_display_dispatch_pending(in->dpy) >= 0;
            continue;
        }
        if (wl_display_flush(in->dpy) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(in->dpy);
            ok = false;
            continue;
        }
        uint64_t t = now_ms();
        struct pollfd p = { .fd = wl_display_get_fd(in->dpy), .events = POLLIN };
        int got = t < deadline ? poll(&p, 1, (int)(deadline - t)) : 0;
        if (got > 0) {
            ok = wl_display_read_events(in->dpy) >= 0 && wl_display_dispatch_pending(in->dpy) >= 0;
        } else {
            ok = got < 0 && errno == EINTR;
            wl_display_cancel_read(in->dpy);
        }
    }
    wl_callback_destroy(cb);
    return ok && wl_display_get_error(in->dpy) == 0;
}

static void wl_close(In *in) {
    if (!in) return;
    if (in->ptr) zwlr_virtual_pointer_v1_destroy(in->ptr);
    if (in->kbd) zwp_virtual_keyboard_v1_destroy(in->kbd);
    if (in->ptr_mgr) zwlr_virtual_pointer_manager_v1_destroy(in->ptr_mgr);
    if (in->key_mgr) wl_proxy_destroy((struct wl_proxy *)in->key_mgr); // the protocol has no destructor
    for (uint32_t i = 0; i < in->n; i++) {
        if (in->out[i].xdg) zxdg_output_v1_destroy(in->out[i].xdg);
        if (in->out[i].out) wl_output_destroy(in->out[i].out);
    }
    if (in->xdg_mgr) zxdg_output_manager_v1_destroy(in->xdg_mgr);
    if (in->seat) wl_seat_destroy(in->seat);
    if (in->reg) wl_registry_destroy(in->reg);
    if (in->dpy) {
        wl_display_flush(in->dpy);
        wl_display_disconnect(in->dpy);
    }
    free(in);
}

// Linux key codes, and the same keys with xkb's offset of 8 in the keymap. Real codes matter:
// some programs, and everything under Xwayland, read the code and not the symbol.
static const uint32_t g_code[KEY_COUNT] = { 102, 108, 109 };
static const char g_keymap[] =
    "xkb_keymap {\n"
    "xkb_keycodes \"blood\" { minimum = 8; maximum = 255; <HOME> = 110; <DOWN> = 116; <PGDN> = 117; };\n"
    "xkb_types \"blood\" { include \"complete\" };\n"
    "xkb_compatibility \"blood\" { include \"complete\" };\n"
    "xkb_symbols \"blood\" { key <HOME> { [ Home ] }; key <DOWN> { [ Down ] }; key <PGDN> { [ Next ] }; };\n"
    "};\n";

static bool send_keymap(In *in) {
    int fd = (int)syscall(SYS_memfd_create, "blood-keymap", 1u /* MFD_CLOEXEC */);
    if (fd < 0) return false;
    size_t at = 0;
    while (at < sizeof(g_keymap)) {
        ssize_t n = write(fd, g_keymap + at, sizeof(g_keymap) - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); return false; }
        at += (size_t)n;
    }
    zwp_virtual_keyboard_v1_keymap(in->kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)sizeof(g_keymap));
    bool ok = wl_sync(in); // libwayland keeps its own copy of the descriptor
    close(fd);
    return ok;
}

static int open_wayland(void) {
    In *in = calloc(1, sizeof(*in));
    if (!in) return unavailable("not enough memory");
    in->dpy = wl_display_connect(NULL);
    if (!in->dpy) { wl_close(in); return unavailable("cannot connect to the Wayland display"); }
    in->reg = wl_display_get_registry(in->dpy);
    if (!in->reg || wl_registry_add_listener(in->reg, &registry_l, in) < 0 || !wl_sync(in)) {
        wl_close(in);
        return unavailable("the Wayland compositor did not answer");
    }
    if (!in->ptr_mgr || !in->seat) { wl_close(in); return INPUT_UNSUPPORTED; }
    for (uint32_t i = 0; in->xdg_mgr && i < in->n; i++) {
        in->out[i].xdg = zxdg_output_manager_v1_get_xdg_output(in->xdg_mgr, in->out[i].out);
        if (in->out[i].xdg) zxdg_output_v1_add_listener(in->out[i].xdg, &xoutput_l, &in->out[i]);
    }
    in->ptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(in->ptr_mgr, in->seat);
    if (!in->ptr || !wl_sync(in)) { wl_close(in); return unavailable("the Wayland compositor refused a virtual pointer"); }
    g_wl = in;
    return INPUT_OK;
}

// The keyboard is made on the first key only: a compositor hands its keymap to the focused window.
static bool wl_keyboard(In *in) {
    if (in->kbd) return true;
    if (!in->key_mgr) return false;
    in->kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(in->key_mgr, in->seat);
    if (in->kbd && send_keymap(in)) return true;
    // A key sent before its keymap is a protocol error, so do not keep this keyboard.
    if (in->kbd) zwp_virtual_keyboard_v1_destroy(in->kbd);
    in->kbd = NULL;
    return false;
}

// The desktop's bounding box; absolute positions of a virtual pointer are a share of it.
static bool wl_box(In *in, int32_t *x0, int32_t *y0, int32_t *x1, int32_t *y1) {
    bool any = false;
    for (uint32_t i = 0; i < in->n; i++) {
        const InOutput *o = &in->out[i];
        int32_t x = o->lx, y = o->ly, w = o->lw, h = o->lh;
        if (w <= 0 || h <= 0) {
            int32_t s = o->scale > 0 ? o->scale : 1;
            bool turned = (o->transform & 1) != 0;
            x = o->gx;
            y = o->gy;
            w = (turned ? o->mode_h : o->mode_w) / s;
            h = (turned ? o->mode_w : o->mode_h) / s;
        }
        if (w <= 0 || h <= 0) continue;
        if (!any || x < *x0) *x0 = x;
        if (!any || y < *y0) *y0 = y;
        if (!any || x + w > *x1) *x1 = x + w;
        if (!any || y + h > *y1) *y1 = y + h;
        any = true;
    }
    return any && *x1 > *x0 && *y1 > *y0;
}

static bool move_wayland(In *in, double x, double y) {
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (!wl_box(in, &x0, &y0, &x1, &y1)) return false;
    if (x < x0 || y < y0 || x >= x1 || y >= y1) return false;
    int64_t span_x = (int64_t)x1 - (int64_t)x0, span_y = (int64_t)y1 - (int64_t)y0;
    if (span_x <= 0 || span_y <= 0 || span_x > 1000000 || span_y > 1000000) return false;
    // 16 steps per point keep the position exact on scaled displays.
    uint32_t ex = (uint32_t)span_x * 16u, ey = (uint32_t)span_y * 16u;
    long rx = lround((x - x0) * 16.0), ry = lround((y - y0) * 16.0);
    uint32_t ax = rx < 0 ? 0u : ((uint64_t)rx > ex ? ex : (uint32_t)rx);
    uint32_t ay = ry < 0 ? 0u : ((uint64_t)ry > ey ? ey : (uint32_t)ry);
    zwlr_virtual_pointer_v1_motion_absolute(in->ptr, (uint32_t)now_ms(), ax, ay, ex, ey);
    zwlr_virtual_pointer_v1_frame(in->ptr);
    return wl_sync(in);
}

static bool wheel_wayland(In *in, int32_t notches) {
    int32_t dir = notches < 0 ? -1 : 1;
    for (int32_t i = 0; i < notches * dir; i++) {
        zwlr_virtual_pointer_v1_axis_source(in->ptr, WL_POINTER_AXIS_SOURCE_WHEEL);
        zwlr_virtual_pointer_v1_axis_discrete(in->ptr, (uint32_t)now_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL,
            wl_fixed_from_int(WHEEL_STEP * dir), dir);
        zwlr_virtual_pointer_v1_frame(in->ptr);
    }
    return wl_sync(in);
}

static bool key_wayland(In *in, uint32_t key) {
    if (!wl_keyboard(in)) return false;
    zwp_virtual_keyboard_v1_key(in->kbd, (uint32_t)now_ms(), g_code[key], WL_KEYBOARD_KEY_STATE_PRESSED);
    zwp_virtual_keyboard_v1_key(in->kbd, (uint32_t)now_ms(), g_code[key], WL_KEYBOARD_KEY_STATE_RELEASED);
    return wl_sync(in);
}

// ---------------------------------------------------------------------------- X11

static int open_x11(void) {
#if INPUT_HAS_XTEST
    int screen_no = 0;
    xcb_connection_t *c = xcb_connect(NULL, &screen_no);
    if (xcb_connection_has_error(c)) {
        xcb_disconnect(c);
        return unavailable("cannot connect to the X display");
    }
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
    for (int i = 0; i < screen_no && it.rem; i++) xcb_screen_next(&it);
    const xcb_query_extension_reply_t *ext = xcb_get_extension_data(c, &xcb_test_id);
    if (!it.rem || !ext || !ext->present) {
        xcb_disconnect(c);
        return it.rem ? INPUT_UNSUPPORTED : unavailable("the X display has no screen");
    }
    g_x = c;
    g_root = it.data->root;
    return INPUT_OK;
#else
    return INPUT_UNSUPPORTED;
#endif
}

#if INPUT_HAS_XTEST
static bool x_fake(uint8_t type, uint8_t detail, int16_t x, int16_t y) {
    xcb_generic_error_t *err = xcb_request_check(g_x,
        xcb_test_fake_input_checked(g_x, type, detail, XCB_CURRENT_TIME, type == XCB_MOTION_NOTIFY ? g_root : XCB_NONE, x, y, 0));
    bool ok = !err && !xcb_connection_has_error(g_x);
    free(err);
    return ok;
}

static uint8_t x_keycode(uint32_t sym) {
    const xcb_setup_t *setup = xcb_get_setup(g_x);
    uint8_t lo = setup->min_keycode, hi = setup->max_keycode;
    if (lo < 8 || hi < lo) return 0;
    xcb_get_keyboard_mapping_reply_t *map = xcb_get_keyboard_mapping_reply(
        g_x, xcb_get_keyboard_mapping(g_x, lo, (uint8_t)(hi - lo + 1)), NULL);
    if (!map) return 0;
    const xcb_keysym_t *syms = xcb_get_keyboard_mapping_keysyms(map);
    int n = xcb_get_keyboard_mapping_keysyms_length(map), per = map->keysyms_per_keycode;
    uint8_t found = 0;
    for (int i = 0; per > 0 && !found && i < n; i += per) {
        if (syms[i] == sym) found = (uint8_t)(lo + i / per);
    }
    free(map);
    return found;
}
#endif

// ---------------------------------------------------------------------------- Host ABI

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static void unlock(pthread_mutex_t **held) { pthread_mutex_unlock(*held); }
// Holds the lock until the function returns.
#define ONE_CALL()                                                                       \
    pthread_mutex_t *held __attribute__((cleanup(unlock))) = &g_mu;                      \
    pthread_mutex_lock(held)

static void close_all(void) {
    wl_close(g_wl);
    g_wl = NULL;
    if (g_x) xcb_disconnect(g_x);
    g_x = NULL;
}

void blood_ui_input_close(void) {
    ONE_CALL();
    close_all();
}

uint64_t blood_ui_input_open(void) {
    ONE_CALL();
    close_all();
    g_why[0] = 0;
    const char *wayland = getenv("WAYLAND_DISPLAY"), *x = getenv("DISPLAY");
    // A Wayland session never falls back to X11: Xwayland's fake input stays inside Xwayland.
    if (wayland && wayland[0]) return (uint64_t)open_wayland();
    if (x && x[0]) return (uint64_t)open_x11();
    return (uint64_t)unavailable("there is no display (WAYLAND_DISPLAY or DISPLAY)");
}

uint64_t blood_ui_input_reason(uint8_t *out, uint64_t out_cap) {
    ONE_CALL();
    size_t n = strlen(g_why);
    if (!out || n > out_cap) return 0;
    memcpy(out, g_why, n);
    return n;
}

uint64_t blood_ui_input_keys(void) {
    ONE_CALL();
    if (g_wl) return g_wl->key_mgr != NULL;
    return g_x != NULL;
}

uint64_t blood_ui_input_move(double x, double y) {
    ONE_CALL();
    if (!isfinite(x) || !isfinite(y) || fabs(x) > 1e6 || fabs(y) > 1e6) return 0;
    if (g_wl) return move_wayland(g_wl, x, y);
#if INPUT_HAS_XTEST
    if (g_x && fabs(x) <= 32000.0 && fabs(y) <= 32000.0)
        return x_fake(XCB_MOTION_NOTIFY, 0, (int16_t)lround(x), (int16_t)lround(y));
#endif
    return 0;
}

uint64_t blood_ui_input_wheel(int64_t notches) {
    ONE_CALL();
    if (notches == 0 || notches > INPUT_MAX_NOTCHES || notches < -INPUT_MAX_NOTCHES) return 0;
    if (g_wl) return wheel_wayland(g_wl, (int32_t)notches);
#if INPUT_HAS_XTEST
    if (g_x) {
        uint8_t button = notches > 0 ? 5 : 4;
        int64_t n = notches > 0 ? notches : -notches;
        for (int64_t i = 0; i < n; i++) {
            if (!x_fake(XCB_BUTTON_PRESS, button, 0, 0) || !x_fake(XCB_BUTTON_RELEASE, button, 0, 0)) return 0;
        }
        return 1;
    }
#endif
    return 0;
}

uint64_t blood_ui_input_key(uint64_t key) {
    ONE_CALL();
    if (key >= KEY_COUNT) return 0;
    if (g_wl) return key_wayland(g_wl, (uint32_t)key);
#if INPUT_HAS_XTEST
    if (g_x) {
        static const uint32_t sym[KEY_COUNT] = { 0xff50, 0xff54, 0xff56 };
        uint8_t code = x_keycode(sym[key]);
        return code && x_fake(XCB_KEY_PRESS, code, 0, 0) && x_fake(XCB_KEY_RELEASE, code, 0, 0);
    }
#endif
    return 0;
}

// Where the pointer is. X11 only: a Wayland client sees the pointer over its own windows only.
uint64_t blood_ui_input_pointer(double *out, uint64_t out_cap) {
    ONE_CALL();
    if (!g_x || !out || out_cap < 2) return 0;
    xcb_query_pointer_reply_t *r = xcb_query_pointer_reply(g_x, xcb_query_pointer(g_x, g_root), NULL);
    if (!r) return 0;
    bool here = r->same_screen;
    out[0] = r->root_x;
    out[1] = r->root_y;
    free(r);
    return here;
}

#endif // UI_LINUX_HAS_SHELL
