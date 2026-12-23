// Bounded helpers for text/uri-list file drops (Wayland data device and XDND).
#ifndef UI_DROP_LINUX_H
#define UI_DROP_LINUX_H

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#define UI_DROP_MAX              65536u
#define UI_DROP_IDLE_NS          100000000uLL
#define UI_DROP_HARD_TIMEOUT_NS  500000000uLL
#define UI_DROP_MIME             "text/uri-list"

static inline uint64_t ui_drop_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0uLL;
    return (uint64_t)ts.tv_sec * 1000000000uLL + (uint64_t)ts.tv_nsec;
}

// Reads a non-blocking `fd` to EOF. False on error, more than `cap` bytes, or a source that stalls.
// The idle limit starts after the first byte: a source may need a moment to begin.
static inline bool ui_drop_read_fd(int fd, uint8_t *out, size_t cap, size_t *len_out) {
    size_t len = 0u;
    uint64_t start = ui_drop_now_ns();
    uint64_t hard_end = start + UI_DROP_HARD_TIMEOUT_NS;
    uint64_t idle_end = hard_end;
    *len_out = 0u;
    for (;;) {
        uint64_t now = ui_drop_now_ns();
        uint64_t end = idle_end < hard_end ? idle_end : hard_end;
        if (now >= end) return false;
        uint8_t extra = 0u;
        ssize_t rd = len < cap ? read(fd, out + len, cap - len) : read(fd, &extra, 1u);
        if (rd == 0) { *len_out = len; return true; }
        if (rd > 0) {
            if (len >= cap) return false;
            len += (size_t)rd;
            idle_end = now + UI_DROP_IDLE_NS;
            continue;
        }
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int ms = (int)((end - now + 999999uLL) / 1000000uLL);
        if (poll(&pfd, 1, ms) < 0 && errno != EINTR) return false;
    }
}

// Copies a URI list as ASCII: NULs are removed and bytes >= 0x80 percent-encoded, so non-UTF-8
// paths reach Blood intact. Returns 0 when nothing is left or the result would exceed `cap`.
static inline size_t ui_drop_escape(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0u;
    for (size_t i = 0u; i < n; i++) {
        uint8_t c = in[i];
        if (c == 0u) continue;
        if (c < 0x80u) {
            if (o >= cap) return 0u;
            out[o++] = c;
        } else {
            if (cap - o < 3u) return 0u;
            out[o++] = '%';
            out[o++] = (uint8_t)hex[c >> 4];
            out[o++] = (uint8_t)hex[c & 15u];
        }
    }
    return o;
}

#endif
