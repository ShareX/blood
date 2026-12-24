// FORK PATCH: #5: file and PNG clipboard data shared by the Wayland and X11 backends.
#ifndef UI_CLIP_LINUX_H
#define UI_CLIP_LINUX_H

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define UI_CLIP_FILES_MAX     (16u * 1024u * 1024u) // decoded NUL-separated path list
#define UI_CLIP_PNG_MAX       (64u * 1024u * 1024u) // PNG bytes, and URI list bytes on the wire
#define UI_CLIP_PNG_MIME      "image/png"
#define UI_CLIP_GNOME_MIME    "x-special/gnome-copied-files"
#define UI_CLIP_URI_MIME      "text/uri-list"
// A paste is synchronous, so a source that stops sending is dropped quickly.
#define UI_CLIP_READ_IDLE_NS  500000000uLL
#define UI_CLIP_READ_HARD_NS  3000000000uLL
// Sends run beside the window, so a slow reader gets longer before we give up.
#define UI_CLIP_SEND_IDLE_NS  5000000000uLL
#define UI_CLIP_SEND_HARD_NS  60000000000uLL
#define UI_CLIP_SENDERS_MAX   8u
#define UI_CLIP_REPS          5u

typedef struct UiClipRep {
    const char    *mime;
    const uint8_t *data;
    size_t         len;
} UiClipRep;

// What we offer while we own the selection. Reference counted: a transfer in flight keeps it
// alive after another app takes ownership.
typedef struct UiClipPayload {
    atomic_uint refs;
    uint32_t    n;
    UiClipRep   rep[UI_CLIP_REPS];
    uint8_t    *owned[3];
} UiClipPayload;

static inline uint64_t ui_clip_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0uLL;
    return (uint64_t)ts.tv_sec * 1000000000uLL + (uint64_t)ts.tv_nsec;
}

static inline UiClipPayload *ui_clip_ref(UiClipPayload *p) {
    if (p) atomic_fetch_add_explicit(&p->refs, 1u, memory_order_relaxed);
    return p;
}

static inline void ui_clip_unref(UiClipPayload *p) {
    if (!p || atomic_fetch_sub_explicit(&p->refs, 1u, memory_order_acq_rel) != 1u) return;
    for (uint32_t i = 0u; i < 3u; i++) free(p->owned[i]);
    free(p);
}

static inline const UiClipRep *ui_clip_rep(const UiClipPayload *p, const char *mime) {
    if (!p || !mime) return NULL;
    for (uint32_t i = 0u; i < p->n; i++) {
        if (strcmp(p->rep[i].mime, mime) == 0) return &p->rep[i];
    }
    return NULL;
}

static inline void ui_clip_add(UiClipPayload *p, const char *mime, const uint8_t *data, size_t len) {
    if (p->n < UI_CLIP_REPS) p->rep[p->n++] = (UiClipRep){ .mime = mime, .data = data, .len = len };
}

static inline UiClipPayload *ui_clip_new_png(const uint8_t *png, size_t len) {
    UiClipPayload *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    atomic_init(&p->refs, 1u);
    p->owned[0] = malloc(len);
    if (!p->owned[0]) { free(p); return NULL; }
    memcpy(p->owned[0], png, len);
    ui_clip_add(p, UI_CLIP_PNG_MIME, p->owned[0], len);
    return p;
}

static inline bool ui_clip_uri_keep(uint8_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
        || c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
}

static inline size_t ui_clip_uri_put(uint8_t *out, const uint8_t *path, size_t n) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 7u;
    memcpy(out, "file://", 7u);
    for (size_t i = 0u; i < n; i++) {
        uint8_t c = path[i];
        if (ui_clip_uri_keep(c)) {
            out[o++] = c;
        } else {
            out[o++] = '%';
            out[o++] = (uint8_t)hex[c >> 4];
            out[o++] = (uint8_t)hex[c & 15u];
        }
    }
    return o;
}

