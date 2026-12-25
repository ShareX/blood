// FORK PATCH: #10: read every display into memory (pkg/ui/linux/screen_linux.c).
//
// Wayland: wlr-screencopy where the compositor offers it (Hyprland, Sway and other wlroots
// compositors), else the desktop portal's Screenshot (GNOME, KDE). X11: the root window, split
// by RandR CRTC. Pictures stay in memory and are zeroed before they are freed; the only file is
// the one the portal itself writes, which is removed as soon as it has been read.
//
// The result is held here until blood_ui_screen_free, for each thread on its own.
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "ui_linux.h"
#include <stdint.h>
#include <stddef.h>

#if UI_LINUX_HAS_SHELL
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xcb/xcb.h>
#if __has_include(<xcb/randr.h>)
#include <xcb/randr.h>
#define SCREEN_HAS_RANDR 1
UI_LINUX_DEP_LIB("xcb-randr");
#else
#define SCREEN_HAS_RANDR 0
#endif
// FORK PATCH: #25: composite the X11 mouse pointer when requested.
#if __has_include(<xcb/xfixes.h>)
#include <xcb/xfixes.h>
#define SCREEN_HAS_XFIXES 1
UI_LINUX_DEP_LIB("xcb-xfixes");
#else
#define SCREEN_HAS_XFIXES 0
#endif
#include "third_party/wlr-screencopy-unstable-v1-client-protocol.h"
#include "third_party/xdg-output-unstable-v1-client-protocol.h"
UI_LINUX_DEP_LIB("wayland-client");
UI_LINUX_DEP_LIB("xcb");

#if UI_LINUX_HAS_ATSPI && __has_include(<png.h>)
#define SCREEN_HAS_PORTAL 1
#include <dbus/dbus.h>
#include <png.h>
UI_LINUX_DEP_LIB("dbus-1");
UI_LINUX_DEP_LIB("png16");
#else
#define SCREEN_HAS_PORTAL 0
#endif
#endif // UI_LINUX_HAS_SHELL

// Matches `ScreenInfo` in pkg/ui/window/screen.blood.
typedef struct {
    int32_t  origin_x, origin_y;
    double   width_pt, height_pt, scale;
    uint32_t pixel_w, pixel_h;
} UiScreenInfo;

enum { SCREEN_OK = 0, SCREEN_CANCELLED = 1, SCREEN_DENIED = 2, SCREEN_UNSUPPORTED = 3, SCREEN_UNAVAILABLE = 4 };

#if UI_LINUX_HAS_SHELL

#define SCREEN_MAX 16u
#define SCREEN_MAX_DIM 16384u
#define SCREEN_WAIT_MS 5000

typedef struct {
    UiScreenInfo info;
    char         name[64];
    uint8_t     *rgba;
    const void  *direct; // FORK PATCH: #21: the Output whose buffer still holds this picture, instead of `rgba`
} Shot;

static _Thread_local Shot     g_shot[SCREEN_MAX];
static _Thread_local uint32_t g_shot_n;
static _Thread_local char     g_reason[200];
// FORK PATCH: #17: read only the display under this point, for a caller that reads often.
static _Thread_local bool     g_only;
static _Thread_local int32_t  g_only_x, g_only_y;
// FORK PATCH: #21: ask the compositor to paint the pointer into the picture.
static _Thread_local bool     g_pointer;

static bool wanted(int32_t x, int32_t y, int32_t w, int32_t h) {
    return !g_only || (g_only_x >= x && g_only_y >= y && g_only_x - x < w && g_only_y - y < h);
}

// FORK PATCH: #21: the connection and its buffer stay between reads for a caller that records.
static _Thread_local bool     g_stay;

static void wipe(void *p, size_t n) {
    if (!p) return;
    memset(p, 0, n);
    __asm__ volatile("" : : "r"(p) : "memory"); // keep the store although p is freed next
}

static void shots_free(void) {
    for (uint32_t i = 0; i < SCREEN_MAX; i++) {
        if (g_shot[i].rgba) {
            wipe(g_shot[i].rgba, (size_t)g_shot[i].info.pixel_w * g_shot[i].info.pixel_h * 4u);
            free(g_shot[i].rgba);
        }
        memset(&g_shot[i], 0, sizeof(g_shot[i]));
    }
    g_shot_n = 0;
}

static int unavailable(const char *why) {
    snprintf(g_reason, sizeof(g_reason), "%s", why);
    return SCREEN_UNAVAILABLE;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint8_t *shot_alloc(Shot *sh, uint32_t w, uint32_t h) {
    if (w == 0 || h == 0 || w > SCREEN_MAX_DIM || h > SCREEN_MAX_DIM) return NULL;
    sh->info.pixel_w = w;
    sh->info.pixel_h = h;
    sh->rgba = calloc((size_t)w * h, 4u);
    return sh->rgba;
}

// ---------------------------------------------------------------------------- Wayland

typedef struct Wl Wl;
typedef struct {
    Wl                    *wl;
    struct wl_output      *out;
    struct zxdg_output_v1 *xdg;
    char                   name[64];
    int32_t                gx, gy, mode_w, mode_h, scale, transform;
    int32_t                lx, ly, lw, lh;
    // screencopy frame state
    struct zwlr_screencopy_frame_v1 *frame;
    struct wl_buffer                *buffer;
    void                            *map;
    size_t                           map_len;
    uint32_t                         format, w, h, stride, flags;
    bool                             offered, copying, ready, failed;
    uint32_t                         buf_format, buf_w, buf_h, buf_stride; // what `buffer` was made for
} Output;

struct Wl {
    struct wl_display                 *dpy;
    struct wl_registry                *reg;
    struct wl_shm                     *shm;
    struct zxdg_output_manager_v1     *xdg_mgr;
    struct zwlr_screencopy_manager_v1 *copy_mgr;
    uint32_t                           copy_ver, xdg_ver;
    Output                             out[SCREEN_MAX];
    uint32_t                           n;
    // FORK PATCH: #21: a picture was asked for ahead of its read, for this point and pointer choice.
    bool                               asked, asked_pointer;
    int32_t                            asked_x, asked_y;
};

static void o_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                       int32_t sub, const char *make, const char *model, int32_t transform) {
    (void)o; (void)pw; (void)ph; (void)sub; (void)make; (void)model;
    Output *out = d;
    out->gx = x;
    out->gy = y;
    out->transform = transform;
}
static void o_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
    (void)o; (void)refresh;
    Output *out = d;
    if (flags & WL_OUTPUT_MODE_CURRENT) { out->mode_w = w; out->mode_h = h; }
}
static void o_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void o_scale(void *d, struct wl_output *o, int32_t factor) { (void)o; ((Output *)d)->scale = factor; }
static void o_name(void *d, struct wl_output *o, const char *name) {
    (void)o;
    Output *out = d;
    if (name) snprintf(out->name, sizeof(out->name), "%s", name);
}
static void o_desc(void *d, struct wl_output *o, const char *desc) { (void)d; (void)o; (void)desc; }
static const struct wl_output_listener output_l = {
    .geometry = o_geometry, .mode = o_mode, .done = o_done, .scale = o_scale, .name = o_name, .description = o_desc,
};

