// FORK PATCH: #20: open and save dialogs for `ui.desktop` (desktop_stub.c), through the desktop
// portal (org.freedesktop.portal.FileChooser) every current Linux desktop has.
// Included by shell_linux.c. Statuses are the BLOOD_DESKTOP_* values in desktop_abi.h.
//
// The call blocks until the user answers, as on macOS and Windows. Meanwhile this thread's windows
// keep answering the desktop, so none is marked as hung, but clicks and keys they get are dropped.

#define UI_DLG_OK           0
#define UI_DLG_CANCELLED    1
#define UI_DLG_UNSUPPORTED (-1)
#define UI_DLG_INVALID     (-3)
#define UI_DLG_FAILED      (-4)

#define UI_DLG_SAVE  1u
#define UI_DLG_DIRS  2u
#define UI_DLG_MULTI 4u

#define UI_DLG_MAX_RESULT (16u * 1024u * 1024u)
#define UI_DLG_START_MS   30000 // the portal may have to be started first
#define UI_DLG_ASK_AGAIN  8

// Every text is UTF-8 with a zero at its end, or NULL. `exts_nl` is a newline-separated list of bare
// extensions. On UI_DLG_OK, `*out` is malloc'd and holds the zero-separated paths.
int32_t blood_linux_file_dialog(
    const char *title, const char *accept, const char *dir, const char *name, const char *exts_nl,
    uint32_t flags, uint8_t **out, uint64_t *out_len
);

#if UI_LINUX_HAS_ATSPI
#include <dbus/dbus.h>
#include <sys/stat.h>
UI_LINUX_DEP_LIB("dbus-1");

typedef struct UiDlgWindow {
    LinuxShell *s;
    uint64_t handle;
    uint32_t queued; // events that were waiting when the dialog opened
    bool quit;       // ... with a quit among them
    bool pressed;    // a press was dropped, so its release goes too
} UiDlgWindow;

typedef struct UiDlgWindows {
    UiDlgWindow w[UI_MAX_WINDOWS];
    uint32_t n;
    char parent[256];
#if UI_LINUX_HAS_WAYLAND_PROTO
    struct zxdg_exported_v2 *exported;
    LinuxShell *exported_owner;
#endif
} UiDlgWindows;

// Windows of this thread that are not in the list yet.
static bool ui_dlg_match(void *ptr, void *ctx) {
    const UiDlgWindows *all = ctx;
    for (uint32_t i = 0u; i < all->n; i++) if (all->w[i].s == ptr) return false;
    UiClipPick any = { .level = 3 };
    return ui_clip_pick_match(ptr, &any);
}

static bool ui_dlg_quit_locked(const LinuxShell *s) {
    if (s->quit_pending) return true;
    for (uint32_t i = s->head; i != s->tail; i = (i + 1u) % INBOX_CAP) if (s->inbox[i].kind == EV_QUIT) return true;
    return false;
}

static bool ui_dlg_is_input(uint32_t kind) {
    return kind == EV_DOWN || kind == EV_SCROLL || kind == EV_KEY || kind == EV_TEXT;
}

// Drops what the user did to this window while the dialog was up. True when they closed it.
static bool ui_dlg_filter(UiDlgWindow *w) {
    LinuxShell *s = w->s;
    pthread_mutex_lock(&s->mu);
    uint32_t count = (s->tail + INBOX_CAP - s->head) % INBOX_CAP;
    uint32_t keep = count < w->queued ? count : w->queued;
    uint32_t to = (s->head + keep) % INBOX_CAP;
    for (uint32_t i = keep; i < count; i++) {
        HostEvent ev = s->inbox[(s->head + i) % INBOX_CAP];
        if (ui_dlg_is_input(ev.kind)) {
            if (ev.kind == EV_DOWN) w->pressed = true;
            continue;
        }
        if (ev.kind == EV_UP && w->pressed) continue;
        s->inbox[to] = ev;
        to = (to + 1u) % INBOX_CAP;
    }
    s->tail = to;
    bool quit = !w->quit && ui_dlg_quit_locked(s);
    pthread_mutex_unlock(&s->mu);
    return quit;
}