// `nul` is a non-empty NUL-separated list of absolute paths.
static inline UiClipPayload *ui_clip_new_files(const uint8_t *nul, size_t len) {
    size_t count = 1u;
    for (size_t i = 0u; i < len; i++) count += nul[i] == 0u ? 1u : 0u;
    size_t uri_cap = len * 3u + count * 9u + 8u;
    UiClipPayload *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    atomic_init(&p->refs, 1u);
    uint8_t *uris = malloc(uri_cap);
    uint8_t *gnome = malloc(uri_cap);
    uint8_t *plain = malloc(len + 1u);
    p->owned[0] = uris;
    p->owned[1] = gnome;
    p->owned[2] = plain;
    if (!uris || !gnome || !plain) { ui_clip_unref(p); return NULL; }
    memcpy(gnome, "copy", 4u);
    size_t u = 0u, g = 4u, start = 0u;
    for (size_t i = 0u; i <= len; i++) {
        if (i < len && nul[i] != 0u) {
            plain[i] = nul[i];
            continue;
        }
        if (i < len) plain[i] = '\n';
        gnome[g++] = '\n';
        size_t wrote = ui_clip_uri_put(uris + u, nul + start, i - start);
        memcpy(gnome + g, uris + u, wrote);
        g += wrote;
        u += wrote;
        uris[u++] = '\r';
        uris[u++] = '\n';
        start = i + 1u;
    }
    ui_clip_add(p, UI_CLIP_URI_MIME, uris, u);
    ui_clip_add(p, UI_CLIP_GNOME_MIME, gnome, g);
    ui_clip_add(p, "text/plain;charset=utf-8", plain, len);
    ui_clip_add(p, "UTF8_STRING", plain, len);
    ui_clip_add(p, "text/plain", plain, len);
    return p;
}

static inline int ui_clip_hex(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline bool ui_clip_ascii_eq(const uint8_t *a, const char *b, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        uint8_t c = a[i];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32u);
        if (b[i] == '\0' || c != (uint8_t)b[i]) return false;
    }
    return b[n] == '\0';
}

// Decodes one URI-list line into `out` (at least `n` bytes). Returns 0 for anything that is not a
// local file: URI, including a malformed escape or an encoded NUL.
static inline size_t ui_clip_uri_path(const uint8_t *line, size_t n, uint8_t *out) {
    if (n < 6u || !ui_clip_ascii_eq(line, "file:", 5u)) return 0u;
    size_t i = 5u;
    if (n - i >= 2u && line[i] == '/' && line[i + 1u] == '/') {
        i += 2u;
        size_t host = i;
        while (i < n && line[i] != '/') i++;
        size_t hlen = i - host;
        if (hlen > 0u && !ui_clip_ascii_eq(line + host, "localhost", hlen)) {
            char self[256] = { 0 };
            if (gethostname(self, sizeof(self) - 1u) != 0 || strlen(self) != hlen
                || memcmp(self, line + host, hlen) != 0) return 0u;
        }
    }
    if (i >= n || line[i] != '/') return 0u;
    size_t o = 0u;
    while (i < n) {
        uint8_t c = line[i++];
        if (c == '%') {
            if (n - i < 2u) return 0u;
            int hi = ui_clip_hex(line[i]), lo = ui_clip_hex(line[i + 1u]);
            if (hi < 0 || lo < 0) return 0u;
            c = (uint8_t)(hi * 16 + lo);
            i += 2u;
        }
        if (c == 0u) return 0u;
        out[o++] = c;
    }
    return o;
}

