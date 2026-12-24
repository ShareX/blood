// FORK PATCH: #11: list, read and clear every clipboard format on Linux without a window.
// Included by desktop_stub.c. Wayland speaks the data-control protocol (ext, else wlr) over its own
// socket, so it needs no focus and no library; X11 loads libxcb at run time and is used when there
// is no Wayland display, or when the compositor has no data-control and the X server is its
// XWayland. A compositor with neither is read through wl-clipboard (wl-paste), which takes the
// keyboard focus for a moment; there is then no change number. Statuses are BLOOD_DESKTOP_*.
#ifndef BLOOD_UI_DESKTOP_CLIP_FORMATS_LINUX_H
#define BLOOD_UI_DESKTOP_CLIP_FORMATS_LINUX_H

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if __has_include(<xcb/xcb.h>)
#include <xcb/xcb.h>
#define CF_HAS_XCB 1
#endif

#define CF_MAX_FORMATS 256u
#define CF_MAX_NAME 512u
#define CF_FIRST_NS 2000000000uLL // a source gets this long to start sending
#define CF_IDLE_NS 1000000000uLL  // and may pause this long between chunks
#define CF_HARD_NS 10000000000uLL
#define CF_OWN_FIRST_NS 300000000uLL // our own window cannot answer while we wait on it
#define CF_PROPS 64u                 // X11 transfer properties, used in turn

// Defined by the window host in `ui` (clip_host_linux.h) when the program links it: 1 when a window
// of the calling thread owns the clipboard, with `*out` (malloc'd) holding its data for `mime`.
extern int32_t blood_linux_clip_own(const char *mime, uint8_t **out, uint64_t *out_len) __attribute__((weak));

typedef struct CfNames {
    uint32_t n;
    char *name[CF_MAX_FORMATS];
} CfNames;

typedef struct CfBuf {
    uint8_t *data;
    size_t len, cap;
} CfBuf;

static pthread_mutex_t g_cf_mu = PTHREAD_MUTEX_INITIALIZER;

static uint64_t cf_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0uLL;
    return (uint64_t)ts.tv_sec * 1000000000uLL + (uint64_t)ts.tv_nsec;
}

static bool cf_wait(int fd, short events, uint64_t deadline) {
    for (;;) {
        uint64_t now = cf_now_ns();
        if (now >= deadline) return false;
        struct pollfd p = { .fd = fd, .events = events };
        int r = poll(&p, 1, (int)((deadline - now) / 1000000uLL) + 1);
        if (r > 0) return true;
        if (r < 0 && errno != EINTR) return false;
    }
}

static bool cf_append(CfBuf *b, const void *src, size_t n) {
    if (n > b->cap - b->len) {
        size_t cap = b->cap ? b->cap : 4096u;
        while (cap - b->len < n) cap *= 2u;
        uint8_t *grown = realloc(b->data, cap);
        if (!grown) return false;
        b->data = grown;
        b->cap = cap;
    }
    if (n) memcpy(b->data + b->len, src, n);
    b->len += n;
    return true;
}

static void cf_names_clear(CfNames *names) {
    for (uint32_t i = 0u; i < names->n; i++) free(names->name[i]);
    names->n = 0u;
}

// Well-formed UTF-8: no overlong forms, surrogates or values past U+10FFFF.
static bool cf_utf8(const char *s, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0u; i < n;) {
        unsigned c = p[i++], more, low = 0x80u, high = 0xbfu;
        if (c < 0x80u) continue;
        if (c >= 0xc2u && c <= 0xdfu) more = 1u;
        else if (c >= 0xe0u && c <= 0xefu) {
            more = 2u;
            if (c == 0xe0u) low = 0xa0u;
            if (c == 0xedu) high = 0x9fu;
        } else if (c >= 0xf0u && c <= 0xf4u) {
            more = 3u;
            if (c == 0xf0u) low = 0x90u;
            if (c == 0xf4u) high = 0x8fu;
        } else return false;
        if (more > n - i) return false;
        for (; more; more--, low = 0x80u, high = 0xbfu) {
            if (p[i] < low || p[i] > high) return false;
            i++;
        }
    }
    return true;
}

// A name that is not UTF-8 is left out: one of them must not make the whole list unreadable.
static void cf_names_add(CfNames *names, const char *s, size_t n) {
    if (n == 0u || n >= CF_MAX_NAME || names->n >= CF_MAX_FORMATS || memchr(s, 0, n) || !cf_utf8(s, n)) return;
    for (uint32_t i = 0u; i < names->n; i++) {
        if (strlen(names->name[i]) == n && memcmp(names->name[i], s, n) == 0) return;
    }
    char *copy = malloc(n + 1u);
    if (!copy) return;
    memcpy(copy, s, n);
    copy[n] = '\0';
    names->name[names->n++] = copy;
}

static bool cf_names_has(const CfNames *names, const char *s) {
    for (uint32_t i = 0u; i < names->n; i++) {
        if (strcmp(names->name[i], s) == 0) return true;
    }
    return false;
}