static void x_pos(void *d, struct zxdg_output_v1 *x, int32_t px, int32_t py) {
    (void)x;
    Output *out = d;
    out->lx = px;
    out->ly = py;
}
static void x_size(void *d, struct zxdg_output_v1 *x, int32_t w, int32_t h) {
    (void)x;
    Output *out = d;
    out->lw = w;
    out->lh = h;
}
static void x_done(void *d, struct zxdg_output_v1 *x) { (void)d; (void)x; }
static void x_name(void *d, struct zxdg_output_v1 *x, const char *name) {
    (void)x;
    Output *out = d;
    if (name && !out->name[0]) snprintf(out->name, sizeof(out->name), "%s", name);
}
static void x_desc(void *d, struct zxdg_output_v1 *x, const char *desc) { (void)d; (void)x; (void)desc; }
static const struct zxdg_output_v1_listener xoutput_l = {
    .logical_position = x_pos, .logical_size = x_size, .done = x_done, .name = x_name, .description = x_desc,
};

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

static void r_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    Wl *wl = d;
    if (strcmp(iface, wl_shm_interface.name) == 0 && !wl->shm) {
        wl->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && wl->n < SCREEN_MAX) {
        Output *out = &wl->out[wl->n];
        out->wl = wl;
        out->scale = 1;
        out->out = wl_registry_bind(reg, name, &wl_output_interface, min_u32(ver, 4));
        if (out->out) {
            wl_output_add_listener(out->out, &output_l, out);
            wl->n++;
        }
    } else if (strcmp(iface, zxdg_output_manager_v1_interface.name) == 0 && !wl->xdg_mgr) {
        wl->xdg_ver = min_u32(ver, 3);
        wl->xdg_mgr = wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, wl->xdg_ver);
    } else if (strcmp(iface, zwlr_screencopy_manager_v1_interface.name) == 0 && !wl->copy_mgr) {
        wl->copy_ver = min_u32(ver, 3);
        wl->copy_mgr = wl_registry_bind(reg, name, &zwlr_screencopy_manager_v1_interface, wl->copy_ver);
    }
}
static void r_remove(void *d, struct wl_registry *reg, uint32_t name) { (void)d; (void)reg; (void)name; }
static const struct wl_registry_listener registry_l = { .global = r_global, .global_remove = r_remove };

// Waits for the compositor and dispatches what it sent. False when the connection failed or
// `deadline` passed, so a stalled compositor cannot hang the caller.
static bool wl_step(struct wl_display *dpy, uint64_t deadline) {
    if (wl_display_prepare_read(dpy) != 0) return wl_display_dispatch_pending(dpy) >= 0;
    if (wl_display_flush(dpy) < 0 && errno != EAGAIN) { wl_display_cancel_read(dpy); return false; }
    uint64_t t = now_ms();
    struct pollfd p = { .fd = wl_display_get_fd(dpy), .events = POLLIN };
    int got = t < deadline ? poll(&p, 1, (int)(deadline - t)) : 0;
    if (got <= 0) {
        bool again = got < 0 && errno == EINTR;
        wl_display_cancel_read(dpy);
        return again;
    }
    return wl_display_read_events(dpy) >= 0 && wl_display_dispatch_pending(dpy) >= 0;
}

static bool wl_pump(struct wl_display *dpy, const bool *done, uint64_t deadline) {
    while (!*done) {
        if (!wl_step(dpy, deadline)) return false;
    }
    return true;
}

static void sync_done(void *d, struct wl_callback *cb, uint32_t serial) {
    (void)cb; (void)serial;
    *(bool *)d = true;
}
static const struct wl_callback_listener sync_l = { .done = sync_done };

static bool wl_sync(Wl *wl, uint64_t deadline) {
    bool done = false;
    struct wl_callback *cb = wl_display_sync(wl->dpy);
    if (!cb) return false;
    wl_callback_add_listener(cb, &sync_l, &done);
    bool ok = wl_pump(wl->dpy, &done, deadline);
    wl_callback_destroy(cb);
    return ok;
}

static void buffer_drop(Output *o) {
    if (o->buffer) wl_buffer_destroy(o->buffer);
    if (o->map) {
        wipe(o->map, o->map_len);
        munmap(o->map, o->map_len);
    }
    o->buffer = NULL;
    o->map = NULL;
    o->map_len = 0;
}

static void wl_close(Wl *wl) {
    for (uint32_t i = 0; i < wl->n; i++) {
        Output *o = &wl->out[i];
        if (o->frame) zwlr_screencopy_frame_v1_destroy(o->frame);
        buffer_drop(o);
        if (o->xdg) zxdg_output_v1_destroy(o->xdg);
        if (o->out) wl_output_destroy(o->out);
    }
    if (wl->copy_mgr) zwlr_screencopy_manager_v1_destroy(wl->copy_mgr);
    if (wl->xdg_mgr) zxdg_output_manager_v1_destroy(wl->xdg_mgr);
    if (wl->shm) wl_shm_destroy(wl->shm);
    if (wl->reg) wl_registry_destroy(wl->reg);
    if (wl->dpy) wl_display_disconnect(wl->dpy);
}

static bool rotated(int32_t transform) { return (transform & 1) != 0; }

// Fills the logical geometry of an output that xdg-output did not describe.
static void output_logical(Output *o) {
    if (o->lw > 0 && o->lh > 0) return;
    int32_t s = o->scale > 0 ? o->scale : 1;
    o->lx = o->gx;
    o->ly = o->gy;
    o->lw = (rotated(o->transform) ? o->mode_h : o->mode_w) / s;
    o->lh = (rotated(o->transform) ? o->mode_w : o->mode_h) / s;
}

static void shot_geometry(Shot *sh, const Output *o, uint32_t index) {
    sh->info.origin_x = o->lx;
    sh->info.origin_y = o->ly;
    sh->info.width_pt = o->lw;
    sh->info.height_pt = o->lh;
    if (o->name[0]) snprintf(sh->name, sizeof(sh->name), "%s", o->name);
    else snprintf(sh->name, sizeof(sh->name), "display-%u", index);
}