#if UI_LINUX_HAS_WAYLAND_PROTO
static void ui_dlg_exported(void *d, struct zxdg_exported_v2 *e, const char *handle) {
    (void)e;
    UiDlgWindows *all = d;
    if (!handle || !handle[0]) return;
    int wrote = snprintf(all->parent, sizeof(all->parent), "wayland:%s", handle);
    if (wrote < 0 || (size_t)wrote >= sizeof(all->parent) || !dbus_validate_utf8(all->parent, NULL)) {
        all->parent[0] = 0;
    }
}
static const struct zxdg_exported_v2_listener ui_dlg_exported_l = { .handle = ui_dlg_exported };
#endif

// Borrows this thread's windows, and names the one the dialog belongs to.
static void ui_dlg_windows_begin(UiDlgWindows *all) {
    while (all->n < UI_MAX_WINDOWS) {
        uint64_t handle = 0uLL;
        LinuxShell *s = ui_host_table_borrow_matching(&g_shells, ui_dlg_match, all, &handle);
        if (!s) break;
        UiDlgWindow *w = &all->w[all->n++];
        *w = (UiDlgWindow){ .s = s, .handle = handle };
        pthread_mutex_lock(&s->mu);
        w->queued = (s->tail + INBOX_CAP - s->head) % INBOX_CAP;
        w->quit = ui_dlg_quit_locked(s);
        pthread_mutex_unlock(&s->mu);
    }
    LinuxShell *owner = NULL;
    for (uint32_t i = 0u; i < all->n; i++) if (!owner || all->w[i].s->focused) owner = all->w[i].s;
    if (!owner) return;
    if (owner->kind == UI_SURFACE_XCB) {
        snprintf(all->parent, sizeof(all->parent), "x11:%x", owner->xwin);
        return;
    }
#if UI_LINUX_HAS_WAYLAND_PROTO
    // Only an ordinary window can be named: asking for a panel ends the connection.
    WaylandRegistry *reg = wayland_registry(owner);
    if (!reg || !reg->exporter || !owner->xdg_top || !owner->configured) return;
    all->exported = zxdg_exporter_v2_export_toplevel(reg->exporter, owner->wl_surf);
    if (!all->exported) return;
    all->exported_owner = owner;
    zxdg_exported_v2_add_listener(all->exported, &ui_dlg_exported_l, all);
    uint64_t until = mono_ns() + 1000000000uLL;
    while (!all->parent[0] && !owner->dead && mono_ns() < until) {
        if (!wayland_wait(owner, 0, 50)) shell_die(owner);
        else wayland_dispatch_pending(owner);
    }
#endif
}

static void ui_dlg_windows_end(UiDlgWindows *all) {
#if UI_LINUX_HAS_WAYLAND_PROTO
    if (all->exported) {
        zxdg_exported_v2_destroy(all->exported);
        if (all->exported_owner && !all->exported_owner->dead && all->exported_owner->wl_dpy) {
            (void)wl_display_flush(all->exported_owner->wl_dpy);
        }
    }
#endif
    for (uint32_t i = 0u; i < all->n; i++) {
        UiHostBorrow borrow = { .table = &g_shells, .handle = all->w[i].handle, .ptr = all->w[i].s };
        ui_host_borrow_end(&borrow);
    }
}

