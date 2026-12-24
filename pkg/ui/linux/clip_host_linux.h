// FORK PATCH: #5: the window host's file and PNG clipboard, used by `ui.desktop` (desktop_stub.c).
// Included by shell_linux.c. Statuses are the BLOOD_DESKTOP_* values in desktop_abi.h.
// A window is only used from the thread that opened it, like the rest of its clipboard state.

#define UI_CLIP_OK           0
#define UI_CLIP_UNSUPPORTED (-1)
#define UI_CLIP_INVALID     (-3)
#define UI_CLIP_FAILED      (-4)

int32_t blood_linux_clip_set(const uint8_t *data, uint64_t len, uint32_t is_png);
int32_t blood_linux_clip_get(uint32_t is_png, uint8_t **out, uint64_t *out_len);
int32_t blood_linux_clip_own(const char *mime, uint8_t **out, uint64_t *out_len); // FORK PATCH: #11

typedef struct UiClipPick {
    int level; // 0: owns files or an image, 1: focused, 2: has an input serial, 3: any window
} UiClipPick;

static bool ui_clip_pick_match(void *ptr, void *ctx) {
    const LinuxShell *s = ptr;
    int level = ((const UiClipPick *)ctx)->level;
    if (atomic_load_explicit(&s->dead, memory_order_acquire)) return false;
    bool owns = false, serial = false;
    if (s->kind == UI_SURFACE_WAYLAND) {
        const WlClipState *cs = wl_clip_find(s);
        if (!cs || !pthread_equal(cs->thread, pthread_self())) return false;
        owns = cs->owns_sel && cs->data;
        serial = cs->has_serial;
    } else if (s->kind == UI_SURFACE_XCB) {
        const X11ClipState *cs = x11_clip_find(s);
        if (!cs || !pthread_equal(cs->thread, pthread_self())) return false;
        owns = cs->owns_sel && cs->data;
    } else {
        return false;
    }
    if (level == 0) return owns;
    if (level == 1) return s->focused;
    if (level == 2) return serial;
    return true;
}

// Borrows the window to use, or returns NULL when this thread has none open.
static LinuxShell *ui_clip_pick(uint64_t *handle) {
    for (UiClipPick pick = { .level = 0 }; pick.level < 4; pick.level++) {
        LinuxShell *s = ui_host_table_borrow_matching(&g_shells, ui_clip_pick_match, &pick, handle);
        if (s) return s;
    }
    return NULL;
}

// Makes every path absolute, against the working directory as macOS does. NULL on failure.
static uint8_t *ui_clip_absolute(const uint8_t *nul, size_t len, size_t *out_len) {
    char cwd[4096];
    size_t cwd_len = 0u, relative = 0u;
    for (size_t i = 0u; i < len; i++) {
        if ((i == 0u || nul[i - 1u] == 0u) && nul[i] != '/') relative++;
    }
    if (relative) {
        if (!getcwd(cwd, sizeof(cwd)) || cwd[0] != '/') return NULL;
        cwd_len = strlen(cwd);
    }
    uint8_t *out = malloc(len + relative * (cwd_len + 1u));
    if (!out) return NULL;
    size_t o = 0u;
    for (size_t i = 0u; i < len; i++) {
        if ((i == 0u || nul[i - 1u] == 0u) && nul[i] != '/') {
            memcpy(out + o, cwd, cwd_len);
            o += cwd_len;
            if (cwd_len > 1u) out[o++] = '/';
        }
        out[o++] = nul[i];
    }
    *out_len = o;
    return out;
}

int32_t blood_linux_clip_set(const uint8_t *data, uint64_t len, uint32_t is_png) {
    if (!data || len == 0uLL || len > (is_png ? UI_CLIP_PNG_MAX : UI_CLIP_FILES_MAX)) return UI_CLIP_INVALID;
    if (!is_png && (data[0] == 0u || data[len - 1u] == 0u)) return UI_CLIP_INVALID;
    uint64_t handle = 0uLL;
    UiHostBorrow borrow __attribute__((cleanup(ui_host_borrow_end))) = { .table = &g_shells };
    LinuxShell *s = ui_clip_pick(&handle);
    if (!s) return UI_CLIP_UNSUPPORTED;
    borrow.handle = handle;
    borrow.ptr = s;
    UiClipPayload *p = NULL;
    if (is_png) {
        p = ui_clip_new_png(data, (size_t)len);
    } else {
        size_t n = 0u;
        uint8_t *paths = ui_clip_absolute(data, (size_t)len, &n);
        if (paths) p = ui_clip_new_files(paths, n);
        free(paths);
    }
    if (!p) return UI_CLIP_FAILED;
    bool ok = s->kind == UI_SURFACE_WAYLAND ? wayland_clip_set(s, p) : x11_clip_set(s, p);
    if (!ok) {
        ui_clip_unref(p);
        return UI_CLIP_FAILED;
    }
    return UI_CLIP_OK;
}