// ---- Wayland data-control over the wire ----

#define CF_OFFERS 8u

typedef struct CfOffer {
    uint32_t id;
    CfNames names;
} CfOffer;

static struct {
    int fd;
    bool up;
    uint32_t next_id, seat, seat_ver, mgr_name, mgr_version, mgr, dev, registry, sync_id, sel;
    char mgr_iface[64];
    bool synced;
    uint64_t seq;
    CfOffer offer[CF_OFFERS];
    uint8_t rx[65536];
    size_t rx_len;
} g_wl = { .fd = -1, .next_id = 2u };

static bool cf_wl_send(uint32_t obj, uint16_t op, const void *body, size_t n, int pass_fd) {
    uint8_t msg[1024];
    if (8u + n > sizeof(msg)) return false;
    uint32_t head[2] = { obj, (uint32_t)((8u + n) << 16) | op };
    memcpy(msg, head, 8u);
    if (n) memcpy(msg + 8u, body, n);
    struct iovec iov = { .iov_base = msg, .iov_len = 8u + n };
    struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1 };
    union {
        struct cmsghdr align;
        char bytes[CMSG_SPACE(sizeof(int))];
    } ctl;
    if (pass_fd >= 0) {
        memset(&ctl, 0, sizeof(ctl));
        mh.msg_control = ctl.bytes;
        mh.msg_controllen = sizeof(ctl.bytes);
        struct cmsghdr *c = CMSG_FIRSTHDR(&mh);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &pass_fd, sizeof(int));
    }
    ssize_t w;
    do {
        w = sendmsg(g_wl.fd, &mh, MSG_NOSIGNAL);
    } while (w < 0 && errno == EINTR);
    return w == (ssize_t)(8u + n);
}

static size_t cf_wl_put_str(uint8_t *out, const char *s) {
    uint32_t len = (uint32_t)strlen(s) + 1u;
    size_t padded = (len + 3u) & ~3u;
    memcpy(out, &len, 4u);
    memset(out + 4u, 0, padded);
    memcpy(out + 4u, s, len);
    return 4u + padded;
}

static void cf_wl_offer_drop(uint32_t id, bool destroy) {
    for (uint32_t i = 0u; i < CF_OFFERS; i++) {
        if (g_wl.offer[i].id != id || id == 0u) continue;
        cf_names_clear(&g_wl.offer[i].names);
        g_wl.offer[i].id = 0u;
    }
    if (destroy && id) (void)cf_wl_send(id, 1u, NULL, 0u, -1);
}

static CfOffer *cf_wl_offer(uint32_t id) {
    for (uint32_t i = 0u; i < CF_OFFERS; i++) {
        if (id && g_wl.offer[i].id == id) return &g_wl.offer[i];
    }
    return NULL;
}

static void cf_wl_down(void) {
    if (g_wl.fd >= 0) close(g_wl.fd);
    for (uint32_t i = 0u; i < CF_OFFERS; i++) {
        cf_names_clear(&g_wl.offer[i].names);
        g_wl.offer[i].id = 0u;
    }
    g_wl.fd = -1;
    g_wl.up = false;
    g_wl.next_id = 2u;
    g_wl.seat = g_wl.mgr = g_wl.mgr_name = g_wl.dev = g_wl.sel = 0u;
    g_wl.mgr_iface[0] = '\0';
    g_wl.rx_len = 0u;
}

static bool cf_wl_event(uint32_t obj, uint16_t op, const uint8_t *body, size_t n) {
    uint32_t a = 0u;
    if (n >= 4u) memcpy(&a, body, 4u);
    if (obj == 1u) return op != 0u; // wl_display.error ends the connection
    if (obj == g_wl.sync_id && op == 0u) {
        g_wl.synced = true;
        return true;
    }
    if (obj == g_wl.registry && op == 0u && n >= 8u) {
        uint32_t len = 0u;
        memcpy(&len, body + 4u, 4u);
        if (len == 0u || len > n - 8u || body[8u + len - 1u] != 0u) return true;
        const char *iface = (const char *)body + 8u;
        if (strcmp(iface, "wl_seat") == 0 && !g_wl.seat) {
            g_wl.seat = a; // the global's name until bound
        } else if (strcmp(iface, "ext_data_control_manager_v1") == 0
                   || (strcmp(iface, "zwlr_data_control_manager_v1") == 0 && !g_wl.mgr_name)) {
            g_wl.mgr_name = a;
            (void)snprintf(g_wl.mgr_iface, sizeof(g_wl.mgr_iface), "%s", iface);
        }
        return true;
    }
    if (obj == g_wl.dev) {
        if (op == 0u) { // data_offer
            CfOffer *slot = NULL;
            for (uint32_t i = 0u; i < CF_OFFERS && !slot; i++) {
                if (g_wl.offer[i].id == 0u) slot = &g_wl.offer[i];
            }
            for (uint32_t i = 0u; i < CF_OFFERS && !slot; i++) {
                if (g_wl.offer[i].id != g_wl.sel) {
                    cf_wl_offer_drop(g_wl.offer[i].id, true);
                    slot = &g_wl.offer[i];
                }
            }
            if (slot) slot->id = a;
        } else if (op == 1u) { // selection
            if (g_wl.sel && g_wl.sel != a) cf_wl_offer_drop(g_wl.sel, true);
            g_wl.sel = a;
            g_wl.seq++;
        } else if (op == 2u) { // finished
            return false;
        } else if (op == 3u && a && a != g_wl.sel) { // primary_selection is not ours to show
            cf_wl_offer_drop(a, true);
        }
        return true;
    }
    CfOffer *o = cf_wl_offer(obj);
    if (o && op == 0u && n >= 4u && a > 0u && a <= n - 4u && body[4u + a - 1u] == 0u) {
        cf_names_add(&o->names, (const char *)body + 4u, a - 1u);
    }
    return true;
}