// Waits for the bus or a window, and lets every window answer the desktop. True when one was closed.
static bool ui_dlg_pump(UiDlgWindows *all, DBusConnection *bus) {
    struct pollfd fds[1u + UI_MAX_WINDOWS];
    int bus_fd = -1;
    if (!dbus_connection_get_unix_fd(bus, &bus_fd)) bus_fd = -1;
    fds[0] = (struct pollfd){ .fd = bus_fd, .events = POLLIN };
    for (uint32_t i = 0u; i < all->n; i++) {
        LinuxShell *s = all->w[i].s;
        int fd = -1;
        if (!s->dead) fd = s->kind == UI_SURFACE_WAYLAND ? wl_display_get_fd(s->wl_dpy) : xcb_get_file_descriptor(s->xcb);
        fds[1u + i] = (struct pollfd){ .fd = fd, .events = POLLIN };
    }
    (void)poll(fds, 1u + all->n, 250);
    bool closed = false;
    for (uint32_t i = 0u; i < all->n; i++) {
        LinuxShell *s = all->w[i].s;
        if (s->dead) { closed = true; continue; }
        if (s->kind == UI_SURFACE_WAYLAND) {
            if (!wayland_wait(s, 0, 0)) shell_die(s);
            else wayland_dispatch_pending(s);
        } else {
            pump_x11(s);
            if (xcb_connection_has_error(s->xcb)) shell_die(s);
            else xcb_flush(s->xcb);
        }
        if (ui_dlg_filter(&all->w[i]) || s->dead) closed = true;
    }
    return closed;
}

// ---- Request ----

static void ui_dlg_open_option(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *var, const char *key, const char *sig) {
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, entry);
    dbus_message_iter_append_basic(entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(entry, DBUS_TYPE_VARIANT, sig, var);
}

static void ui_dlg_close_option(DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *var) {
    dbus_message_iter_close_container(entry, var);
    dbus_message_iter_close_container(dict, entry);
}

static void ui_dlg_text(DBusMessageIter *dict, const char *key, const char *value) {
    if (!value || !value[0]) return;
    DBusMessageIter entry, var;
    ui_dlg_open_option(dict, &entry, &var, key, "s");
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &value);
    ui_dlg_close_option(dict, &entry, &var);
}

static void ui_dlg_flag(DBusMessageIter *dict, const char *key, bool on) {
    DBusMessageIter entry, var;
    dbus_bool_t value = on ? TRUE : FALSE;
    ui_dlg_open_option(dict, &entry, &var, key, "b");
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &value);
    ui_dlg_close_option(dict, &entry, &var);
}

// A folder goes as bytes with their closing zero.
static void ui_dlg_folder(DBusMessageIter *dict, const char *path) {
    DBusMessageIter entry, var, bytes;
    ui_dlg_open_option(dict, &entry, &var, "current_folder", "ay");
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "y", &bytes);
    dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &path, (int)strlen(path) + 1);
    dbus_message_iter_close_container(&var, &bytes);
    ui_dlg_close_option(dict, &entry, &var);
}

// "*.png" for ext "png", or with `any_case` "*.[pP][nN][gG]": the dialogs tell cases apart.
static void ui_dlg_glob(const char *ext, size_t n, bool any_case, char *out, size_t cap) {
    size_t o = (size_t)snprintf(out, cap, "*.");
    for (size_t i = 0u; i < n && o + 5u < cap; i++) {
        char c = ext[i];
        char low = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
        if (any_case && low >= 'a' && low <= 'z') {
            out[o++] = '[';
            out[o++] = low;
            out[o++] = (char)(low - 32);
            out[o++] = ']';
        } else {
            out[o++] = c;
        }
    }
    o = ui_utf8_clamp((const uint8_t *)out, o, o);
    out[o] = 0;
}

