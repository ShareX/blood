// FORK PATCH: #20: checks of the open and save dialogs against a stand-in portal on a private
// session bus that starts no service, built and run by linux_shell_tests.blood. No window and no
// dialog is opened. The one argument is an empty directory.
#include "shell_linux.c"
#include "../desktop/desktop_abi.h"

#include <stdio.h>

#define CHECK(x) \
    do { if (!(x)) { fprintf(stderr, "file dialog check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)

#if UI_LINUX_HAS_ATSPI
// What the stand-in answers next, and what it was asked.
static struct {
    dbus_uint32_t code;
    const char *uris[3], *next; // `next` is the answer after this one
    bool quit;
    char member[32], title[64], text[2048];
} g_portal;

static void describe(DBusMessageIter *it, char *out, size_t cap) {
    for (int type; (type = dbus_message_iter_get_arg_type(it)) != DBUS_TYPE_INVALID; dbus_message_iter_next(it)) {
        size_t at = strlen(out);
        DBusBasicValue v;
        if (type == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(it, &v);
            snprintf(out + at, cap - at, "'%s' ", v.str);
        } else if (type == DBUS_TYPE_BOOLEAN || type == DBUS_TYPE_UINT32) {
            dbus_message_iter_get_basic(it, &v);
            snprintf(out + at, cap - at, "%u ", v.u32);
        } else if (type == DBUS_TYPE_BYTE) {
            dbus_message_iter_get_basic(it, &v);
            snprintf(out + at, cap - at, "%c", v.byt ? v.byt : '0');
        } else {
            DBusMessageIter sub;
            dbus_message_iter_recurse(it, &sub);
            describe(&sub, out, cap);
        }
    }
}

static void *portal_main(void *arg) {
    DBusConnection *bus = arg;
    while (dbus_connection_read_write(bus, 200)) {
        DBusMessage *m;
        while ((m = dbus_connection_pop_message(bus)) != NULL) {
            if (!dbus_message_has_interface(m, "org.freedesktop.portal.FileChooser")) { dbus_message_unref(m); continue; }
            DBusMessageIter it;
            const char *title = "";
            snprintf(g_portal.member, sizeof(g_portal.member), "%s", dbus_message_get_member(m));
            dbus_message_iter_init(m, &it);
            dbus_message_iter_next(&it);
            dbus_message_iter_get_basic(&it, &title);
            snprintf(g_portal.title, sizeof(g_portal.title), "%s", title);
            dbus_message_iter_next(&it);
            g_portal.text[0] = 0;
            describe(&it, g_portal.text, sizeof(g_portal.text));

            char path[256], sender[64];
            const char *token = strstr(g_portal.text, "'handle_token' '");
            snprintf(sender, sizeof(sender), "%s", dbus_message_get_sender(m) + 1);
            for (char *p = sender; *p; p++) if (*p == '.') *p = '_';
            token = token ? token + 16 : "none'";
            snprintf(path, sizeof(path), "/org/freedesktop/portal/desktop/request/%s/%.*s", sender, (int)strcspn(token, "'"), token);
            const char *handle = path;
            DBusMessage *reply = dbus_message_new_method_return(m);
            dbus_message_append_args(reply, DBUS_TYPE_OBJECT_PATH, &handle, DBUS_TYPE_INVALID);
            DBusMessage *answer = dbus_message_new_signal(path, "org.freedesktop.portal.Request", "Response");
            dbus_message_set_destination(answer, dbus_message_get_sender(m));
            DBusMessageIter out, dict, entry, var, uris;
            const char *key = "uris";
            dbus_message_iter_init_append(answer, &out);
            dbus_message_iter_append_basic(&out, DBUS_TYPE_UINT32, &g_portal.code);
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &dict);
            ui_dlg_open_option(&dict, &entry, &var, key, "as");
            dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &uris);
            for (size_t i = 0u; i < 3u && g_portal.uris[i]; i++) dbus_message_iter_append_basic(&uris, DBUS_TYPE_STRING, &g_portal.uris[i]);
            dbus_message_iter_close_container(&var, &uris);
            ui_dlg_close_option(&dict, &entry, &var);
            dbus_message_iter_close_container(&out, &dict);
            g_portal.uris[0] = g_portal.next;
            g_portal.uris[1] = g_portal.next = NULL;
            // The answer may well come before the reply to the call.
            if (!g_portal.quit) dbus_connection_send(bus, answer, NULL);
            dbus_connection_send(bus, reply, NULL);
            dbus_connection_flush(bus);
            dbus_message_unref(answer);
            dbus_message_unref(reply);
            dbus_message_unref(m);
            if (g_portal.quit) {
                dbus_connection_close(bus);
                return NULL;
            }
        }
    }
    return NULL;
}

#define S(x) (const uint8_t *)(x), sizeof(x) - 1u

static uint8_t g_out[1024];

static int32_t take(int32_t status, uint64_t token, uint64_t len) {
    memset(g_out, 0, sizeof(g_out));
    if (status != BLOOD_DESKTOP_OK) return status;
    if (len >= sizeof(g_out) || blood_ui_desktop_result_copy(token, g_out, sizeof(g_out)) != len) return 99;
    blood_ui_desktop_result_free(token);
    return status;
}

static int32_t open_it(uint32_t flags) {
    uint64_t token = 0u, len = 0u;
    int32_t status = blood_ui_desktop_open_files(S("Pick a picture"), S("Use"), S("/tmp"), S("png\nJPeg"), flags, &token, &len);
    return take(status, token, len);
}

static int32_t save_it(const char *name) {
    uint64_t token = 0u, len = 0u;
    int32_t status = blood_ui_desktop_save_file(NULL, 0u, NULL, 0u, NULL, 0u, (const uint8_t *)name, strlen(name), S("png\njpg"), &token, &len);
    return take(status, token, len);
}

static void answers(const char *a, const char *b, const char *next) {
    g_portal.uris[0] = a;
    g_portal.uris[1] = b;
    g_portal.next = next;
}

static int check_filter(void) {
    LinuxShell s = { 0 };
    pthread_mutex_init(&s.mu, NULL);
    s.head = s.tail = INBOX_CAP - 3u; // across the end of the ring
    push(&s, (HostEvent){ .kind = EV_KEY, .a = 1 });
    push(&s, (HostEvent){ .kind = EV_DOWN });
    UiDlgWindow w = { .s = &s, .queued = 2u };
    static const uint32_t kinds[] = { EV_UP, EV_DOWN, EV_UP, EV_KEY, EV_TEXT, EV_SCROLL, EV_RESIZE, EV_BLUR };
    for (size_t i = 0u; i < sizeof(kinds) / sizeof(kinds[0]); i++) push(&s, (HostEvent){ .kind = kinds[i] });
    CHECK(!ui_dlg_filter(&w));
    static const uint32_t want[] = { EV_KEY, EV_DOWN, EV_UP, EV_RESIZE, EV_BLUR };
    for (size_t i = 0u; i < sizeof(want) / sizeof(want[0]); i++) CHECK(s.inbox[(s.head + i) % INBOX_CAP].kind == want[i]);
    CHECK((s.tail + INBOX_CAP - s.head) % INBOX_CAP == 5u);
    push(&s, (HostEvent){ .kind = EV_QUIT });
    CHECK(ui_dlg_filter(&w));
    w.quit = true; // it was closing before the dialog
    CHECK(!ui_dlg_filter(&w));
    return 0;
}

static int check_portal(const char *dir) {
    char file[512], uri[600], bare[600], other[600], want[600];
    // Nobody answers yet.
    CHECK(open_it(BLOOD_DESKTOP_OPEN_FILES) == BLOOD_DESKTOP_ERR_UNSUPPORTED);

    DBusConnection *bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    CHECK(bus != NULL);
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    CHECK(dbus_bus_request_name(bus, "org.freedesktop.portal.Desktop", 0u, NULL) == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, portal_main, bus) == 0);

    answers("file:///tmp/a%20b.png", "file:///tmp/c.png", NULL);
    CHECK(open_it(BLOOD_DESKTOP_OPEN_FILES | BLOOD_DESKTOP_OPEN_MULTI) == BLOOD_DESKTOP_OK);
    CHECK(memcmp(g_out, "/tmp/a b.png\0/tmp/c.png\0", 24u) == 0);
    CHECK(strcmp(g_portal.member, "OpenFile") == 0 && strcmp(g_portal.title, "Pick a picture") == 0);
    CHECK(strstr(g_portal.text, "'accept_label' 'Use'"));
    CHECK(strstr(g_portal.text, "'current_folder' /tmp0"));
    CHECK(strstr(g_portal.text, "'multiple' 1"));
    CHECK(strstr(g_portal.text, "'directory' 0"));
    CHECK(strstr(g_portal.text, "'filters' '*.png *.JPeg' 0 '*.[pP][nN][gG]' 0 '*.[jJ][pP][eE][gG]'"));

    answers("file:///tmp", NULL, NULL);
    CHECK(open_it(BLOOD_DESKTOP_OPEN_DIRS) == BLOOD_DESKTOP_OK && strcmp((char *)g_out, "/tmp") == 0);
    CHECK(strstr(g_portal.text, "'directory' 1") && !strstr(g_portal.text, "filters"));
    CHECK(open_it(BLOOD_DESKTOP_OPEN_DIRS | BLOOD_DESKTOP_OPEN_FILES) == BLOOD_DESKTOP_ERR_UNSUPPORTED);

    // One path this program cannot use fails the whole answer.
    answers("file:///tmp/a.png", "smb://server/b.png", NULL);
    CHECK(open_it(BLOOD_DESKTOP_OPEN_FILES | BLOOD_DESKTOP_OPEN_MULTI) == BLOOD_DESKTOP_ERR_FAILED);

    for (g_portal.code = 1u; g_portal.code <= 2u; g_portal.code++) {
        answers(NULL, NULL, NULL);
        CHECK(open_it(BLOOD_DESKTOP_OPEN_FILES) == BLOOD_DESKTOP_CANCELLED);
    }
    g_portal.code = 0u;

    // Saving: the extension is added, and a file it would then replace is asked about.
    snprintf(file, sizeof(file), "%s/there.png", dir);
    FILE *f = fopen(file, "w");
    CHECK(f && fclose(f) == 0);
    snprintf(uri, sizeof(uri), "file://%s/Shot%%201.2", dir);
    answers(uri, NULL, NULL);
    CHECK(save_it("Shot") == BLOOD_DESKTOP_OK);
    snprintf(want, sizeof(want), "%s/Shot 1.2.png", dir);
    CHECK(strcmp((char *)g_out, want) == 0 && strcmp(g_portal.title, "Save") == 0 && strcmp(g_portal.member, "SaveFile") == 0);
    CHECK(strstr(g_portal.text, "'current_name' 'Shot'") && !strstr(g_portal.text, "multiple"));
    snprintf(uri, sizeof(uri), "file://%s/there.jpg", dir);
    answers(uri, NULL, NULL);
    CHECK(save_it("x") == BLOOD_DESKTOP_OK && strstr((char *)g_out, "/there.jpg"));
    snprintf(bare, sizeof(bare), "file://%s/there", dir);
    snprintf(other, sizeof(other), "file://%s", file);
    answers(bare, NULL, other);
    CHECK(save_it("x") == BLOOD_DESKTOP_OK && strcmp((char *)g_out, file) == 0);
    CHECK(strstr(g_portal.text, "'current_name' 'there.png'"));
    CHECK(strstr(g_portal.text, "'current_folder'") && strstr(g_portal.text, dir));

    uint64_t token = 7u, len = 7u;
    CHECK(blood_ui_desktop_save_file(NULL, 0u, NULL, 0u, NULL, 0u, S("a/b"), NULL, 0u, &token, &len) == BLOOD_DESKTOP_ERR_INVALID_ARG);
    CHECK(token == 0u && len == 0u);
    CHECK(blood_ui_desktop_save_file(S("\xff"), NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, &token, &len) == BLOOD_DESKTOP_ERR_INVALID_ARG);
    CHECK(blood_ui_desktop_open_files(NULL, 0u, NULL, 0u, NULL, 0u, S("*.png"), 1u, &token, &len) == BLOOD_DESKTOP_ERR_INVALID_ARG);
    CHECK(blood_ui_desktop_open_files(NULL, 0u, NULL, 0u, NULL, 0u, S("png\n"), 1u, &token, &len) == BLOOD_DESKTOP_ERR_INVALID_ARG);
    CHECK(blood_ui_desktop_open_files(NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, 8u, &token, &len) == BLOOD_DESKTOP_ERR_INVALID_ARG);

    // A portal that goes away with the dialog open.
    g_portal.quit = true;
    CHECK(open_it(BLOOD_DESKTOP_OPEN_FILES) == BLOOD_DESKTOP_ERR_FAILED);
    pthread_join(thread, NULL);
    dbus_connection_unref(bus);
    return 0;
}
#endif

int main(int argc, char **argv) {
    if (argc != 2) return 2;
#if UI_LINUX_HAS_ATSPI
    if (check_filter() || check_portal(argv[1])) return 1;
#endif
    (void)argv;
    puts("file dialog ok");
    return 0;
}
