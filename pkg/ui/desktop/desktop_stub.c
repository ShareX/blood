/* Cross-platform stub for `pkg/ui_desktop` on Linux and Windows. */
#define _GNU_SOURCE /* FORK PATCH: #11 */
#include "desktop_abi.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* FORK PATCH: #5: on Linux the clipboard belongs to the window host in `ui`. The references are
 * weak, so a program without `ui` still links and gets BLOOD_DESKTOP_ERR_UNSUPPORTED. */
#if defined(__linux__) && !defined(__ANDROID__)
extern int32_t blood_linux_clip_set(const uint8_t *data, uint64_t len, uint32_t is_png) __attribute__((weak));
extern int32_t blood_linux_clip_get(uint32_t is_png, uint8_t **out, uint64_t *out_len) __attribute__((weak));
#define CLIP_HOST 1
/* FORK PATCH: #20: file dialogs, also from the window host. Flags: 1 save, 2 folders, 4 several. */
extern int32_t blood_linux_file_dialog(
    const char *title, const char *accept, const char *dir, const char *name, const char *exts_nl,
    uint32_t flags, uint8_t **out, uint64_t *out_len
) __attribute__((weak));
#include "linux/clip_formats_linux.h" /* FORK PATCH: #11 */
#endif

/* One result at a time per thread: system.blood copies it and frees it before the next call. */
static _Thread_local uint8_t *clip_result;
static _Thread_local uint64_t clip_result_len;
static _Thread_local uint64_t clip_result_token;

static void clip_result_drop(void) {
    free(clip_result);
    clip_result = NULL;
    clip_result_len = 0;
}