// One filter with every extension: a(sa(us)).
static void ui_dlg_filters(DBusMessageIter *dict, const char *exts) {
    if (!exts || !exts[0]) return;
    char label[128], glob[256];
    size_t at = 0u;
    label[0] = 0;
    for (const char *e = exts; *e;) {
        size_t n = strcspn(e, "\n");
        ui_dlg_glob(e, n, false, glob, sizeof(glob));
        size_t need = strlen(glob) + (at ? 1u : 0u);
        if (at + need + 5u > sizeof(label)) {
            if (at) snprintf(label + at, sizeof(label) - at, " ...");
            break;
        }
        at += (size_t)snprintf(label + at, sizeof(label) - at, "%s%s", at ? " " : "", glob);
        e += n + (e[n] ? 1u : 0u);
    }
    const char *shown = label[0] ? label : "Files";
    DBusMessageIter entry, var, list, filter, globs, pair;
    ui_dlg_open_option(dict, &entry, &var, "filters", "a(sa(us))");
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(sa(us))", &list);
    dbus_message_iter_open_container(&list, DBUS_TYPE_STRUCT, NULL, &filter);
    dbus_message_iter_append_basic(&filter, DBUS_TYPE_STRING, &shown);
    dbus_message_iter_open_container(&filter, DBUS_TYPE_ARRAY, "(us)", &globs);
    for (const char *e = exts; *e;) {
        size_t n = strcspn(e, "\n");
        ui_dlg_glob(e, n, true, glob, sizeof(glob));
        const char *text = glob;
        dbus_uint32_t kind = 0u; // a glob, not a MIME type
        dbus_message_iter_open_container(&globs, DBUS_TYPE_STRUCT, NULL, &pair);
        dbus_message_iter_append_basic(&pair, DBUS_TYPE_UINT32, &kind);
        dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &text);
        dbus_message_iter_close_container(&globs, &pair);
        e += n + (e[n] ? 1u : 0u);
    }
    dbus_message_iter_close_container(&filter, &globs);
    dbus_message_iter_close_container(&list, &filter);
    dbus_message_iter_close_container(&var, &list);
    ui_dlg_close_option(dict, &entry, &var);
}

// ---- Answer ----

// Code 1 is Cancel and 2 is any other end, such as the dialog's own close button.
static int32_t ui_dlg_response(DBusMessage *m, uint8_t **out, uint64_t *out_len) {
    DBusMessageIter it, dict;
    dbus_uint32_t code = 2u;
    if (!dbus_message_iter_init(m, &it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_UINT32) return UI_DLG_FAILED;
    dbus_message_iter_get_basic(&it, &code);
    if (code != 0u) return UI_DLG_CANCELLED;
    if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return UI_DLG_FAILED;
    uint8_t *paths = NULL;
    size_t len = 0u;
    dbus_message_iter_recurse(&it, &dict);
    for (; dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&dict)) {
        DBusMessageIter entry, var, uris;
        const char *key = NULL;
        dbus_message_iter_recurse(&dict, &entry);
        if (dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_STRING) continue;
        dbus_message_iter_get_basic(&entry, &key);
        if (strcmp(key, "uris") != 0 || !dbus_message_iter_next(&entry)
            || dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT) continue;
        dbus_message_iter_recurse(&entry, &var);
        if (dbus_message_iter_get_arg_type(&var) != DBUS_TYPE_ARRAY || paths) continue;
        dbus_message_iter_recurse(&var, &uris);
        for (; dbus_message_iter_get_arg_type(&uris) == DBUS_TYPE_STRING; dbus_message_iter_next(&uris)) {
            const char *uri = NULL;
            dbus_message_iter_get_basic(&uris, &uri);
            size_t n = strlen(uri);
            if (len + 2u > UI_DLG_MAX_RESULT || n > UI_DLG_MAX_RESULT - len - 2u) goto bad;
            uint8_t *more = realloc(paths, len + n + 2u);
            if (!more) goto bad;
            paths = more;
            size_t at = len ? len + 1u : 0u;
            size_t got = ui_clip_uri_path((const uint8_t *)uri, n, paths + at);
            // Leaving one out would act on fewer files than the user picked.
            if (got == 0u || ui_utf8_clamp(paths + at, got, got) != got) goto bad;
            if (len) paths[len] = 0u;
            len = at + got;
        }
    }
    if (len == 0u) goto bad;
    *out = paths;
    *out_len = len;
    return UI_DLG_OK;
bad:
    free(paths);
    return UI_DLG_FAILED;
}

static void ui_dlg_dismiss(DBusConnection *bus, const char *path) {
    DBusMessage *m = dbus_message_new_method_call("org.freedesktop.portal.Desktop", path, "org.freedesktop.portal.Request", "Close");
    if (!m) return;
    dbus_message_set_no_reply(m, TRUE);
    dbus_connection_send(bus, m, NULL);
    dbus_connection_flush(bus);
    dbus_message_unref(m);
}