// Handles events until the compositor has answered everything sent so far.
static bool cf_wl_roundtrip(void) {
    g_wl.sync_id = g_wl.next_id++;
    g_wl.synced = false;
    if (!cf_wl_send(1u, 0u, &g_wl.sync_id, 4u, -1)) return false;
    uint64_t deadline = cf_now_ns() + CF_FIRST_NS;
    while (!g_wl.synced) {
        size_t at = 0u;
        while (g_wl.rx_len - at >= 8u) {
            uint32_t head[2];
            memcpy(head, g_wl.rx + at, 8u);
            size_t size = head[1] >> 16;
            if (size < 8u || size > sizeof(g_wl.rx)) return false;
            if (g_wl.rx_len - at < size) break;
            if (!cf_wl_event(head[0], (uint16_t)(head[1] & 0xffffu), g_wl.rx + at + 8u, size - 8u)) return false;
            at += size;
        }
        memmove(g_wl.rx, g_wl.rx + at, g_wl.rx_len - at);
        g_wl.rx_len -= at;
        if (g_wl.synced) break;
        if (!cf_wait(g_wl.fd, POLLIN, deadline)) return false;
        ssize_t r = recv(g_wl.fd, g_wl.rx + g_wl.rx_len, sizeof(g_wl.rx) - g_wl.rx_len, MSG_DONTWAIT);
        if (r == 0 || (r < 0 && errno != EINTR && errno != EAGAIN)) return false;
        if (r > 0) g_wl.rx_len += (size_t)r;
    }
    return true;
}

static uint32_t cf_wl_bind(uint32_t name, const char *iface) {
    uint8_t body[128];
    uint32_t version = 1u, id = g_wl.next_id++;
    memcpy(body, &name, 4u);
    size_t n = 4u + cf_wl_put_str(body + 4u, iface);
    memcpy(body + n, &version, 4u);
    memcpy(body + n + 4u, &id, 4u);
    return cf_wl_send(g_wl.registry, 0u, body, n + 8u, -1) ? id : 0u;
}