// Bytes per pixel of the shm formats compositors hand to screencopy; 0 when not handled.
static uint32_t format_bpp(uint32_t f) {
    switch (f) {
        case WL_SHM_FORMAT_ARGB8888: case WL_SHM_FORMAT_XRGB8888:
        case WL_SHM_FORMAT_ABGR8888: case WL_SHM_FORMAT_XBGR8888:
        case WL_SHM_FORMAT_XRGB2101010: case WL_SHM_FORMAT_ARGB2101010:
        case WL_SHM_FORMAT_XBGR2101010: case WL_SHM_FORMAT_ABGR2101010: return 4;
        case WL_SHM_FORMAT_BGR888: case WL_SHM_FORMAT_RGB888: return 3;
        default: return 0;
    }
}

static void to_rgba(uint32_t f, const uint8_t *p, uint8_t *d) {
    switch (f) {
        case WL_SHM_FORMAT_ARGB8888: case WL_SHM_FORMAT_XRGB8888: case WL_SHM_FORMAT_RGB888:
            d[0] = p[2]; d[1] = p[1]; d[2] = p[0];
            break;
        case WL_SHM_FORMAT_ABGR8888: case WL_SHM_FORMAT_XBGR8888: case WL_SHM_FORMAT_BGR888:
            d[0] = p[0]; d[1] = p[1]; d[2] = p[2];
            break;
        default: {
            uint32_t v;
            memcpy(&v, p, 4);
            uint8_t hi = (uint8_t)((v >> 22) & 0xffu), mid = (uint8_t)((v >> 12) & 0xffu), lo = (uint8_t)((v >> 2) & 0xffu);
            bool bgr = f == WL_SHM_FORMAT_XBGR2101010 || f == WL_SHM_FORMAT_ABGR2101010;
            d[0] = bgr ? lo : hi;
            d[1] = mid;
            d[2] = bgr ? hi : lo;
            break;
        }
    }
    d[3] = 255;
}

static void frame_copy(Output *o) {
    if (o->copying || o->failed) return;
    uint32_t bpp = format_bpp(o->format);
    if (!o->offered || !bpp || o->w == 0 || o->h == 0 || o->w > SCREEN_MAX_DIM || o->h > SCREEN_MAX_DIM ||
        o->stride < o->w * bpp || o->stride > SCREEN_MAX_DIM * 4u) {
        o->failed = true;
        return;
    }
    // FORK PATCH: #21: the buffer of the read before, when the picture still has the same shape.
    if (o->buffer && o->map && o->buf_format == o->format && o->buf_w == o->w && o->buf_h == o->h && o->buf_stride == o->stride) {
        o->copying = true;
        zwlr_screencopy_frame_v1_copy(o->frame, o->buffer);
        return;
    }
    buffer_drop(o);
    o->map_len = (size_t)o->stride * o->h;
    // Anonymous memory: no path, gone with the descriptor.
    int fd = (int)syscall(SYS_memfd_create, "blood-screen", 1u /* MFD_CLOEXEC */);
    if (fd < 0 || ftruncate(fd, (off_t)o->map_len) != 0) {
        if (fd >= 0) close(fd);
        o->failed = true;
        return;
    }
    void *map = mmap(NULL, o->map_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) { close(fd); o->failed = true; return; }
    o->map = map;
    struct wl_shm_pool *pool = wl_shm_create_pool(o->wl->shm, fd, (int32_t)o->map_len);
    if (pool) {
        o->buffer = wl_shm_pool_create_buffer(pool, 0, (int32_t)o->w, (int32_t)o->h, (int32_t)o->stride, o->format);
        wl_shm_pool_destroy(pool);
    }
    close(fd);
    if (!o->buffer) { o->failed = true; return; }
    o->buf_format = o->format;
    o->buf_w = o->w;
    o->buf_h = o->h;
    o->buf_stride = o->stride;
    o->copying = true;
    zwlr_screencopy_frame_v1_copy(o->frame, o->buffer);
}

static void f_buffer(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t format, uint32_t w, uint32_t h, uint32_t stride) {
    Output *o = d;
    // The copy already uses the accepted layout; a later offer must not change what is read back.
    if (o->copying || o->failed) return;
    if (o->offered && format_bpp(o->format) && !format_bpp(format)) return;
    o->format = format;
    o->w = w;
    o->h = h;
    o->stride = stride;
    o->offered = true;
    if (zwlr_screencopy_frame_v1_get_version(f) < 3) frame_copy(o);
}
static void f_flags(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t flags) { (void)f; ((Output *)d)->flags = flags; }
static void f_ready(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t hi, uint32_t lo, uint32_t ns) {
    (void)f; (void)hi; (void)lo; (void)ns;
    Output *o = d;
    if (o->copying && o->map) o->ready = true;
    else o->failed = true;
}
static void f_failed(void *d, struct zwlr_screencopy_frame_v1 *f) { (void)f; ((Output *)d)->failed = true; }
static void f_damage(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)d; (void)f; (void)x; (void)y; (void)w; (void)h;
}
static void f_dmabuf(void *d, struct zwlr_screencopy_frame_v1 *f, uint32_t format, uint32_t w, uint32_t h) {
    (void)d; (void)f; (void)format; (void)w; (void)h;
}
static void f_buffer_done(void *d, struct zwlr_screencopy_frame_v1 *f) { (void)f; frame_copy(d); }
static const struct zwlr_screencopy_frame_v1_listener frame_l = {
    .buffer = f_buffer, .flags = f_flags, .ready = f_ready, .failed = f_failed,
    .damage = f_damage, .linux_dmabuf = f_dmabuf, .buffer_done = f_buffer_done,
};

// FORK PATCH: #21: an upright picture whose pixels need only their colors swapped.
static bool plain(const Output *o) {
    return o->transform == 0 && (o->format == WL_SHM_FORMAT_ARGB8888 || o->format == WL_SHM_FORMAT_XRGB8888);
}

// Row `y` of a plain picture from pixel `x` on, as RGBA.
static void plain_row(const Output *o, uint32_t x, uint32_t y, uint32_t n, uint8_t *restrict to) {
    bool inverted = (o->flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
    const uint8_t *restrict from = (const uint8_t *)o->map + (size_t)(inverted ? o->h - 1 - y : y) * o->stride + (size_t)x * 4u;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v;
        memcpy(&v, from + (size_t)i * 4u, 4);
        v = 0xff000000u | ((v & 0xffu) << 16) | (v & 0xff00u) | ((v >> 16) & 0xffu);
        memcpy(to + (size_t)i * 4u, &v, 4);
    }
}