static int32_t clip_read(uint32_t is_png, uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    *out_token = 0;
    *out_len = 0;
#ifdef CLIP_HOST
    if (blood_linux_clip_get != NULL) {
        uint8_t *data = NULL;
        uint64_t len = 0;
        int32_t status = blood_linux_clip_get(is_png, &data, &len);
        if (status != BLOOD_DESKTOP_OK || data == NULL) return status;
        clip_result_drop();
        clip_result = data;
        clip_result_len = len;
        *out_token = ++clip_result_token;
        *out_len = len;
        return BLOOD_DESKTOP_OK;
    }
#endif
    (void)is_png;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

static int32_t clip_write(const uint8_t *data, uint64_t len, uint32_t is_png) {
#ifdef CLIP_HOST
    if (blood_linux_clip_set != NULL) return blood_linux_clip_set(data, len, is_png);
#endif
    (void)data;
    (void)len;
    (void)is_png;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

static void stub_clear_out(uint64_t *out_token, uint64_t *out_len) {
    if (out_token != NULL) *out_token = 0;
    if (out_len != NULL) *out_len = 0;
}

/* FORK PATCH: #20 */
typedef struct DialogText {
    const uint8_t *ptr;
    uint64_t len;
    char *text;
} DialogText;

static bool dialog_exts_ok(const char *exts) {
    size_t run = 0;
    for (const char *p = exts; *p; p++) {
        if (*p == '\n') {
            if (run == 0) return false;
            run = 0;
            continue;
        }
        if ((unsigned char)*p <= 0x20 || strchr("\x7f./\\;*?[]", *p) != NULL) return false;
        run++;
    }
    return run > 0;
}

/* `in` holds title, prompt, folder, file name and extensions, each optional. */
static int32_t dialog_run(DialogText in[5], uint32_t flags, uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    stub_clear_out(out_token, out_len);
    int32_t status = BLOOD_DESKTOP_OK;
    for (int i = 0; i < 5 && status == BLOOD_DESKTOP_OK; i++) {
        if (in[i].len == 0) continue;
        if (in[i].ptr == NULL || in[i].len > BLOOD_DESKTOP_MAX_INPUT_BYTES || memchr(in[i].ptr, 0, (size_t)in[i].len) != NULL) {
            status = BLOOD_DESKTOP_ERR_INVALID_ARG;
            break;
        }
        in[i].text = malloc((size_t)in[i].len + 1u);
        if (in[i].text == NULL) {
            status = BLOOD_DESKTOP_ERR_FAILED;
            break;
        }
        memcpy(in[i].text, in[i].ptr, (size_t)in[i].len);
        in[i].text[in[i].len] = 0;
    }
    if (status == BLOOD_DESKTOP_OK && in[4].text != NULL && !dialog_exts_ok(in[4].text)) status = BLOOD_DESKTOP_ERR_INVALID_ARG;
    if (status == BLOOD_DESKTOP_OK) {
        status = BLOOD_DESKTOP_ERR_UNSUPPORTED;
#ifdef CLIP_HOST
        if (blood_linux_file_dialog != NULL) {
            uint8_t *data = NULL;
            uint64_t len = 0;
            status = blood_linux_file_dialog(in[0].text, in[1].text, in[2].text, in[3].text, in[4].text, flags, &data, &len);
            if (status == BLOOD_DESKTOP_OK && data != NULL && len > 0 && len <= BLOOD_DESKTOP_MAX_RESULT_BYTES) {
                clip_result_drop();
                clip_result = data;
                clip_result_len = len;
                *out_token = ++clip_result_token;
                *out_len = len;
            } else {
                free(data);
                if (status == BLOOD_DESKTOP_OK) status = BLOOD_DESKTOP_ERR_FAILED;
            }
        }
#else
        (void)flags;
#endif
    }
    for (int i = 0; i < 5; i++) free(in[i].text);
    return status;
}

int32_t blood_ui_desktop_open_files(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *prompt, uint64_t prompt_len,
    const uint8_t *dir, uint64_t dir_len,
    const uint8_t *exts_nl, uint64_t exts_nl_len,
    uint32_t flags,
    uint64_t *out_token,
    uint64_t *out_len
) {
    const uint32_t both = BLOOD_DESKTOP_OPEN_FILES | BLOOD_DESKTOP_OPEN_DIRS;
    if ((flags & ~(both | BLOOD_DESKTOP_OPEN_MULTI)) != 0 || (flags & both) == 0) {
        stub_clear_out(out_token, out_len);
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    }
    /* Like Windows, one dialog cannot pick both files and folders. */
    if ((flags & both) == both) {
        stub_clear_out(out_token, out_len);
        return BLOOD_DESKTOP_ERR_UNSUPPORTED;
    }
    DialogText in[5] = { { title, title_len, NULL }, { prompt, prompt_len, NULL }, { dir, dir_len, NULL },
                         { NULL, 0, NULL }, { exts_nl, exts_nl_len, NULL } };
    return dialog_run(in, ((flags & BLOOD_DESKTOP_OPEN_DIRS) != 0 ? 2u : 0u) | ((flags & BLOOD_DESKTOP_OPEN_MULTI) != 0 ? 4u : 0u),
                      out_token, out_len);
}

int32_t blood_ui_desktop_save_file(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *prompt, uint64_t prompt_len,
    const uint8_t *dir, uint64_t dir_len,
    const uint8_t *default_name, uint64_t default_name_len,
    const uint8_t *exts_nl, uint64_t exts_nl_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    DialogText in[5] = { { title, title_len, NULL }, { prompt, prompt_len, NULL }, { dir, dir_len, NULL },
                         { default_name, default_name_len, NULL }, { exts_nl, exts_nl_len, NULL } };
    return dialog_run(in, 1u, out_token, out_len);
}

uint64_t blood_ui_desktop_result_copy(uint64_t token, uint8_t *out, uint64_t out_cap) {
    if (token == 0 || token != clip_result_token || clip_result == NULL || out == NULL || out_cap < clip_result_len)
        return 0;
    memcpy(out, clip_result, (size_t)clip_result_len);
    return clip_result_len;
}

void blood_ui_desktop_result_free(uint64_t token) {
    if (token != 0 && token == clip_result_token) clip_result_drop();
}

int32_t blood_ui_desktop_set_dock_badge(uint32_t has_label, const uint8_t *label, uint64_t label_len) {
    (void)has_label;
    (void)label;
    (void)label_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_open_url(const uint8_t *url, uint64_t url_len) {
    (void)url;
    (void)url_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_reveal_file(const uint8_t *path, uint64_t path_len) {
    (void)path;
    (void)path_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_notify(
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len,
    uint32_t has_subtitle, const uint8_t *subtitle, uint64_t subtitle_len,
    uint32_t has_identifier, const uint8_t *identifier, uint64_t identifier_len
) {
    (void)title; (void)title_len;
    (void)body; (void)body_len;
    (void)has_subtitle; (void)subtitle; (void)subtitle_len;
    (void)has_identifier; (void)identifier; (void)identifier_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_dismiss_notification(const uint8_t *identifier, uint64_t identifier_len) {
    (void)identifier;
    (void)identifier_len;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_poll_notification_click(uint64_t *out_token, uint64_t *out_len) {
    stub_clear_out(out_token, out_len);
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
}

int32_t blood_ui_desktop_clipboard_read_files(uint64_t *out_token, uint64_t *out_len) {
    return clip_read(0, out_token, out_len);
}

int32_t blood_ui_desktop_clipboard_write_files(const uint8_t *paths_nul, uint64_t paths_nul_len) {
    return clip_write(paths_nul, paths_nul_len, 0);
}

int32_t blood_ui_desktop_clipboard_read_png(uint64_t *out_token, uint64_t *out_len) {
    return clip_read(1, out_token, out_len);
}

int32_t blood_ui_desktop_clipboard_write_png(const uint8_t *png, uint64_t png_len) {
    return clip_write(png, png_len, 1);
}

/* FORK PATCH: #11: every clipboard format, clear and change number. */
static void clip_result_keep(uint8_t *data, uint64_t len, uint64_t *out_token, uint64_t *out_len) {
    clip_result_drop();
    clip_result = data;
    clip_result_len = len;
    *out_token = ++clip_result_token;
    *out_len = len;
}

int32_t blood_ui_desktop_clipboard_formats(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    stub_clear_out(out_token, out_len);
#ifdef CLIP_HOST
    uint8_t *data = NULL;
    uint64_t len = 0;
    int32_t status = cf_formats(&data, &len);
    if (status == BLOOD_DESKTOP_OK && data != NULL) clip_result_keep(data, len, out_token, out_len);
    return status;
#else
    (void)clip_result_keep;
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
#endif
}

int32_t blood_ui_desktop_clipboard_read_format(
    const uint8_t *name, uint64_t name_len, uint64_t max_bytes,
    uint64_t *out_token, uint64_t *out_len, uint32_t *out_flags
) {
    if (name == NULL || name_len == 0 || name_len >= BLOOD_DESKTOP_MAX_FORMAT_NAME_BYTES || out_token == NULL
        || out_len == NULL || out_flags == NULL || out_token == out_len
        || max_bytes > BLOOD_DESKTOP_MAX_CLIPBOARD_FORMAT_BYTES || memchr(name, 0, (size_t)name_len) != NULL)
        return BLOOD_DESKTOP_ERR_INVALID_ARG;
    stub_clear_out(out_token, out_len);
    *out_flags = 0;
#ifdef CLIP_HOST
    char mime[BLOOD_DESKTOP_MAX_FORMAT_NAME_BYTES];
    memcpy(mime, name, (size_t)name_len);
    mime[name_len] = '\0';
    uint8_t *data = NULL;
    uint64_t len = 0;
    bool present = false, cut = false;
    int32_t status = cf_read(mime, (size_t)max_bytes, &data, &len, &present, &cut);
    if (status != BLOOD_DESKTOP_OK) return status;
    *out_flags = (present ? BLOOD_DESKTOP_CLIPBOARD_PRESENT : 0u) | (cut ? BLOOD_DESKTOP_CLIPBOARD_TRUNCATED : 0u);
    if (data != NULL) clip_result_keep(data, len, out_token, out_len);
    return status;
#else
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
#endif
}

int32_t blood_ui_desktop_clipboard_clear(void) {
#ifdef CLIP_HOST
    return cf_clear();
#else
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
#endif
}

int32_t blood_ui_desktop_clipboard_sequence(uint64_t *out_seq) {
    if (out_seq == NULL) return BLOOD_DESKTOP_ERR_INVALID_ARG;
    *out_seq = 0;
#ifdef CLIP_HOST
    return cf_sequence(out_seq);
#else
    return BLOOD_DESKTOP_ERR_UNSUPPORTED;
#endif
}