// Turns a URI list into NUL-separated paths, keeping local, UTF-8 file: entries.
static int32_t ui_clip_paths(const uint8_t *uris, size_t n, uint8_t **out, uint64_t *out_len) {
    if (n == 0u) return UI_CLIP_OK;
    uint8_t *paths = malloc(n + 1u);
    if (!paths) return UI_CLIP_FAILED;
    size_t o = 0u, i = 0u;
    while (i < n) {
        size_t start = i;
        while (i < n && uris[i] != '\r' && uris[i] != '\n' && uris[i] != 0u) i++;
        size_t line = i - start;
        i++;
        if (line == 0u || uris[start] == '#') continue;
        size_t at = o ? o + 1u : 0u;
        size_t got = ui_clip_uri_path(uris + start, line, paths + at);
        if (got == 0u || ui_utf8_clamp(paths + at, got, got) != got) continue;
        if (o) paths[o] = 0u;
        o = at + got;
    }
    if (o == 0u || o > UI_CLIP_FILES_MAX) {
        free(paths);
        return o ? UI_CLIP_FAILED : UI_CLIP_OK;
    }
    *out = paths;
    *out_len = o;
    return UI_CLIP_OK;
}

// On UI_CLIP_OK, `*out` is malloc'd for the caller, or NULL when the clipboard has none.
int32_t blood_linux_clip_get(uint32_t is_png, uint8_t **out, uint64_t *out_len) {
    if (!out || !out_len) return UI_CLIP_INVALID;
    *out = NULL;
    *out_len = 0uLL;
    uint64_t handle = 0uLL;
    UiHostBorrow borrow __attribute__((cleanup(ui_host_borrow_end))) = { .table = &g_shells };
    LinuxShell *s = ui_clip_pick(&handle);
    if (!s) return UI_CLIP_UNSUPPORTED;
    borrow.handle = handle;
    borrow.ptr = s;
    const char *mime = is_png ? UI_CLIP_PNG_MIME : UI_CLIP_URI_MIME;
    size_t cap = UI_CLIP_PNG_MAX, len = 0u;
    uint8_t *raw = NULL;
    bool ok = s->kind == UI_SURFACE_WAYLAND
        ? wayland_clip_get(s, mime, cap, &raw, &len)
        : x11_clip_get(s, mime, cap, &raw, &len);
    if (!ok) return UI_CLIP_FAILED;
    // While we own the selection, read our own data: asking ourselves over the wire would stall.
    UiClipPayload *own = NULL;
    if (s->kind == UI_SURFACE_WAYLAND) {
        const WlClipState *cs = wl_clip_find(s);
        if (cs && cs->owns_sel) own = cs->data;
    } else {
        const X11ClipState *cs = x11_clip_find(s);
        if (cs && cs->owns_sel) own = cs->data;
    }
    const UiClipRep *rep = ui_clip_rep(own, mime);
    if (rep) {
        free(raw);
        raw = malloc(rep->len);
        if (!raw) return UI_CLIP_FAILED;
        memcpy(raw, rep->data, rep->len);
        len = rep->len;
    }
    if (!is_png) {
        int32_t status = ui_clip_paths(raw, len, out, out_len);
        free(raw);
        return status;
    }
    if (len == 0u) {
        free(raw);
        return UI_CLIP_OK;
    }
    *out = raw;
    *out_len = len;
    return UI_CLIP_OK;
}

// FORK PATCH: #11: what a window of this thread is offering, so `ui.desktop` can read its own
// selection without waiting on the thread that has to send it. 1 when such a window owns it.
int32_t blood_linux_clip_own(const char *mime, uint8_t **out, uint64_t *out_len) {
    if (!mime || !out || !out_len) return 0;
    *out = NULL;
    *out_len = 0uLL;
    uint64_t handle = 0uLL;
    UiHostBorrow borrow __attribute__((cleanup(ui_host_borrow_end))) = { .table = &g_shells };
    LinuxShell *s = ui_clip_pick(&handle);
    if (!s) return 0;
    borrow.handle = handle;
    borrow.ptr = s;
    const UiClipPayload *payload = NULL;
    const uint8_t *text = NULL;
    size_t text_len = 0u;
    if (s->kind == UI_SURFACE_WAYLAND) {
        const WlClipState *cs = wl_clip_find(s);
        if (!cs || !cs->owns_sel) return 0;
        payload = cs->data;
        text = cs->buf;
        text_len = cs->len;
    } else {
        const X11ClipState *cs = x11_clip_find(s);
        if (!cs || !cs->owns_sel) return 0;
        payload = cs->data;
        text = cs->buf;
        text_len = cs->len;
    }
    const UiClipRep *rep = ui_clip_rep(payload, mime);
    if (rep) {
        text = rep->data;
        text_len = rep->len;
    } else if (payload || (strncmp(mime, "text/plain", 10u) != 0 && strcmp(mime, "UTF8_STRING") != 0
                           && strcmp(mime, "STRING") != 0 && strcmp(mime, "TEXT") != 0)) {
        return 1;
    }
    *out = malloc(text_len ? text_len : 1u);
    if (!*out) return 1;
    if (text_len) memcpy(*out, text, text_len);
    *out_len = text_len;
    return 1;
}