// The copied buffer is in the output's scan-out orientation; `transform` turns it upright.
static bool upright(Shot *sh, const Output *o) {
    uint32_t sw = o->w, sh_h = o->h;
    uint32_t dw = rotated(o->transform) ? sh_h : sw;
    uint32_t dh = rotated(o->transform) ? sw : sh_h;
    uint32_t bpp = format_bpp(o->format);
    if (!o->map || !bpp || o->stride < sw * bpp || (size_t)o->stride * sh_h > o->map_len) return false;
    if (!shot_alloc(sh, dw, dh)) return false;
    bool inverted = (o->flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
    // FORK PATCH: #21: the usual case without a call for each pixel, fast enough for a recording.
    if (plain(o)) {
        for (uint32_t y = 0; y < dh; y++) plain_row(o, 0, y, dw, sh->rgba + (size_t)y * dw * 4u);
        return true;
    }
    for (uint32_t y = 0; y < dh; y++) {
        for (uint32_t x = 0; x < dw; x++) {
            uint32_t fx = (o->transform & 4) ? dw - 1 - x : x;
            uint32_t u, v;
            switch (o->transform & 3) {
                case 1:  u = y;          v = sh_h - 1 - fx; break;
                case 2:  u = sw - 1 - fx; v = sh_h - 1 - y;  break;
                case 3:  u = sw - 1 - y;  v = fx;            break;
                default: u = fx;         v = y;             break;
            }
            if (inverted) v = sh_h - 1 - v;
            to_rgba(o->format, (const uint8_t *)o->map + (size_t)v * o->stride + (size_t)u * bpp,
                    sh->rgba + ((size_t)y * dw + x) * 4u);
        }
    }
    return true;
}

// Asks for a picture of every wanted display.
static bool ask_frames(Wl *wl) {
    for (uint32_t i = 0; i < wl->n; i++) {
        Output *o = &wl->out[i];
        // FORK PATCH: #21: a kept connection still has the state of the read before.
        if (o->frame) zwlr_screencopy_frame_v1_destroy(o->frame);
        o->frame = NULL;
        o->offered = o->copying = o->ready = o->failed = false;
        o->flags = 0;
        if (!wanted(o->lx, o->ly, o->lw, o->lh)) continue;
        o->frame = zwlr_screencopy_manager_v1_capture_output(wl->copy_mgr, g_pointer ? 1 : 0, o->out);
        if (!o->frame) return false;
        zwlr_screencopy_frame_v1_add_listener(o->frame, &frame_l, o);
    }
    return true;
}

// FORK PATCH: #21: asks for the next picture now, so the compositor copies while the caller works.
static void ask_ahead(Wl *wl, int32_t x, int32_t y, bool pointer) {
    uint64_t deadline = now_ms() + SCREEN_WAIT_MS;
    g_only = true;
    g_only_x = wl->asked_x = x;
    g_only_y = wl->asked_y = y;
    g_pointer = wl->asked_pointer = pointer;
    wl->asked = ask_frames(wl);
    g_only = g_pointer = false;
    // The compositor names the layout first; the copy starts with the answer to that.
    for (uint32_t i = 0; wl->asked && i < wl->n; i++) {
        Output *o = &wl->out[i];
        while (o->frame && !o->copying && !o->failed) {
            if (!wl_step(wl->dpy, deadline)) { wl->asked = false; return; }
        }
    }
    wl_display_flush(wl->dpy);
}

static int read_screencopy(Wl *wl) {
    uint64_t deadline = now_ms() + SCREEN_WAIT_MS;
    bool asked = wl->asked && g_only && wl->asked_x == g_only_x && wl->asked_y == g_only_y && wl->asked_pointer == g_pointer;
    wl->asked = false;
    if (!asked && !ask_frames(wl)) return unavailable("could not ask the compositor for a screen picture");
    for (;;) {
        bool all = true;
        for (uint32_t i = 0; i < wl->n; i++) {
            Output *o = &wl->out[i];
            if (!o->frame) continue;
            if (o->failed) return unavailable("the compositor could not copy a display (off, or capture not permitted)");
            if (!o->ready) all = false;
        }
        if (all) break;
        if (!wl_step(wl->dpy, deadline)) return unavailable("the compositor did not deliver the screen picture in time");
    }
    for (uint32_t i = 0; i < wl->n; i++) {
        if (!wl->out[i].frame) continue;
        // The layout can change while the copy runs.
        if (wl->out[i].lw <= 0 || wl->out[i].lh <= 0) return unavailable("a display reports no size");
        Shot *sh = &g_shot[g_shot_n];
        shot_geometry(sh, &wl->out[i], i);
        const Output *o = &wl->out[i];
        if (g_stay && plain(o) && o->map && o->w > 0 && o->h > 0 && o->w <= SCREEN_MAX_DIM && o->h <= SCREEN_MAX_DIM &&
            o->stride >= o->w * 4u && (size_t)o->stride * o->h <= o->map_len) {
            sh->direct = o;
            sh->info.pixel_w = o->w;
            sh->info.pixel_h = o->h;
        } else if (!upright(sh, o)) return unavailable("not enough memory for the screen picture");
        sh->info.scale = (double)sh->info.pixel_w / sh->info.width_pt;
        g_shot_n++;
    }
    return g_shot_n > 0 ? SCREEN_OK : unavailable("no display is there");
}

// ---------------------------------------------------------------------------- Portal

#if SCREEN_HAS_PORTAL
#define PORTAL_WAIT_MS 60000 // the portal may ask the user first
#define PORTAL_MAX_FILE (512u * 1024u * 1024u)
#define PORTAL_MAX_PIXELS (256u * 1024u * 1024u)

static int portal_error(DBusError *e) {
    int status;
    if (dbus_error_has_name(e, DBUS_ERROR_ACCESS_DENIED) || (e->name && strstr(e->name, "NotAllowed"))) {
        status = SCREEN_DENIED;
    } else if (dbus_error_has_name(e, DBUS_ERROR_SERVICE_UNKNOWN) || dbus_error_has_name(e, DBUS_ERROR_UNKNOWN_METHOD) ||
               dbus_error_has_name(e, DBUS_ERROR_UNKNOWN_INTERFACE) || dbus_error_has_name(e, DBUS_ERROR_UNKNOWN_OBJECT)) {
        status = SCREEN_UNSUPPORTED;
    } else {
        status = unavailable("the desktop portal did not answer the screenshot request");
    }
    dbus_error_free(e);
    return status;
}

static void dict_entry(DBusMessageIter *dict, const char *key, int type, const char *sig, const void *value) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, sig, &var);
    dbus_message_iter_append_basic(&var, type, value);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool uri_to_path(const char *uri, char *out, size_t cap) {
    if (strncmp(uri, "file://", 7) != 0) return false;
    const char *p = uri + 7;
    if (strncmp(p, "localhost/", 10) == 0) p += 9;
    if (*p != '/') return false;
    size_t n = 0;
    while (*p) {
        char c = *p++;
        if (c == '%') {
            int a = hex_val(p[0]), b = a < 0 ? -1 : hex_val(p[1]);
            if (b < 0) return false;
            c = (char)(a * 16 + b);
            p += 2;
            if (!c) return false;
        }
        if (n + 1 >= cap) return false;
        out[n++] = c;
    }
    out[n] = 0;
    return true;
}