// Reads a non-blocking `fd` to EOF into a new buffer. False on error, over `cap`, or a stall.
static inline bool ui_clip_read_all(int fd, size_t cap, uint8_t **out, size_t *len_out) {
    uint8_t *buf = NULL;
    size_t len = 0u, have = 0u;
    uint64_t hard = ui_clip_now_ns() + UI_CLIP_READ_HARD_NS;
    uint64_t idle = ui_clip_now_ns() + UI_CLIP_READ_IDLE_NS;
    *out = NULL;
    *len_out = 0u;
    for (;;) {
        uint64_t now = ui_clip_now_ns();
        if (now >= hard || now >= idle) break;
        if (len == have) {
            if (have > cap) break;
            size_t next = have ? have * 2u : 65536u;
            if (next > cap + 1u) next = cap + 1u; // one spare byte to see an oversized source
            uint8_t *grown = realloc(buf, next);
            if (!grown) break;
            buf = grown;
            have = next;
        }
        ssize_t rd = read(fd, buf + len, have - len);
        if (rd == 0) {
            if (len > cap) break;
            *out = buf;
            *len_out = len;
            return true;
        }
        if (rd > 0) {
            len += (size_t)rd;
            if (len > cap) break;
            idle = ui_clip_now_ns() + UI_CLIP_READ_IDLE_NS;
            continue;
        }
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) break;
        uint64_t end = idle < hard ? idle : hard;
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        if (poll(&pfd, 1, (int)((end - now) / 1000000uLL) + 1) < 0 && errno != EINTR) break;
    }
    free(buf);
    return false;
}

typedef struct UiClipSend {
    UiClipPayload *payload;
    const uint8_t *data;
    size_t         len;
    int            fd;
} UiClipSend;

static atomic_uint g_ui_clip_senders;

static void *ui_clip_send_main(void *arg) {
    UiClipSend *job = arg;
    // A reader that closes early must give EPIPE, not kill the app. A signal left pending on this
    // thread is discarded when it exits.
    sigset_t pipe_set;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    (void)pthread_sigmask(SIG_BLOCK, &pipe_set, NULL);
    int fl = fcntl(job->fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(job->fd, F_SETFL, fl | O_NONBLOCK);
    uint64_t hard = ui_clip_now_ns() + UI_CLIP_SEND_HARD_NS;
    uint64_t idle = ui_clip_now_ns() + UI_CLIP_SEND_IDLE_NS;
    size_t off = 0u;
    while (off < job->len) {
        uint64_t now = ui_clip_now_ns();
        if (now >= hard || now >= idle) break;
        ssize_t wr = write(job->fd, job->data + off, job->len - off);
        if (wr > 0) {
            off += (size_t)wr;
            idle = ui_clip_now_ns() + UI_CLIP_SEND_IDLE_NS;
            continue;
        }
        if (wr < 0 && errno == EINTR) continue;
        if (wr >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) break;
        uint64_t end = idle < hard ? idle : hard;
        struct pollfd pfd = { .fd = job->fd, .events = POLLOUT };
        int pr = poll(&pfd, 1, (int)((end - now) / 1000000uLL) + 1);
        if (pr < 0 && errno != EINTR) break;
        if (pr > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
    }
    close(job->fd);
    ui_clip_unref(job->payload);
    free(job);
    atomic_fetch_sub_explicit(&g_ui_clip_senders, 1u, memory_order_acq_rel);
    return NULL;
}

// Takes ownership of `fd`.
static inline void ui_clip_send(UiClipPayload *p, const UiClipRep *rep, int fd) {
    if (fd < 0) return;
    UiClipSend *job = NULL;
    if (p && rep && atomic_fetch_add_explicit(&g_ui_clip_senders, 1u, memory_order_acq_rel) < UI_CLIP_SENDERS_MAX) {
        job = malloc(sizeof(*job));
        if (job) {
            *job = (UiClipSend){ .payload = ui_clip_ref(p), .data = rep->data, .len = rep->len, .fd = fd };
            pthread_t thread;
            if (pthread_create(&thread, NULL, ui_clip_send_main, job) == 0) {
                (void)pthread_detach(thread);
                return;
            }
            ui_clip_unref(p);
            free(job);
        }
        atomic_fetch_sub_explicit(&g_ui_clip_senders, 1u, memory_order_acq_rel);
    } else if (p && rep) {
        atomic_fetch_sub_explicit(&g_ui_clip_senders, 1u, memory_order_acq_rel);
    }
    close(fd);
}

#endif
