// FORK PATCH: #11: checks of the Linux format clipboard against a private X server, built and run by
// desktop_tests.blood under xvfb-run. The one argument is an empty directory for the stand-in
// wl-paste. It never reaches the user's clipboard: WAYLAND_DISPLAY is replaced before any read.
#define _GNU_SOURCE
#include "desktop_abi.h"
#include "linux/clip_formats_linux.h"

#include <sys/stat.h>

#define CHECK(x) \
    do { if (!(x)) { fprintf(stderr, "clip formats check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)

#ifdef CF_HAS_XCB
#define BIG_LEN 1000000u
#define SMALL_LEN 300000u
#define CHUNK 65536u
#define SENDS 8u

typedef struct Send {
    xcb_window_t to;
    xcb_atom_t property, type;
    size_t at, len;
    bool live;
} Send;

static struct {
    xcb_connection_t *c;
    xcb_window_t win;
    xcb_atom_t targets, incr, a, b, bad;
    Send send[SENDS];
} g_owner;

static uint8_t g_pattern[BIG_LEN];

static xcb_atom_t atom_of(xcb_connection_t *c, const char *name) {
    xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)strlen(name), name), NULL);
    xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    free(r);
    return a;
}

static void owner_request(const xcb_selection_request_event_t *rq) {
    xcb_selection_notify_event_t done = { .response_type = XCB_SELECTION_NOTIFY, .time = rq->time,
        .requestor = rq->requestor, .selection = rq->selection, .target = rq->target, .property = rq->property };
    if (rq->target == g_owner.targets) {
        xcb_atom_t list[] = { g_owner.targets, g_owner.a, g_owner.b, g_owner.bad };
        xcb_change_property(g_owner.c, XCB_PROP_MODE_REPLACE, rq->requestor, rq->property, XCB_ATOM_ATOM, 32, 4, list);
    } else if (rq->target == g_owner.a || rq->target == g_owner.b) {
        uint32_t len = rq->target == g_owner.a ? BIG_LEN : SMALL_LEN;
        uint32_t events = XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(g_owner.c, rq->requestor, XCB_CW_EVENT_MASK, &events);
        xcb_change_property(g_owner.c, XCB_PROP_MODE_REPLACE, rq->requestor, rq->property, g_owner.incr, 32, 1, &len);
        for (uint32_t i = 0u; i < SENDS; i++) {
            if (g_owner.send[i].live) continue;
            g_owner.send[i] = (Send){ .to = rq->requestor, .property = rq->property, .type = rq->target, .len = len, .live = true };
            break;
        }
    } else {
        done.property = XCB_ATOM_NONE;
    }
    xcb_send_event(g_owner.c, 0, rq->requestor, 0, (const char *)&done);
}

static void owner_next_chunk(const xcb_property_notify_event_t *pn) {
    for (uint32_t i = 0u; i < SENDS; i++) {
        Send *s = &g_owner.send[i];
        if (!s->live || s->to != pn->window || s->property != pn->atom) continue;
        size_t n = s->len - s->at;
        if (n > CHUNK) n = CHUNK;
        xcb_change_property(g_owner.c, XCB_PROP_MODE_REPLACE, s->to, s->property, s->type, 8, (uint32_t)n, g_pattern + s->at);
        s->at += n;
        if (n == 0u) s->live = false;
        return;
    }
}

static void *owner_run(void *arg) {
    (void)arg;
    xcb_generic_event_t *ev;
    while ((ev = xcb_wait_for_event(g_owner.c)) != NULL) {
        uint8_t type = ev->response_type & 0x7fu;
        if (type == XCB_SELECTION_REQUEST) owner_request((const xcb_selection_request_event_t *)ev);
        if (type == XCB_PROPERTY_NOTIFY) {
            const xcb_property_notify_event_t *pn = (const xcb_property_notify_event_t *)ev;
            if (pn->state == XCB_PROPERTY_DELETE) owner_next_chunk(pn);
        }
        free(ev);
        xcb_flush(g_owner.c);
    }
    return NULL;
}

static bool owner_start(void) {
    g_owner.c = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(g_owner.c)) return false;
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(g_owner.c)).data;
    g_owner.win = xcb_generate_id(g_owner.c);
    xcb_create_window(g_owner.c, XCB_COPY_FROM_PARENT, g_owner.win, screen->root, 0, 0, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, NULL);
    g_owner.targets = atom_of(g_owner.c, "TARGETS");
    g_owner.incr = atom_of(g_owner.c, "INCR");
    g_owner.a = atom_of(g_owner.c, "x/a");
    g_owner.b = atom_of(g_owner.c, "x/b");
    g_owner.bad = atom_of(g_owner.c, "x/\xff\xfe");
    xcb_set_selection_owner(g_owner.c, g_owner.win, atom_of(g_owner.c, "CLIPBOARD"), XCB_CURRENT_TIME);
    free(xcb_get_input_focus_reply(g_owner.c, xcb_get_input_focus(g_owner.c), NULL));
    pthread_t thread;
    return pthread_create(&thread, NULL, owner_run, NULL) == 0 && pthread_detach(thread) == 0;
}