// Parses the Response signal: status, and the file URI on success.
static int portal_response(DBusMessage *m, char *uri, size_t cap) {
    DBusMessageIter it, dict;
    uint32_t code = 2;
    if (!dbus_message_iter_init(m, &it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_UINT32)
        return unavailable("the desktop portal sent a malformed answer");
    dbus_message_iter_get_basic(&it, &code);
    if (code == 1) return SCREEN_CANCELLED;
    if (code != 0) return SCREEN_DENIED;
    if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY)
        return unavailable("the desktop portal sent a malformed answer");
    dbus_message_iter_recurse(&it, &dict);
    for (; dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&dict)) {
        DBusMessageIter entry, var;
        const char *key = NULL, *value = NULL;
        dbus_message_iter_recurse(&dict, &entry);
        if (dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_STRING) continue;
        dbus_message_iter_get_basic(&entry, &key);
        if (!dbus_message_iter_next(&entry) || dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT) continue;
        dbus_message_iter_recurse(&entry, &var);
        if (!key || strcmp(key, "uri") != 0 || dbus_message_iter_get_arg_type(&var) != DBUS_TYPE_STRING) continue;
        dbus_message_iter_get_basic(&var, &value);
        if (!value || strlen(value) >= cap) break;
        snprintf(uri, cap, "%s", value);
        return SCREEN_OK;
    }
    return unavailable("the desktop portal returned no screenshot");
}

static int portal_request(char *uri, size_t cap) {
    DBusError e;
    dbus_error_init(&e);
    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, &e);
    if (!bus) {
        dbus_error_free(&e);
        return SCREEN_UNSUPPORTED;
    }
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    int status = -1;
    char token[64], sender[128], path[256];
    snprintf(token, sizeof(token), "blood%ld_%llu", (long)getpid(), (unsigned long long)now_ms());
    const char *unique = dbus_bus_get_unique_name(bus);
    snprintf(sender, sizeof(sender), "%s", unique && unique[0] == ':' ? unique + 1 : "");
    for (char *p = sender; *p; p++) if (*p == '.') *p = '_';
    snprintf(path, sizeof(path), "/org/freedesktop/portal/desktop/request/%s/%s", sender, token);
    // Listen before asking, so a fast answer cannot be missed.
    dbus_bus_add_match(bus, "type='signal',interface='org.freedesktop.portal.Request',member='Response'", &e);
    if (dbus_error_is_set(&e)) status = portal_error(&e);

    DBusMessage *call = NULL, *reply = NULL;
    if (status < 0) {
        call = dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                            "org.freedesktop.portal.Screenshot", "Screenshot");
        if (!call) status = unavailable("not enough memory for the portal request");
    }
    if (status < 0) {
        DBusMessageIter it, dict;
        const char *parent = "", *tok = token;
        dbus_bool_t interactive = FALSE;
        dbus_message_iter_init_append(call, &it);
        dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &parent);
        dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
        dict_entry(&dict, "handle_token", DBUS_TYPE_STRING, "s", &tok);
        dict_entry(&dict, "interactive", DBUS_TYPE_BOOLEAN, "b", &interactive);
        dbus_message_iter_close_container(&it, &dict);
        reply = dbus_connection_send_with_reply_and_block(bus, call, SCREEN_WAIT_MS * 3, &e);
        if (!reply) status = portal_error(&e);
    }
    if (status < 0) {
        const char *got = NULL;
        if (dbus_message_get_args(reply, NULL, DBUS_TYPE_OBJECT_PATH, &got, DBUS_TYPE_INVALID) && got)
            snprintf(path, sizeof(path), "%s", got);
    }
    uint64_t deadline = now_ms() + PORTAL_WAIT_MS;
    while (status < 0) {
        DBusMessage *m = dbus_connection_pop_message(bus);
        if (m) {
            const char *from = dbus_message_get_path(m);
            if (dbus_message_is_signal(m, "org.freedesktop.portal.Request", "Response") && from && strcmp(from, path) == 0)
                status = portal_response(m, uri, cap);
            dbus_message_unref(m);
        } else if (now_ms() >= deadline) {
            DBusMessage *stop = dbus_message_new_method_call("org.freedesktop.portal.Desktop", path,
                                                             "org.freedesktop.portal.Request", "Close");
            if (stop) {
                dbus_connection_send(bus, stop, NULL);
                dbus_connection_flush(bus);
                dbus_message_unref(stop);
            }
            status = unavailable("no answer to the screenshot request within 60 seconds");
        } else if (!dbus_connection_read_write(bus, 100)) {
            status = unavailable("lost the session bus while waiting for the screenshot");
        }
    }
    if (reply) dbus_message_unref(reply);
    if (call) dbus_message_unref(call);
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    return status;
}

// Reads the portal's file into memory. It is removed only when this request made it: our own
// regular file, not linked elsewhere, last written after `since`.
static uint8_t *take_file(const char *path, const struct timespec *since, size_t *len) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return NULL;
    struct stat st;
    uint8_t *data = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && (uint64_t)st.st_size <= PORTAL_MAX_FILE) {
        data = malloc((size_t)st.st_size);
        size_t got = 0;
        while (data && got < (size_t)st.st_size) {
            ssize_t n = read(fd, data + got, (size_t)st.st_size - got);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                wipe(data, got);
                free(data);
                data = NULL;
                break;
            }
            got += (size_t)n;
        }
        *len = got;
        bool fresh = st.st_mtim.tv_sec > since->tv_sec ||
                     (st.st_mtim.tv_sec == since->tv_sec && st.st_mtim.tv_nsec >= since->tv_nsec);
        struct stat again;
        if (fresh && st.st_uid == getuid() && st.st_nlink == 1 && lstat(path, &again) == 0 &&
            again.st_ino == st.st_ino && again.st_dev == st.st_dev) {
            (void)unlink(path);
        }
    }
    close(fd);
    return data;
}