static bool cf_wl_connect(void) {
    const char *name = getenv("WAYLAND_DISPLAY");
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (!name || !*name) return false;
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    int len = name[0] == '/' ? snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", name)
        : (dir && *dir) ? snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%s", dir, name) : -1;
    if (len < 0 || (size_t)len >= sizeof(addr.sun_path)) return false;
    g_wl.fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (g_wl.fd < 0) return false;
    if (connect(g_wl.fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) return false;
    g_wl.registry = g_wl.next_id++;
    if (!cf_wl_send(1u, 1u, &g_wl.registry, 4u, -1) || !cf_wl_roundtrip()) return false;
    if (!g_wl.seat || !g_wl.mgr_name) return false;
    g_wl.seat = cf_wl_bind(g_wl.seat, "wl_seat");
    g_wl.mgr = cf_wl_bind(g_wl.mgr_name, g_wl.mgr_iface);
    if (!g_wl.seat || !g_wl.mgr) return false;
    g_wl.dev = g_wl.next_id++;
    uint32_t args[2] = { g_wl.dev, g_wl.seat };
    return cf_wl_send(g_wl.mgr, 1u, args, 8u, -1) && cf_wl_roundtrip();
}

// Connects on first use and brings the current selection up to date.
static bool cf_wl_ready(void) {
    if (g_wl.up) {
        if (cf_wl_roundtrip()) return true;
        cf_wl_down();
    }
    if (cf_wl_connect()) {
        g_wl.up = true;
        return true;
    }
    cf_wl_down();
    return false;
}

// Reads `fd` to EOF, keeping at most `cap` bytes; `*cut` says more was offered.
static bool cf_drain(int fd, size_t cap, uint64_t first_ns, CfBuf *out, bool *cut, bool *silent) {
    uint64_t hard = cf_now_ns() + CF_HARD_NS;
    uint64_t idle = cf_now_ns() + first_ns;
    uint8_t chunk[65536];
    *cut = false;
    *silent = false;
    for (;;) {
        ssize_t r = read(fd, chunk, sizeof(chunk));
        if (r == 0) return true;
        if (r > 0) {
            size_t take = (size_t)r;
            if (take > cap - out->len) {
                take = cap - out->len;
                *cut = true;
            }
            if (!cf_append(out, chunk, take)) return false;
            if (*cut) return true;
            idle = cf_now_ns() + CF_IDLE_NS;
            continue;
        }
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
        if (!cf_wait(fd, POLLIN, idle < hard ? idle : hard)) {
            *silent = out->len == 0u;
            return false;
        }
    }
}

static int32_t cf_wl_read(const char *mime, size_t cap, CfBuf *out, bool *present, bool *cut) {
    CfOffer *o = cf_wl_offer(g_wl.sel);
    if (!o || !cf_names_has(&o->names, mime)) return BLOOD_DESKTOP_OK;
    uint8_t *own = NULL;
    uint64_t own_len = 0uLL;
    bool mine = blood_linux_clip_own != NULL && blood_linux_clip_own(mime, &own, &own_len) == 1;
    // Once our own selection has stayed silent, skip the wire until the selection changes.
    static uint64_t own_seq = 0uLL;
    bool silent = mine && own_seq == g_wl.seq + 1uLL;
    bool ok = false;
    if (!silent) {
        int fds[2];
        // O_CLOEXEC from the start: another thread may start a process meanwhile.
        if (pipe2(fds, O_CLOEXEC) != 0) {
            free(own);
            return BLOOD_DESKTOP_ERR_FAILED;
        }
        (void)fcntl(fds[0], F_SETFL, O_NONBLOCK);
        uint8_t body[4u + CF_MAX_NAME + 4u];
        size_t n = cf_wl_put_str(body, mime);
        bool sent = cf_wl_send(o->id, 0u, body, n, fds[1]);
        close(fds[1]);
        ok = sent && cf_drain(fds[0], cap, mine ? CF_OWN_FIRST_NS : CF_FIRST_NS, out, cut, &silent);
        close(fds[0]);
    }
    if (!ok && mine && silent && own) {
        own_seq = g_wl.seq + 1uLL;
        out->len = 0u;
        *cut = own_len > cap;
        ok = cf_append(out, own, *cut ? cap : (size_t)own_len);
    }
    free(own);
    if (!ok) return BLOOD_DESKTOP_ERR_FAILED;
    *present = true;
    return BLOOD_DESKTOP_OK;
}

// ---- wl-clipboard, for a compositor without data-control ----

#define CF_STDERR_MAX 512u

// Runs a wl-clipboard tool, keeping at most `cap` bytes of its output; `why` gets the start of what
// it printed on a failure. Returns its exit status, 127 when it is not installed and -1 when it did
// not finish in time.
static int cf_run(char *const argv[], size_t cap, CfBuf *out, bool *cut, char why[CF_STDERR_MAX]) {
    int fds[2], errs[2];
    why[0] = '\0';
    *cut = false;
    if (pipe2(fds, O_CLOEXEC) != 0) return -1;
    if (pipe2(errs, O_CLOEXEC | O_NONBLOCK) != 0) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    (void)fcntl(fds[0], F_SETFL, O_NONBLOCK);
    posix_spawn_file_actions_t actions;
    pid_t pid = -1;
    int spawned = posix_spawn_file_actions_init(&actions);
    if (spawned == 0) {
        spawned = posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
        if (spawned == 0) spawned = posix_spawn_file_actions_adddup2(&actions, errs[1], STDERR_FILENO);
        extern char **environ;
        if (spawned == 0) spawned = posix_spawnp(&pid, argv[0], &actions, NULL, argv, environ);
        (void)posix_spawn_file_actions_destroy(&actions);
    }
    close(fds[1]);
    close(errs[1]);
    int result = spawned == ENOENT ? 127 : -1;
    if (spawned == 0) {
        bool silent = false;
        bool read_all = cf_drain(fds[0], cap, CF_FIRST_NS, out, cut, &silent);
        if (!read_all || *cut) (void)kill(pid, SIGKILL);
        int status = 0;
        pid_t done;
        do {
            done = waitpid(pid, &status, 0);
        } while (done < 0 && errno == EINTR);
        ssize_t n = read(errs[0], why, CF_STDERR_MAX - 1u);
        why[n > 0 ? n : 0] = '\0';
        if (read_all && *cut) result = 0;
        else if (read_all && done == pid && WIFEXITED(status)) result = WEXITSTATUS(status);
    }
    close(fds[0]);
    close(errs[0]);
    return result;
}

// Our own window cannot answer wl-paste while we wait on it, so its offer is taken directly.
static bool cf_own_format(const char *mime, uint8_t **own, uint64_t *own_len) {
    *own = NULL;
    *own_len = 0uLL;
    return blood_linux_clip_own != NULL && blood_linux_clip_own(mime, own, own_len) == 1;
}

static int32_t cf_paste_names(CfNames *names) {
    static const char *const ours[] = { "text/plain;charset=utf-8", "text/uri-list", "image/png" };
    bool mine = false;
    for (size_t i = 0u; i < sizeof(ours) / sizeof(ours[0]); i++) {
        uint8_t *own = NULL;
        uint64_t own_len = 0uLL;
        if (cf_own_format(ours[i], &own, &own_len)) {
            mine = true;
            if (own) cf_names_add(names, ours[i], strlen(ours[i]));
        }
        free(own);
    }
    if (mine) return BLOOD_DESKTOP_OK;
    char *argv[] = { "wl-paste", "--list-types", NULL };
    CfBuf raw = { 0 };
    bool cut = false;
    char why[CF_STDERR_MAX];
    int code = cf_run(argv, CF_MAX_FORMATS * CF_MAX_NAME, &raw, &cut, why);
    int32_t status = BLOOD_DESKTOP_OK;
    if (code == 0) {
        for (size_t start = 0u, i = 0u; i <= raw.len; i++) {
            if (i < raw.len && raw.data[i] != '\n') continue;
            if (i > start) cf_names_add(names, (const char *)raw.data + start, i - start);
            start = i + 1u;
        }
    } else if (code != 1 || (!strstr(why, "Nothing is copied") && !strstr(why, "No selection"))) {
        // Not installed, no answer from the compositor, and the like: never an empty clipboard.
        status = code == 127 ? BLOOD_DESKTOP_ERR_UNSUPPORTED : BLOOD_DESKTOP_ERR_FAILED;
    }
    free(raw.data);
    return status;
}

static int32_t cf_paste_read(const char *name, size_t cap, CfBuf *out, bool *present, bool *cut) {
    uint8_t *own = NULL;
    uint64_t own_len = 0uLL;
    if (cf_own_format(name, &own, &own_len)) {
        bool ok = true;
        if (own) {
            *cut = own_len > cap;
            ok = *present = cf_append(out, own, *cut ? cap : (size_t)own_len);
        }
        free(own);
        return ok ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
    }
    CfNames names = { 0 };
    int32_t status = cf_paste_names(&names);
    if (status == BLOOD_DESKTOP_OK && cf_names_has(&names, name)) {
        char *argv[] = { "wl-paste", "--no-newline", "--type", (char *)name, NULL };
        char why[CF_STDERR_MAX];
        if (cf_run(argv, cap, out, cut, why) == 0) *present = true;
        else status = BLOOD_DESKTOP_ERR_FAILED;
    }
    cf_names_clear(&names);
    return status;
}

static int32_t cf_paste_clear(void) {
    char *argv[] = { "wl-copy", "--clear", NULL };
    CfBuf none = { 0 };
    bool cut = false;
    char why[CF_STDERR_MAX];
    int code = cf_run(argv, 4096u, &none, &cut, why);
    free(none.data);
    if (code == 0) return BLOOD_DESKTOP_OK;
    return code == 127 ? BLOOD_DESKTOP_ERR_UNSUPPORTED : BLOOD_DESKTOP_ERR_FAILED;
}

// ---- X11 through libxcb, loaded at run time ----

#ifdef CF_HAS_XCB
#define CF_XCB_FNS(X) \
    X(xcb_connect) X(xcb_connection_has_error) X(xcb_disconnect) X(xcb_get_setup) X(xcb_setup_roots_iterator) \
    X(xcb_screen_next) X(xcb_generate_id) X(xcb_create_window) X(xcb_intern_atom) X(xcb_intern_atom_reply) \
    X(xcb_get_atom_name) X(xcb_get_atom_name_reply) X(xcb_get_atom_name_name) X(xcb_get_atom_name_name_length) \
    X(xcb_convert_selection) X(xcb_poll_for_event) X(xcb_flush) X(xcb_get_file_descriptor) X(xcb_get_property) \
    X(xcb_get_property_reply) X(xcb_get_property_value) X(xcb_get_property_value_length) X(xcb_delete_property) \
    X(xcb_set_selection_owner_checked) X(xcb_get_selection_owner) X(xcb_get_selection_owner_reply) X(xcb_request_check) \
    X(xcb_query_extension) X(xcb_query_extension_reply)

#define CF_DECL(f) static __typeof__(&f) p_##f;
CF_XCB_FNS(CF_DECL)
#undef CF_DECL

static struct {
    xcb_connection_t *c;
    xcb_window_t win;
    xcb_atom_t clipboard, prop, targets, timestamp, incr;
    xcb_atom_t props[CF_PROPS]; // interned once: atoms live as long as the server
    uint32_t next_prop;
} g_x;

static bool cf_x_load(void) {
    static int state = 0;
    if (state) return state > 0;
    void *lib = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
    state = -1;
    if (!lib) return false;
#define CF_LOAD(f) \
    p_##f = (__typeof__(p_##f))dlsym(lib, #f); \
    if (!p_##f) return false;
    CF_XCB_FNS(CF_LOAD)
#undef CF_LOAD
    state = 1;
    return true;
}

static xcb_atom_t cf_x_atom(const char *name) {
    xcb_intern_atom_reply_t *r = p_xcb_intern_atom_reply(g_x.c, p_xcb_intern_atom(g_x.c, 0, (uint16_t)strlen(name), name), NULL);
    xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

static void cf_x_down(void) {
    if (g_x.c) p_xcb_disconnect(g_x.c);
    g_x.c = NULL;
}

static bool cf_x_ready(void) {
    if (g_x.c) {
        if (!p_xcb_connection_has_error(g_x.c)) return true;
        cf_x_down();
    }
    const char *display = getenv("DISPLAY");
    if (!display || !*display || !cf_x_load()) return false;
    g_x.c = p_xcb_connect(NULL, NULL);
    if (!g_x.c || p_xcb_connection_has_error(g_x.c)) {
        cf_x_down();
        return false;
    }
    xcb_screen_t *screen = p_xcb_setup_roots_iterator(p_xcb_get_setup(g_x.c)).data;
    if (!screen) {
        cf_x_down();
        return false;
    }
    g_x.win = p_xcb_generate_id(g_x.c);
    uint32_t events = XCB_EVENT_MASK_PROPERTY_CHANGE;
    p_xcb_create_window(g_x.c, XCB_COPY_FROM_PARENT, g_x.win, screen->root, 0, 0, 1, 1, 0,
                        XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &events);
    g_x.clipboard = cf_x_atom("CLIPBOARD");
    for (uint32_t i = 0u; i < CF_PROPS; i++) {
        char name[32];
        (void)snprintf(name, sizeof(name), "BLOOD_CLIPBOARD_READ_%u", i);
        g_x.props[i] = cf_x_atom(name);
    }
    g_x.targets = cf_x_atom("TARGETS");
    g_x.timestamp = cf_x_atom("TIMESTAMP");
    g_x.incr = cf_x_atom("INCR");
    return p_xcb_flush(g_x.c) > 0;
}

static xcb_window_t cf_x_owner(void) {
    xcb_get_selection_owner_reply_t *r = p_xcb_get_selection_owner_reply(g_x.c, p_xcb_get_selection_owner(g_x.c, g_x.clipboard), NULL);
    xcb_window_t w = r ? r->owner : XCB_WINDOW_NONE;
    free(r);
    return w;
}

// Waits for a SelectionNotify (`notify`) or for the next chunk of an INCR transfer.
static bool cf_x_event(bool notify, xcb_atom_t target, uint64_t deadline, xcb_atom_t *property) {
    for (;;) {
        xcb_generic_event_t *ev;
        while ((ev = p_xcb_poll_for_event(g_x.c)) != NULL) {
            uint8_t type = ev->response_type & 0x7fu;
            bool hit = false;
            if (notify && type == XCB_SELECTION_NOTIFY) {
                const xcb_selection_notify_event_t *sn = (const xcb_selection_notify_event_t *)ev;
                hit = sn->requestor == g_x.win && sn->target == target
                    && (sn->property == g_x.prop || sn->property == XCB_ATOM_NONE);
                if (hit) *property = sn->property;
            } else if (!notify && type == XCB_PROPERTY_NOTIFY) {
                const xcb_property_notify_event_t *pn = (const xcb_property_notify_event_t *)ev;
                hit = pn->window == g_x.win && pn->atom == g_x.prop && pn->state == XCB_PROPERTY_NEW_VALUE;
            }
            free(ev);
            if (hit) return true;
        }
        if (p_xcb_connection_has_error(g_x.c)) return false;
        if (!cf_wait(p_xcb_get_file_descriptor(g_x.c), POLLIN, deadline)) return false;
    }
}

// Appends the transfer property to `out` (at most `cap`), deletes it and reports its type.
static bool cf_x_take(size_t cap, CfBuf *out, bool *cut, xcb_atom_t *type, size_t *got) {
    uint32_t at = 0u;
    *got = 0u;
    for (;;) {
        xcb_get_property_reply_t *r = p_xcb_get_property_reply(
            g_x.c, p_xcb_get_property(g_x.c, 0, g_x.win, g_x.prop, XCB_GET_PROPERTY_TYPE_ANY, at, 262144u), NULL);
        if (!r) return false;
        *type = r->type;
        size_t n = (size_t)p_xcb_get_property_value_length(r);
        // 32-bit items (an atom list, a timestamp) come back as 4 bytes each.
        size_t take = n;
        if (take > cap - out->len) {
            take = cap - out->len;
            *cut = true;
        }
        bool ok = *type == g_x.incr || cf_append(out, p_xcb_get_property_value(r), take);
        uint32_t more = r->bytes_after;
        *got += n;
        at += (uint32_t)(n / 4u);
        free(r);
        if (!ok) return false;
        if (!more || *cut) break;
    }
    p_xcb_delete_property(g_x.c, g_x.win, g_x.prop);
    p_xcb_flush(g_x.c);
    return true;
}

static bool cf_x_convert(xcb_atom_t target, size_t cap, CfBuf *out, bool *present, bool *cut) {
    xcb_generic_event_t *stale;
    while ((stale = p_xcb_poll_for_event(g_x.c)) != NULL) free(stale);
    // A new property each time, so a sender still writing an old transfer cannot reach this one.
    g_x.prop = g_x.props[g_x.next_prop++ % CF_PROPS];
    p_xcb_delete_property(g_x.c, g_x.win, g_x.prop);
    p_xcb_convert_selection(g_x.c, g_x.win, g_x.clipboard, target, g_x.prop, XCB_CURRENT_TIME);
    p_xcb_flush(g_x.c);
    uint64_t hard = cf_now_ns() + CF_HARD_NS;
    xcb_atom_t property = XCB_ATOM_NONE, type = XCB_ATOM_NONE;
    size_t got = 0u;
    *present = false;
    *cut = false;
    if (!cf_x_event(true, target, cf_now_ns() + CF_FIRST_NS, &property)) return false;
    if (property == XCB_ATOM_NONE) return true;
    // Drop the PropertyNotify for the value already there before an INCR transfer starts.
    if (!cf_x_take(cap, out, cut, &type, &got)) return false;
    *present = true;
    if (type != g_x.incr) return true;
    out->len = 0u;
    // Past the limit the rest is still taken and dropped, to the empty chunk that ends the
    // transfer: an owner left in the middle of one answers the next request short.
    for (;;) {
        uint64_t idle = cf_now_ns() + CF_IDLE_NS;
        if (!cf_x_event(false, target, idle < hard ? idle : hard, &property)) return *cut;
        if (!cf_x_take(cap, out, cut, &type, &got)) return *cut;
        if (got == 0u) return true;
        if (cf_now_ns() >= hard) return *cut;
    }
}

static int32_t cf_x_names(CfNames *names) {
    if (cf_x_owner() == XCB_WINDOW_NONE) return BLOOD_DESKTOP_OK;
    CfBuf raw = { 0 };
    bool present = false, cut = false;
    if (!cf_x_convert(g_x.targets, CF_MAX_FORMATS * 8u, &raw, &present, &cut)) {
        free(raw.data);
        return BLOOD_DESKTOP_ERR_FAILED;
    }
    for (size_t i = 0u; i + 4u <= raw.len; i += 4u) {
        xcb_atom_t atom;
        memcpy(&atom, raw.data + i, 4u);
        xcb_get_atom_name_reply_t *r = p_xcb_get_atom_name_reply(g_x.c, p_xcb_get_atom_name(g_x.c, atom), NULL);
        if (!r) continue;
        const char *s = p_xcb_get_atom_name_name(r);
        size_t n = (size_t)p_xcb_get_atom_name_name_length(r);
        static const char *const meta[] = { "TARGETS", "TIMESTAMP", "MULTIPLE", "SAVE_TARGETS", "DELETE" };
        bool skip = false;
        for (size_t m = 0u; m < sizeof(meta) / sizeof(meta[0]); m++) {
            if (strlen(meta[m]) == n && memcmp(meta[m], s, n) == 0) skip = true;
        }
        if (!skip) cf_names_add(names, s, n);
        free(r);
    }
    free(raw.data);
    return BLOOD_DESKTOP_OK;
}
#endif

// ---- Entry points ----

typedef enum CfBackend { CF_NONE, CF_WAYLAND, CF_X11, CF_PASTE } CfBackend;

#ifdef CF_HAS_XCB
// XWayland names itself (23.1 and later). Any other X server has a clipboard of its own.
static bool cf_x_is_xwayland(void) {
    static const char name[] = "XWAYLAND";
    xcb_query_extension_reply_t *r = p_xcb_query_extension_reply(
        g_x.c, p_xcb_query_extension(g_x.c, (uint16_t)(sizeof(name) - 1u), name), NULL);
    bool present = r && r->present;
    free(r);
    return present;
}
#endif

static CfBackend cf_backend(void) {
    const char *wayland = getenv("WAYLAND_DISPLAY");
    bool session = wayland && *wayland;
    if (session && cf_wl_ready()) return CF_WAYLAND;
#ifdef CF_HAS_XCB
    // In a Wayland session another X server would answer for a different clipboard, often empty.
    if (cf_x_ready() && (!session || cf_x_is_xwayland())) return CF_X11;
#endif
    return session ? CF_PASTE : CF_NONE;
}

static int32_t cf_names_locked(CfNames *names) {
    switch (cf_backend()) {
    case CF_WAYLAND: {
        const CfOffer *o = cf_wl_offer(g_wl.sel);
        for (uint32_t i = 0u; o && i < o->names.n; i++) cf_names_add(names, o->names.name[i], strlen(o->names.name[i]));
        return BLOOD_DESKTOP_OK;
    }
#ifdef CF_HAS_XCB
    case CF_X11:
        return cf_x_names(names);
#endif
    case CF_PASTE:
        return cf_paste_names(names);
    default:
        return BLOOD_DESKTOP_ERR_UNSUPPORTED;
    }
}

// `*out` is the NUL-separated format names (malloc'd), or NULL when the clipboard is empty.
static int32_t cf_formats(uint8_t **out, uint64_t *out_len) {
    CfNames names = { 0 };
    pthread_mutex_lock(&g_cf_mu);
    int32_t status = cf_names_locked(&names);
    pthread_mutex_unlock(&g_cf_mu);
    CfBuf joined = { 0 };
    for (uint32_t i = 0u; status == BLOOD_DESKTOP_OK && i < names.n; i++) {
        if (i && !cf_append(&joined, "", 1u)) status = BLOOD_DESKTOP_ERR_FAILED;
        if (!cf_append(&joined, names.name[i], strlen(names.name[i]))) status = BLOOD_DESKTOP_ERR_FAILED;
    }
    cf_names_clear(&names);
    if (status != BLOOD_DESKTOP_OK) {
        free(joined.data);
        return status;
    }
    *out = joined.data;
    *out_len = joined.len;
    return BLOOD_DESKTOP_OK;
}

static int32_t cf_read(const char *name, size_t cap, uint8_t **out, uint64_t *out_len, bool *present, bool *cut) {
    CfBuf got = { 0 };
    int32_t status = BLOOD_DESKTOP_ERR_UNSUPPORTED;
    pthread_mutex_lock(&g_cf_mu);
    CfBackend backend = cf_backend();
    if (backend == CF_WAYLAND) status = cf_wl_read(name, cap, &got, present, cut);
    if (backend == CF_PASTE) status = cf_paste_read(name, cap, &got, present, cut);
#ifdef CF_HAS_XCB
    if (backend == CF_X11) {
        status = BLOOD_DESKTOP_OK;
        if (cf_x_owner() != XCB_WINDOW_NONE && !cf_x_convert(cf_x_atom(name), cap, &got, present, cut)) {
            // Our own window cannot answer while we wait on it.
            uint8_t *own = NULL;
            uint64_t own_len = 0uLL;
            if (blood_linux_clip_own != NULL && blood_linux_clip_own(name, &own, &own_len) == 1 && own) {
                got.len = 0u;
                *cut = own_len > cap;
                *present = cf_append(&got, own, *cut ? cap : (size_t)own_len);
            } else {
                status = BLOOD_DESKTOP_ERR_FAILED;
            }
            free(own);
        }
    }
#endif
    pthread_mutex_unlock(&g_cf_mu);
    if (status != BLOOD_DESKTOP_OK) {
        free(got.data);
        return status;
    }
    *out = got.data;
    *out_len = got.len;
    return BLOOD_DESKTOP_OK;
}

static int32_t cf_clear(void) {
    int32_t status = BLOOD_DESKTOP_ERR_UNSUPPORTED;
    pthread_mutex_lock(&g_cf_mu);
    CfBackend backend = cf_backend();
    if (backend == CF_PASTE) status = cf_paste_clear();
    if (backend == CF_WAYLAND) {
        uint32_t none = 0u;
        status = cf_wl_send(g_wl.dev, 0u, &none, 4u, -1) && cf_wl_roundtrip() ? BLOOD_DESKTOP_OK : BLOOD_DESKTOP_ERR_FAILED;
    }
#ifdef CF_HAS_XCB
    if (backend == CF_X11) {
        xcb_generic_error_t *err = p_xcb_request_check(
            g_x.c, p_xcb_set_selection_owner_checked(g_x.c, XCB_WINDOW_NONE, g_x.clipboard, XCB_CURRENT_TIME));
        status = err ? BLOOD_DESKTOP_ERR_FAILED : BLOOD_DESKTOP_OK;
        free(err);
    }
#endif
    pthread_mutex_unlock(&g_cf_mu);
    return status;
}

// A number that changes when the clipboard does.
static int32_t cf_sequence(uint64_t *out) {
    int32_t status = BLOOD_DESKTOP_ERR_UNSUPPORTED;
    pthread_mutex_lock(&g_cf_mu);
    CfBackend backend = cf_backend();
    if (backend == CF_WAYLAND) {
        *out = g_wl.seq;
        status = BLOOD_DESKTOP_OK;
    }
#ifdef CF_HAS_XCB
    if (backend == CF_X11) {
        xcb_window_t owner = cf_x_owner();
        uint32_t stamp = 0u;
        CfBuf raw = { 0 };
        bool present = false, cut = false;
        if (owner != XCB_WINDOW_NONE && cf_x_convert(g_x.timestamp, 4u, &raw, &present, &cut) && raw.len >= 4u) {
            memcpy(&stamp, raw.data, 4u);
        }
        free(raw.data);
        *out = ((uint64_t)owner << 32) | stamp;
        status = BLOOD_DESKTOP_OK;
    }
#endif
    pthread_mutex_unlock(&g_cf_mu);
    return status;
}

#endif