static int32_t ui_dlg_ask(
    DBusConnection *bus, UiDlgWindows *all, uint32_t turn, const char *title, const char *accept,
    const char *dir, const char *name, const char *exts, uint32_t flags, uint8_t **out, uint64_t *out_len
) {
    char token[64], sender[128], path[512];
    snprintf(token, sizeof(token), "blood%ld_%u", (long)getpid(), turn);
    const char *unique = dbus_bus_get_unique_name(bus);
    snprintf(sender, sizeof(sender), "%s", unique && unique[0] == ':' ? unique + 1 : "");
    for (char *p = sender; *p; p++) if (*p == '.') *p = '_';
    snprintf(path, sizeof(path), "/org/freedesktop/portal/desktop/request/%s/%s", sender, token);

    DBusMessage *call = dbus_message_new_method_call(
        "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.FileChooser", (flags & UI_DLG_SAVE) ? "SaveFile" : "OpenFile");
    if (!call) return UI_DLG_FAILED;
    DBusMessageIter it, dict;
    const char *parent = all->parent, *heading = title && title[0] ? title : ((flags & UI_DLG_SAVE) ? "Save" : "Open");
    dbus_message_iter_init_append(call, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &parent);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &heading);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    ui_dlg_text(&dict, "handle_token", token);
    ui_dlg_text(&dict, "accept_label", accept);
    ui_dlg_flag(&dict, "modal", true);
    if (dir) ui_dlg_folder(&dict, dir);
    if (flags & UI_DLG_SAVE) {
        ui_dlg_text(&dict, "current_name", name);
    } else {
        ui_dlg_flag(&dict, "multiple", (flags & UI_DLG_MULTI) != 0u);
        ui_dlg_flag(&dict, "directory", (flags & UI_DLG_DIRS) != 0u);
    }
    if (!(flags & UI_DLG_DIRS)) ui_dlg_filters(&dict, exts);
    dbus_message_iter_close_container(&it, &dict);
    dbus_uint32_t serial = 0u;
    bool sent = dbus_connection_send(bus, call, &serial);
    dbus_message_unref(call);
    if (!sent) return UI_DLG_FAILED;
    dbus_connection_flush(bus);

    bool accepted = false;
    uint64_t start_by = mono_ns() + (uint64_t)UI_DLG_START_MS * 1000000uLL;
    for (;;) {
        if (!dbus_connection_read_write(bus, 0)) return UI_DLG_FAILED;
        DBusMessage *m;
        int32_t status = 2;
        while (status == 2 && (m = dbus_connection_pop_message(bus)) != NULL) {
            int type = dbus_message_get_type(m);
            const char *from = dbus_message_get_path(m);
            if (type == DBUS_MESSAGE_TYPE_ERROR && dbus_message_get_reply_serial(m) == serial) {
                // No portal, or one without a file dialog.
                status = UI_DLG_UNSUPPORTED;
            } else if (type == DBUS_MESSAGE_TYPE_METHOD_RETURN && dbus_message_get_reply_serial(m) == serial) {
                const char *got = NULL;
                accepted = true;
                if (dbus_message_get_args(m, NULL, DBUS_TYPE_OBJECT_PATH, &got, DBUS_TYPE_INVALID) && got)
                    snprintf(path, sizeof(path), "%s", got);
            } else if (dbus_message_is_signal(m, "org.freedesktop.portal.Request", "Response") && from && strcmp(from, path) == 0) {
                status = ui_dlg_response(m, out, out_len);
            } else if (accepted && dbus_message_is_signal(m, DBUS_INTERFACE_DBUS, "NameOwnerChanged")) {
                // The portal is gone, so its answer never comes.
                const char *who = NULL, *was = NULL, *now = NULL;
                if (dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &who, DBUS_TYPE_STRING, &was, DBUS_TYPE_STRING, &now, DBUS_TYPE_INVALID)
                    && strcmp(who, "org.freedesktop.portal.Desktop") == 0 && was[0]) status = UI_DLG_FAILED;
            }
            dbus_message_unref(m);
        }
        if (status != 2) return status;
        if (!accepted && mono_ns() > start_by) return UI_DLG_UNSUPPORTED;
        if (ui_dlg_pump(all, bus)) {
            ui_dlg_dismiss(bus, path);
            return UI_DLG_CANCELLED;
        }
    }
}