// The portal gives one picture of the whole desktop; cut it into the displays.
static int split_desktop(Wl *wl, const uint8_t *all, uint32_t w, uint32_t h) {
    int32_t x0 = wl->out[0].lx, y0 = wl->out[0].ly, x1 = x0, y1 = y0;
    for (uint32_t i = 0; i < wl->n; i++) {
        const Output *o = &wl->out[i];
        if (o->lx < x0) x0 = o->lx;
        if (o->ly < y0) y0 = o->ly;
        if (o->lx + o->lw > x1) x1 = o->lx + o->lw;
        if (o->ly + o->lh > y1) y1 = o->ly + o->lh;
    }
    if (x1 <= x0 || y1 <= y0) return unavailable("the display layout is empty");
    double k = (double)w / (double)(x1 - x0);
    if (fabs((double)(y1 - y0) * k - (double)h) > 2.0) return unavailable("the screenshot does not match the display layout");
    for (uint32_t i = 0; i < wl->n; i++) {
        const Output *o = &wl->out[i];
        Shot *sh = &g_shot[i];
        long px = lround((o->lx - x0) * k), py = lround((o->ly - y0) * k);
        long pw = lround(o->lw * k), ph = lround(o->lh * k);
        if (px < 0 || py < 0 || px >= (long)w || py >= (long)h) return unavailable("the screenshot does not match the display layout");
        if (pw > (long)w - px) pw = (long)w - px;
        if (ph > (long)h - py) ph = (long)h - py;
        shot_geometry(sh, o, i);
        if (pw <= 0 || ph <= 0 || !shot_alloc(sh, (uint32_t)pw, (uint32_t)ph))
            return unavailable("not enough memory for the screen picture");
        for (long row = 0; row < ph; row++) {
            uint8_t *d = sh->rgba + (size_t)row * (size_t)pw * 4u;
            memcpy(d, all + ((size_t)(py + row) * w + (size_t)px) * 4u, (size_t)pw * 4u);
            for (long col = 0; col < pw; col++) d[col * 4 + 3] = 255;
        }
        sh->info.scale = (double)pw / (double)o->lw;
        g_shot_n = i + 1;
    }
    return SCREEN_OK;
}

static int read_portal(Wl *wl) {
    struct timespec since;
    clock_gettime(CLOCK_REALTIME, &since);
    since.tv_sec -= 1; // file timestamps use the coarse clock
    char uri[4096], path[4096];
    int status = portal_request(uri, sizeof(uri));
    if (status != SCREEN_OK) return status;
    if (!uri_to_path(uri, path, sizeof(path))) return unavailable("the desktop portal returned no local file");
    size_t len = 0;
    uint8_t *file = take_file(path, &since, &len);
    if (!file) return unavailable("could not read the portal screenshot");
    png_image img;
    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    uint8_t *all = NULL;
    size_t all_len = 0;
    status = unavailable("could not decode the portal screenshot");
    if (png_image_begin_read_from_memory(&img, file, len) && img.width > 0 && img.height > 0 &&
        img.width <= SCREEN_MAX_DIM * 2u && img.height <= SCREEN_MAX_DIM * 2u &&
        (uint64_t)img.width * img.height <= PORTAL_MAX_PIXELS) {
        img.format = PNG_FORMAT_RGBA;
        all_len = (size_t)img.width * img.height * 4u;
        all = malloc(all_len);
        if (all && png_image_finish_read(&img, NULL, all, 0, NULL)) status = split_desktop(wl, all, img.width, img.height);
    }
    png_image_free(&img);
    wipe(all, all_len);
    free(all);
    wipe(file, len);
    free(file);
    return status;
}
#endif // SCREEN_HAS_PORTAL

static _Thread_local Wl *g_kept;

static void kept_close(void) {
    if (!g_kept) return;
    wl_close(g_kept);
    free(g_kept);
    g_kept = NULL;
}

static int read_wayland(void) {
    if (g_stay && g_kept) {
        int kept = read_screencopy(g_kept);
        if (kept != SCREEN_OK) {
            shots_free();
            kept_close(); // the next read connects again
        }
        return kept;
    }
    Wl *wl = calloc(1, sizeof(*wl));
    if (!wl) return unavailable("not enough memory");
    int status = -1;
    uint64_t deadline = now_ms() + SCREEN_WAIT_MS;
    wl->dpy = wl_display_connect(NULL);
    if (!wl->dpy) status = unavailable("cannot connect to the Wayland display");
    if (status < 0) {
        wl->reg = wl_display_get_registry(wl->dpy);
        if (!wl->reg || wl_registry_add_listener(wl->reg, &registry_l, wl) < 0 || !wl_sync(wl, deadline) || !wl_sync(wl, deadline))
            status = unavailable("the Wayland compositor did not answer");
    }
    if (status < 0 && wl->n == 0) status = unavailable("no display is connected");
    if (status < 0) {
        if (wl->xdg_mgr) {
            for (uint32_t i = 0; i < wl->n; i++) {
                wl->out[i].xdg = zxdg_output_manager_v1_get_xdg_output(wl->xdg_mgr, wl->out[i].out);
                if (wl->out[i].xdg) zxdg_output_v1_add_listener(wl->out[i].xdg, &xoutput_l, &wl->out[i]);
            }
            if (!wl_sync(wl, deadline)) status = unavailable("the Wayland compositor did not answer");
        }
        for (uint32_t i = 0; i < wl->n; i++) output_logical(&wl->out[i]);
        for (uint32_t i = 0; status < 0 && i < wl->n; i++) {
            if (wl->out[i].lw <= 0 || wl->out[i].lh <= 0) status = unavailable("a display reports no size");
        }
    }
    if (status < 0) {
        if (wl->copy_mgr && wl->shm) status = read_screencopy(wl);
        else {
#if SCREEN_HAS_PORTAL
            status = read_portal(wl);
#else
            status = SCREEN_UNSUPPORTED;
#endif
        }
    }
    if (g_stay && status == SCREEN_OK && wl->copy_mgr && wl->shm) {
        g_kept = wl;
        return status;
    }
    wl_close(wl);
    free(wl);
    return status;
}

// ---------------------------------------------------------------------------- X11

static uint8_t channel(uint32_t v, uint32_t mask) {
    if (!mask) return 0;
    uint32_t shift = (uint32_t)__builtin_ctz(mask), max = mask >> shift;
    return (uint8_t)((((v & mask) >> shift) * 255u + max / 2u) / max);
}

