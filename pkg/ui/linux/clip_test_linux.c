// FORK PATCH: #5: headless checks of the file and PNG clipboard, built and run by
// linux_shell_tests.blood. It includes the host so the static helpers are reachable, and opens
// no window.
#include "shell_linux.c"
#include "../desktop/desktop_abi.h"

#include <stdio.h>

#define CHECK(x) \
    do { if (!(x)) { fprintf(stderr, "clip check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static size_t decode(const char *line, uint8_t *out) {
    return ui_clip_uri_path((const uint8_t *)line, strlen(line), out);
}

static bool decodes_to(const char *line, const char *want) {
    uint8_t out[512];
    size_t n = decode(line, out);
    return n == strlen(want) && memcmp(out, want, n) == 0;
}

static bool rep_is(const UiClipPayload *p, const char *mime, const char *want) {
    const UiClipRep *r = ui_clip_rep(p, mime);
    return r && r->len == strlen(want) && memcmp(r->data, want, r->len) == 0;
}

static int check_encoding(void) {
    static const char path[] = "/tmp/a b/\xc5\xbc#%?.txt";
    static const char uri[] = "file:///tmp/a%20b/%C5%BC%23%25%3F.txt";
    uint8_t out[256];
    size_t n = ui_clip_uri_put(out, (const uint8_t *)path, strlen(path));
    CHECK(n == strlen(uri) && memcmp(out, uri, n) == 0);
    static const char plain[] = "/aZ09-._~/x";
    n = ui_clip_uri_put(out, (const uint8_t *)plain, strlen(plain));
    CHECK(n == 7u + strlen(plain) && memcmp(out + 7, plain, strlen(plain)) == 0);
    CHECK(decodes_to(uri, path));
    CHECK(decodes_to("file:///tmp/za%c5%bc", "/tmp/za\xc5\xbc"));
    return 0;
}

static int check_filtering(void) {
    CHECK(decodes_to("file:///tmp/c", "/tmp/c"));
    CHECK(decodes_to("FILE:///tmp/c", "/tmp/c"));
    CHECK(decodes_to("file:/tmp/c", "/tmp/c"));
    CHECK(decodes_to("file://localhost/tmp/c", "/tmp/c"));
    CHECK(decodes_to("file://LocalHost/tmp/c", "/tmp/c"));
    char self[256] = { 0 }, line[512];
    CHECK(gethostname(self, sizeof(self) - 1u) == 0);
    snprintf(line, sizeof(line), "file://%s/tmp/c", self);
    CHECK(decodes_to(line, "/tmp/c"));
    uint8_t out[64];
    static const char *rejected[] = {
        "https://example.com/x", "file://otherhost.invalid/x", "file://local/x", "file:relative",
        "file://", "file:///bad%zz", "file:///short%2", "file:///nul%00", "/tmp/c", "file",
    };
    for (size_t i = 0u; i < sizeof(rejected) / sizeof(rejected[0]); i++) CHECK(decode(rejected[i], out) == 0u);

    static const char list[] = "\x23 comment\r\nfile:///tmp/a%20b\r\nhttps://example.com/x\r\n"
        "file://otherhost.invalid/x\r\nfile:///bad-utf8-%FF\r\n\r\nfile:///tmp/c\n";
    static const char want[] = "/tmp/a b\0/tmp/c";
    uint8_t *paths = NULL;
    uint64_t len = 0u;
    CHECK(ui_clip_paths((const uint8_t *)list, sizeof(list) - 1u, &paths, &len) == UI_CLIP_OK);
    CHECK(paths && len == sizeof(want) - 1u && memcmp(paths, want, len) == 0);
    free(paths);

    static const char remote[] = "https://example.com/x\r\n";
    paths = NULL;
    len = 0u;
    CHECK(ui_clip_paths((const uint8_t *)remote, sizeof(remote) - 1u, &paths, &len) == UI_CLIP_OK);
    CHECK(paths == NULL && len == 0u);
    CHECK(ui_clip_paths(NULL, 0u, &paths, &len) == UI_CLIP_OK && paths == NULL);
    return 0;
}

static int check_formats(void) {
    static const char nul[] = "/a\0/b c";
    UiClipPayload *p = ui_clip_new_files((const uint8_t *)nul, sizeof(nul) - 1u);
    CHECK(p);
    CHECK(rep_is(p, UI_CLIP_URI_MIME, "file:///a\r\nfile:///b%20c\r\n"));
    CHECK(rep_is(p, UI_CLIP_GNOME_MIME, "copy\nfile:///a\nfile:///b%20c"));
    CHECK(rep_is(p, "text/plain;charset=utf-8", "/a\n/b c"));
    CHECK(rep_is(p, "UTF8_STRING", "/a\n/b c"));
    CHECK(ui_clip_rep(p, UI_CLIP_PNG_MIME) == NULL);
    ui_clip_unref(p);

    static const uint8_t png[] = { 0x89u, 'P', 'N', 'G', 0u, 1u };
    p = ui_clip_new_png(png, sizeof(png));
    CHECK(p);
    const UiClipRep *r = ui_clip_rep(p, UI_CLIP_PNG_MIME);
    CHECK(r && r->len == sizeof(png) && r->data != png && memcmp(r->data, png, r->len) == 0);
    CHECK(ui_clip_rep(p, UI_CLIP_URI_MIME) == NULL);
    ui_clip_unref(p);

    static const char rel[] = "x\0/y";
    char cwd[4096], want[4200];
    CHECK(getcwd(cwd, sizeof(cwd)));
    size_t got = 0u;
    uint8_t *abs = ui_clip_absolute((const uint8_t *)rel, sizeof(rel) - 1u, &got);
    CHECK(abs);
    int head = snprintf(want, sizeof(want), "%s/x", cwd);
    CHECK(head > 0 && got == (size_t)head + 3u && memcmp(abs, want, (size_t)head + 1u) == 0);
    CHECK(memcmp(abs + head + 1, "/y", 2u) == 0);
    free(abs);
    return 0;
}

// Feeds `n` bytes through a pipe (small enough to fit its buffer) and reads them back.
static bool pipe_read(size_t n, size_t cap, bool close_writer, size_t *len) {
    int fd[2];
    if (pipe(fd) != 0) return false;
    uint8_t data[2048] = { 0 };
    bool wrote = n <= sizeof(data) && write(fd[1], data, n) == (ssize_t)n;
    (void)fcntl(fd[0], F_SETFL, O_NONBLOCK);
    if (close_writer) close(fd[1]);
    uint8_t *out = NULL;
    bool ok = wrote && ui_clip_read_all(fd[0], cap, &out, len);
    free(out);
    close(fd[0]);
    if (!close_writer) close(fd[1]);
    return ok;
}

static int check_caps(void) {
    CHECK(UI_CLIP_FILES_MAX == 16u * 1024u * 1024u && UI_CLIP_PNG_MAX == 64u * 1024u * 1024u);
    size_t len = 0u;
    CHECK(pipe_read(1024u, 1024u, true, &len) && len == 1024u);
    CHECK(!pipe_read(1025u, 1024u, true, &len) && len == 0u);
    CHECK(!pipe_read(8u, 1024u, false, &len)); // a source that stalls without closing

    // A decoded list just over the file cap fails instead of being cut short.
    static const char unit[] = "file:///aaaaaaaaaaaaaaa\n"; // decodes to 16 bytes and a NUL
    size_t count = UI_CLIP_FILES_MAX / 17u + 2u, step = sizeof(unit) - 1u;
    uint8_t *list = malloc(count * step);
    CHECK(list);
    for (size_t i = 0u; i < count; i++) memcpy(list + i * step, unit, step);
    uint8_t *paths = NULL;
    uint64_t got = 0u;
    CHECK(ui_clip_paths(list, count * step, &paths, &got) == UI_CLIP_FAILED && paths == NULL);
    free(list);

    // Arguments are checked before a window is looked for, so no window is needed here.
    uint8_t *big = calloc(1, (size_t)UI_CLIP_PNG_MAX + 1u);
    CHECK(big);
    memset(big, 'a', (size_t)UI_CLIP_FILES_MAX + 1u);
    big[0] = '/';
    CHECK(blood_linux_clip_set(big, (uint64_t)UI_CLIP_FILES_MAX + 1u, 0u) == UI_CLIP_INVALID);
    CHECK(blood_linux_clip_set(big, UI_CLIP_FILES_MAX, 0u) == UI_CLIP_UNSUPPORTED);
    CHECK(blood_linux_clip_set(big, (uint64_t)UI_CLIP_PNG_MAX + 1u, 1u) == UI_CLIP_INVALID);
    CHECK(blood_linux_clip_set(big, UI_CLIP_PNG_MAX, 1u) == UI_CLIP_UNSUPPORTED);
    CHECK(blood_linux_clip_set(big, 0u, 1u) == UI_CLIP_INVALID);
    CHECK(blood_linux_clip_set((const uint8_t *)"\0/a", 3u, 0u) == UI_CLIP_INVALID);
    CHECK(blood_linux_clip_set((const uint8_t *)"/a\0", 3u, 0u) == UI_CLIP_INVALID);
    free(big);
    return 0;
}

static int check_no_window(void) {
    for (uint32_t is_png = 0u; is_png < 2u; is_png++) {
        uint8_t *out = (uint8_t *)1;
        uint64_t len = 7u;
        CHECK(blood_linux_clip_get(is_png, &out, &len) == UI_CLIP_UNSUPPORTED && out == NULL && len == 0u);
    }
    uint64_t token = 7u, len = 7u;
    CHECK(blood_ui_desktop_clipboard_read_files(&token, &len) == BLOOD_DESKTOP_ERR_UNSUPPORTED);
    CHECK(token == 0u && len == 0u);
    CHECK(blood_ui_desktop_clipboard_read_png(&token, &len) == BLOOD_DESKTOP_ERR_UNSUPPORTED);
    CHECK(blood_ui_desktop_clipboard_write_files((const uint8_t *)"/a", 2u) == BLOOD_DESKTOP_ERR_UNSUPPORTED);
    CHECK(blood_ui_desktop_clipboard_write_png((const uint8_t *)"x", 1u) == BLOOD_DESKTOP_ERR_UNSUPPORTED);
    return 0;
}

int main(void) {
    if (check_encoding() || check_filtering() || check_formats() || check_caps() || check_no_window()) return 1;
    puts("clip ok");
    return 0;
}