static bool formats_are(const char *want, size_t want_len) {
    uint8_t *out = NULL;
    uint64_t len = 0uLL;
    bool same = cf_formats(&out, &len) == BLOOD_DESKTOP_OK && len == want_len
        && (len == 0u || memcmp(out, want, want_len) == 0);
    free(out);
    return same;
}

// A read cut at the limit must leave the next one whole.
static int check_read_after_cut(void) {
    static const char names[] = "x/a\0x/b";
    CHECK(formats_are(names, sizeof(names) - 1u)); // the name that is not UTF-8 is left out
    uint8_t *out = NULL;
    uint64_t len = 0uLL;
    bool present = false, cut = false;
    CHECK(cf_read("x/a", 100000u, &out, &len, &present, &cut) == BLOOD_DESKTOP_OK);
    CHECK(present && cut && len == 100000u && memcmp(out, g_pattern, len) == 0);
    free(out);
    CHECK(cf_read("x/b", 2000000u, &out, &len, &present, &cut) == BLOOD_DESKTOP_OK);
    CHECK(present && !cut && len == SMALL_LEN && memcmp(out, g_pattern, len) == 0);
    free(out);
    CHECK(cf_read("x/a", 2000000u, &out, &len, &present, &cut) == BLOOD_DESKTOP_OK);
    CHECK(present && !cut && len == BIG_LEN && memcmp(out, g_pattern, len) == 0);
    free(out);
    uint64_t owned = 0uLL, emptied = 0uLL;
    CHECK(cf_sequence(&owned) == BLOOD_DESKTOP_OK);
    CHECK(cf_clear() == BLOOD_DESKTOP_OK);
    CHECK(cf_sequence(&emptied) == BLOOD_DESKTOP_OK && emptied != owned);
    CHECK(formats_are("", 0u));
    return 0;
}

static bool stand_in(const char *path, const char *body) {
    FILE *f = fopen(path, "w");
    if (!f) return false;
    bool ok = fputs(body, f) >= 0;
    return fclose(f) == 0 && ok && chmod(path, 0700) == 0;
}

// A Wayland session that cannot be read: an error, never an empty clipboard and never the X one.
static int check_session_without_data_control(const char *dir) {
    char script[4096];
    CHECK(snprintf(script, sizeof(script), "%s/wl-paste", dir) < (int)sizeof(script));
    CHECK(setenv("WAYLAND_DISPLAY", "/nonexistent/wayland", 1) == 0);
    CHECK(setenv("PATH", dir, 1) == 0);

    uint8_t *out = NULL;
    uint64_t len = 0uLL;
    CHECK(cf_formats(&out, &len) == BLOOD_DESKTOP_ERR_UNSUPPORTED && out == NULL);

    CHECK(stand_in(script, "#!/bin/sh\necho 'Failed to connect to a Wayland server' >&2\nexit 1\n"));
    CHECK(cf_formats(&out, &len) == BLOOD_DESKTOP_ERR_FAILED && out == NULL);

    CHECK(stand_in(script, "#!/bin/sh\necho 'Nothing is copied' >&2\nexit 1\n"));
    CHECK(formats_are("", 0u));

    CHECK(stand_in(script, "#!/bin/sh\nif [ \"$1\" = --list-types ]; then printf 'text/plain\\nimage/png\\n'; else printf hello; fi\n"));
    static const char names[] = "text/plain\0image/png";
    CHECK(formats_are(names, sizeof(names) - 1u));
    bool present = false, cut = false;
    CHECK(cf_read("text/plain", 3u, &out, &len, &present, &cut) == BLOOD_DESKTOP_OK);
    CHECK(present && cut && len == 3u && memcmp(out, "hel", 3u) == 0);
    free(out);
    CHECK(unlink(script) == 0);
    return 0;
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    for (size_t i = 0u; i < BIG_LEN; i++) g_pattern[i] = (uint8_t)(i * 31u + i / 251u);
    CHECK(unsetenv("WAYLAND_DISPLAY") == 0);
    CHECK(owner_start());
    if (check_read_after_cut()) return 1;
    return check_session_without_data_control(argv[1]);
}
#else
int main(void) { return 0; }
#endif