static int x11_grab(xcb_connection_t *c, const xcb_screen_t *scr, Shot *sh, int32_t x, int32_t y, uint32_t w, uint32_t h) {
    const xcb_setup_t *setup = xcb_get_setup(c);
    uint32_t red = 0, green = 0, blue = 0, bpp = 0, pad = 32;
    for (xcb_depth_iterator_t d = xcb_screen_allowed_depths_iterator(scr); d.rem; xcb_depth_next(&d)) {
        for (xcb_visualtype_iterator_t v = xcb_depth_visuals_iterator(d.data); v.rem; xcb_visualtype_next(&v)) {
            if (v.data->visual_id == scr->root_visual &&
                (v.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR || v.data->_class == XCB_VISUAL_CLASS_DIRECT_COLOR)) {
                red = v.data->red_mask;
                green = v.data->green_mask;
                blue = v.data->blue_mask;
            }
        }
    }
    for (xcb_format_iterator_t f = xcb_setup_pixmap_formats_iterator(setup); f.rem; xcb_format_next(&f)) {
        if (f.data->depth == scr->root_depth) {
            bpp = f.data->bits_per_pixel;
            pad = f.data->scanline_pad;
        }
    }
    if (!red || !green || !blue || (bpp != 16 && bpp != 24 && bpp != 32) || (pad != 8 && pad != 16 && pad != 32))
        return unavailable("this X screen's color format is not handled");
    xcb_generic_error_t *err = NULL;
    xcb_get_image_reply_t *img = xcb_get_image_reply(c, xcb_get_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP, scr->root,
        (int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h, ~0u), &err);
    if (!img) {
        bool refused = err && err->error_code == XCB_ACCESS;
        free(err);
        return refused ? SCREEN_DENIED : unavailable("the X server would not return the screen contents");
    }
    size_t stride = (((size_t)w * bpp + pad - 1) / pad) * (pad / 8u);
    size_t len = (size_t)xcb_get_image_data_length(img);
    uint8_t *data = xcb_get_image_data(img);
    int status = SCREEN_OK;
    if (len < stride * h) status = unavailable("the X server returned a short picture");
    else if (!shot_alloc(sh, w, h)) status = unavailable("not enough memory for the screen picture");
    else {
        bool msb = setup->image_byte_order == XCB_IMAGE_ORDER_MSB_FIRST;
        uint32_t bytes = bpp / 8u;
        for (uint32_t row = 0; row < h; row++) {
            for (uint32_t col = 0; col < w; col++) {
                const uint8_t *p = data + row * stride + (size_t)col * bytes;
                uint32_t v = 0;
                for (uint32_t b = 0; b < bytes; b++) v |= (uint32_t)p[b] << (8u * (msb ? bytes - 1 - b : b));
                uint8_t *d = sh->rgba + ((size_t)row * w + col) * 4u;
                d[0] = channel(v, red);
                d[1] = channel(v, green);
                d[2] = channel(v, blue);
                d[3] = 255;
            }
        }
    }
    wipe(data, len);
    free(img);
    return status;
}

static int x11_add(xcb_connection_t *c, const xcb_screen_t *scr, const char *name,
                   int32_t x, int32_t y, uint32_t w, uint32_t h) {
    Shot *sh = &g_shot[g_shot_n];
    sh->info.origin_x = x;
    sh->info.origin_y = y;
    sh->info.width_pt = w;
    sh->info.height_pt = h;
    sh->info.scale = 1.0; // Blood's X11 host works in pixels
    snprintf(sh->name, sizeof(sh->name), "%s", name);
    int status = x11_grab(c, scr, sh, x, y, w, h);
    if (status == SCREEN_OK) g_shot_n++;
    return status;
}

// FORK PATCH: #25: alpha-blend a premultiplied ARGB32 cursor onto an opaque RGBA display picture.
static void blend_argb_cursor(
    uint8_t *dst_rgba, uint32_t dw, uint32_t dh,
    int32_t dx, int32_t dy,
    const uint32_t *cursor_argb, uint32_t cw, uint32_t ch
) {
    if (!dst_rgba || !cursor_argb || dw == 0 || dh == 0 || cw == 0 || ch == 0) return;
    for (uint32_t sy = 0; sy < ch; sy++) {
        int32_t ty = dy + (int32_t)sy;
        if (ty < 0 || (uint32_t)ty >= dh) continue;
        for (uint32_t sx = 0; sx < cw; sx++) {
            int32_t tx = dx + (int32_t)sx;
            if (tx < 0 || (uint32_t)tx >= dw) continue;
            uint32_t p = cursor_argb[(size_t)sy * cw + sx];
            uint32_t a = (p >> 24) & 0xffu;
            if (a == 0u) continue;
            uint32_t sr = (p >> 16) & 0xffu;
            uint32_t sg = (p >> 8) & 0xffu;
            uint32_t sb = p & 0xffu;
            uint8_t *d = dst_rgba + ((size_t)(uint32_t)ty * dw + (uint32_t)tx) * 4u;
            if (a == 255u) {
                d[0] = (uint8_t)sr;
                d[1] = (uint8_t)sg;
                d[2] = (uint8_t)sb;
                d[3] = 255u;
            } else {
                uint32_t inv = 255u - a;
                uint32_t r = sr + ((uint32_t)d[0] * inv + 127u) / 255u;
                uint32_t g = sg + ((uint32_t)d[1] * inv + 127u) / 255u;
                uint32_t b = sb + ((uint32_t)d[2] * inv + 127u) / 255u;
                d[0] = (uint8_t)(r > 255u ? 255u : r);
                d[1] = (uint8_t)(g > 255u ? 255u : g);
                d[2] = (uint8_t)(b > 255u ? 255u : b);
                d[3] = 255u;
            }
        }
    }
}

#if SCREEN_HAS_XFIXES
static void x11_paint_cursor(xcb_connection_t *c) {
    const xcb_query_extension_reply_t *ext = xcb_get_extension_data(c, &xcb_xfixes_id);
    if (!ext || !ext->present) return;
    xcb_xfixes_query_version_reply_t *ver = xcb_xfixes_query_version_reply(
        c, xcb_xfixes_query_version(c, 4, 0), NULL);
    if (!ver) return;
    free(ver);
    xcb_xfixes_get_cursor_image_reply_t *cur = xcb_xfixes_get_cursor_image_reply(
        c, xcb_xfixes_get_cursor_image(c), NULL);
    if (!cur) return;
    uint32_t cw = cur->width, ch = cur->height;
    int len = xcb_xfixes_get_cursor_image_cursor_image_length(cur);
    const uint32_t *pix = xcb_xfixes_get_cursor_image_cursor_image(cur);
    if (pix && cw > 0 && ch > 0 && len > 0 && (uint64_t)cw * ch <= (uint64_t)len) {
        int32_t cx = (int32_t)cur->x - (int32_t)cur->xhot;
        int32_t cy = (int32_t)cur->y - (int32_t)cur->yhot;
        for (uint32_t i = 0; i < g_shot_n; i++) {
            Shot *sh = &g_shot[i];
            if (!sh->rgba) continue;
            blend_argb_cursor(
                sh->rgba, sh->info.pixel_w, sh->info.pixel_h,
                cx - sh->info.origin_x, cy - sh->info.origin_y,
                pix, cw, ch
            );
        }
    }
    free(cur);
}
#endif