// A name typed without an extension gets the first one offered. "Shot 1.2" has none either.
static bool ui_dlg_needs_ext(const char *path) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) return true;
    size_t digits = strspn(dot + 1, "0123456789");
    return dot[1 + digits] == 0;
}

int32_t blood_linux_file_dialog(
    const char *title, const char *accept, const char *dir, const char *name, const char *exts_nl,
    uint32_t flags, uint8_t **out, uint64_t *out_len
) {
    if (!out || !out_len) return UI_DLG_INVALID;
    *out = NULL;
    *out_len = 0uLL;
    const char *texts[] = { title, accept, name, exts_nl };
    for (size_t i = 0u; i < sizeof(texts) / sizeof(texts[0]); i++)
        if (texts[i] && !dbus_validate_utf8(texts[i], NULL)) return UI_DLG_INVALID;
    if (name && strchr(name, '/')) return UI_DLG_INVALID;

    char *folder = NULL;
    if (dir && dir[0]) {
        size_t n = 0u;
        uint8_t *full = ui_clip_absolute((const uint8_t *)dir, strlen(dir), &n);
        folder = full ? realloc(full, n + 1u) : NULL;
        if (!folder) { free(full); return UI_DLG_FAILED; }
        folder[n] = 0;
    }
    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    if (!bus) { free(folder); return UI_DLG_UNSUPPORTED; }
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    // Listen before asking, so a fast answer cannot be missed.
    dbus_bus_add_match(bus, "type='signal',interface='org.freedesktop.portal.Request',member='Response'", NULL);
    dbus_bus_add_match(bus, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.portal.Desktop'", NULL);

    UiDlgWindows all = { 0 };
    ui_dlg_windows_begin(&all);
    char *typed = NULL;
    int32_t status = UI_DLG_FAILED;
    for (uint32_t turn = 0u; turn < UI_DLG_ASK_AGAIN; turn++) {
        status = ui_dlg_ask(bus, &all, turn, title, accept, folder, typed ? typed : name, exts_nl, flags, out, out_len);
        if (status != UI_DLG_OK || !(flags & UI_DLG_SAVE)) break;
        // One path to save to. Keep only the first should a portal send more.
        size_t n = strnlen((const char *)*out, (size_t)*out_len);
        size_t ext = exts_nl ? strcspn(exts_nl, "\n") : 0u;
        char *path = realloc(*out, n + ext + 2u);
        if (!path) { free(*out); *out = NULL; *out_len = 0uLL; status = UI_DLG_FAILED; break; }
        path[n] = 0;
        *out = (uint8_t *)path;
        *out_len = n;
        if (ext == 0u || !ui_dlg_needs_ext(path)) break;
        path[n] = '.';
        memcpy(path + n + 1u, exts_nl, ext);
        path[n + 1u + ext] = 0;
        *out_len = n + 1u + ext;
        struct stat st;
        if (lstat(path, &st) != 0) break;
        // The dialog asked about the name without its extension, and this file exists: ask with the
        // whole name, so that nothing is replaced without a question.
        free(typed);
        free(folder);
        char *slash = strrchr(path, '/');
        typed = strdup(slash + 1);
        slash[slash == path ? 1 : 0] = 0;
        folder = path;
        *out = NULL;
        *out_len = 0uLL;
        status = UI_DLG_FAILED;
        if (!typed) break;
    }
    ui_dlg_windows_end(&all);
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
    free(typed);
    free(folder);
    return status;
}
#else
int32_t blood_linux_file_dialog(
    const char *title, const char *accept, const char *dir, const char *name, const char *exts_nl,
    uint32_t flags, uint8_t **out, uint64_t *out_len
) {
    (void)title; (void)accept; (void)dir; (void)name; (void)exts_nl; (void)flags;
    if (out) *out = NULL;
    if (out_len) *out_len = 0uLL;
    return UI_DLG_UNSUPPORTED;
}
#endif