static int read_x11(void) {
    int screen_no = 0;
    xcb_connection_t *c = xcb_connect(NULL, &screen_no);
    if (xcb_connection_has_error(c)) {
        xcb_disconnect(c);
        return unavailable("cannot connect to the X display");
    }
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
    for (int i = 0; i < screen_no && it.rem; i++) xcb_screen_next(&it);
    if (!it.rem) {
        xcb_disconnect(c);
        return unavailable("the X display has no screen");
    }
    const xcb_screen_t *scr = it.data;
    int status = SCREEN_OK;
#if SCREEN_HAS_RANDR
    // Same order as the window host's x11_query_monitors, so indices name the same display.
    xcb_randr_get_screen_resources_current_reply_t *sr = xcb_randr_get_screen_resources_current_reply(
        c, xcb_randr_get_screen_resources_current(c, scr->root), NULL);
    if (sr) {
        xcb_randr_crtc_t *crtcs = xcb_randr_get_screen_resources_current_crtcs(sr);
        int nc = xcb_randr_get_screen_resources_current_crtcs_length(sr);
        for (int i = 0; status == SCREEN_OK && i < nc && g_shot_n < SCREEN_MAX; i++) {
            xcb_randr_get_crtc_info_reply_t *ci = xcb_randr_get_crtc_info_reply(
                c, xcb_randr_get_crtc_info(c, crtcs[i], sr->config_timestamp), NULL);
            if (!ci) continue;
            if (ci->width > 0 && ci->height > 0 && wanted(ci->x, ci->y, ci->width, ci->height)) {
                char name[64];
                snprintf(name, sizeof(name), "display-%u", g_shot_n);
                if (xcb_randr_get_crtc_info_outputs_length(ci) > 0) {
                    xcb_randr_get_output_info_reply_t *oi = xcb_randr_get_output_info_reply(
                        c, xcb_randr_get_output_info(c, xcb_randr_get_crtc_info_outputs(ci)[0], sr->config_timestamp), NULL);
                    if (oi) {
                        int n = xcb_randr_get_output_info_name_length(oi);
                        if (n > 0) snprintf(name, sizeof(name), "%.*s", n, (const char *)xcb_randr_get_output_info_name(oi));
                        free(oi);
                    }
                }
                status = x11_add(c, scr, name, ci->x, ci->y, ci->width, ci->height);
            }
            free(ci);
        }
        free(sr);
    }
#endif
    if (status == SCREEN_OK && g_shot_n == 0)
        status = !wanted(0, 0, scr->width_in_pixels, scr->height_in_pixels) ? unavailable("no display is there") : x11_add(c, scr, "display-0", 0, 0, scr->width_in_pixels, scr->height_in_pixels);
#if SCREEN_HAS_XFIXES
    // FORK PATCH: #25
    if (status == SCREEN_OK && g_pointer && g_shot_n > 0) x11_paint_cursor(c);
#endif
    xcb_disconnect(c);
    return status;
}

// ---------------------------------------------------------------------------- Host ABI

uint64_t blood_ui_screen_read(void) {
    shots_free();
    g_reason[0] = 0;
    const char *wayland = getenv("WAYLAND_DISPLAY"), *x = getenv("DISPLAY");
    int status;
    // A Wayland session never falls back to X11: Xwayland's root window reads as black.
    if (wayland && wayland[0]) status = read_wayland();
    else if (x && x[0]) status = read_x11();
    else status = unavailable("there is no display (WAYLAND_DISPLAY or DISPLAY)");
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

// FORK PATCH: #21
uint64_t blood_ui_screen_read_at_pointer(int64_t x, int64_t y) {
    g_pointer = true;
    uint64_t status = blood_ui_screen_read_at(x, y);
    g_pointer = false;
    return status;
}

// FORK PATCH: #21: `read_at` for a caller that reads again and again: the connection and its buffer
// stay open on this thread until blood_ui_screen_stay_end, and blood_ui_screen_area copies from it.
uint64_t blood_ui_screen_stay(int64_t x, int64_t y, uint64_t pointer) {
    g_stay = true;
    uint64_t status = pointer ? blood_ui_screen_read_at_pointer(x, y) : blood_ui_screen_read_at(x, y);
    g_stay = false;
    return status;
}

void blood_ui_screen_stay_ahead(int64_t x, int64_t y, uint64_t pointer) {
    if (!g_kept || x < INT32_MIN / 2 || x > INT32_MAX / 2 || y < INT32_MIN / 2 || y > INT32_MAX / 2) return;
    shots_free(); // the copy goes into the buffer of the picture before
    ask_ahead(g_kept, (int32_t)x, (int32_t)y, pointer != 0);
}

void blood_ui_screen_stay_end(void) {
    shots_free();
    kept_close();
}

uint64_t blood_ui_screen_count(void) { return g_shot_n; }

uint64_t blood_ui_screen_info(uint64_t index, UiScreenInfo *out, uint64_t out_cap) {
    if (index >= g_shot_n || !out || out_cap == 0) return 0;
    out[0] = g_shot[index].info;
    return 1;
}

static uint64_t copy_text(const char *s, uint8_t *out, uint64_t cap) {
    size_t n = strlen(s);
    if (!out || n > cap) return 0;
    memcpy(out, s, n);
    return n;
}

uint64_t blood_ui_screen_name(uint64_t index, uint8_t *out, uint64_t out_cap) {
    return index < g_shot_n ? copy_text(g_shot[index].name, out, out_cap) : 0;
}

uint64_t blood_ui_screen_reason(uint8_t *out, uint64_t out_cap) { return copy_text(g_reason, out, out_cap); }

uint64_t blood_ui_screen_pixels(uint64_t index, uint8_t *dst, uint64_t dst_cap) {
    if (index >= g_shot_n || !dst || !g_shot[index].rgba) return 0;
    size_t n = (size_t)g_shot[index].info.pixel_w * g_shot[index].info.pixel_h * 4u;
    if (dst_cap < n) return 0;
    memcpy(dst, g_shot[index].rgba, n);
    return n;
}

// Copies the picture pixels [x, x+w) by [y, y+h); 0 when they are not all inside the picture.
uint64_t blood_ui_screen_area(uint64_t index, uint64_t x, uint64_t y, uint64_t w, uint64_t h, uint8_t *dst, uint64_t dst_cap) {
    if (index >= g_shot_n || !dst || w == 0 || h == 0) return 0;
    const Shot *sh = &g_shot[index];
    if (w > sh->info.pixel_w || h > sh->info.pixel_h || x > sh->info.pixel_w - w || y > sh->info.pixel_h - h) return 0;
    if (dst_cap < w * h * 4u) return 0;
    if (sh->direct) {
        for (uint64_t row = 0; row < h; row++)
            plain_row(sh->direct, (uint32_t)x, (uint32_t)(y + row), (uint32_t)w, dst + row * w * 4u);
        return w * h * 4u;
    }
    if (!sh->rgba) return 0;
    for (uint64_t row = 0; row < h; row++)
        memcpy(dst + row * w * 4u, sh->rgba + ((y + row) * sh->info.pixel_w + x) * 4u, w * 4u);
    return w * h * 4u;
}

void blood_ui_screen_free(void) { shots_free(); }

// FORK PATCH: #24: Windows only; a Linux desktop is asked through its compositor.
uint64_t blood_ui_screen_front_window(double *out, uint64_t out_cap, uint8_t *title, uint64_t title_cap) {
    (void)out; (void)out_cap; (void)title; (void)title_cap;
    return 0;
}

#endif // UI_LINUX_HAS_SHELL
