// The optional WaylandHost extension remains callable on other desktop hosts
// and on Linux builds without the desktop development headers.
#include <stdint.h>
#ifdef __linux__
#include "ui_linux.h"
#endif

#if !defined(UI_LINUX_HAS_SHELL) || !UI_LINUX_HAS_SHELL
void blood_linux_stage_layer(const void *request, uint64_t count) {
    (void)request; (void)count;
}
uint64_t blood_linux_layer_active(uint64_t handle) {
    (void)handle;
    return 0;
}
// FORK PATCH: #16
uint64_t blood_linux_layer_keyboard(uint64_t handle, uint64_t keyboard) {
    (void)handle; (void)keyboard;
    return 0;
}
// FORK PATCH: #18
uint64_t blood_linux_panel_move(uint64_t handle) {
    (void)handle;
    return 0;
}
// FORK PATCH: #10, #23: screen reading is implemented on Linux (screen_linux.c) and Windows (screen_win.c); 3 is "unsupported".
#if !defined(_WIN32)
uint64_t blood_ui_screen_read(void) { return 3; }
// FORK PATCH: #25
uint64_t blood_ui_screen_read_pointer(void) { return 3; }
uint64_t blood_ui_screen_count(void) { return 0; }
uint64_t blood_ui_screen_info(uint64_t index, void *out, uint64_t out_cap) {
    (void)index; (void)out; (void)out_cap;
    return 0;
}
uint64_t blood_ui_screen_name(uint64_t index, uint8_t *out, uint64_t out_cap) {
    (void)index; (void)out; (void)out_cap;
    return 0;
}
uint64_t blood_ui_screen_reason(uint8_t *out, uint64_t out_cap) {
    (void)out; (void)out_cap;
    return 0;
}
uint64_t blood_ui_screen_pixels(uint64_t index, uint8_t *dst, uint64_t dst_cap) {
    (void)index; (void)dst; (void)dst_cap;
    return 0;
}
void blood_ui_screen_free(void) {}
// FORK PATCH: #17: one-display reading, also Linux/Windows only.
uint64_t blood_ui_screen_read_at(int64_t x, int64_t y) { (void)x; (void)y; return 3; }
uint64_t blood_ui_screen_read_at_pointer(int64_t x, int64_t y) { (void)x; (void)y; return 3; }
uint64_t blood_ui_screen_stay(int64_t x, int64_t y, uint64_t pointer) { (void)x; (void)y; (void)pointer; return 3; }
void blood_ui_screen_stay_ahead(int64_t x, int64_t y, uint64_t pointer) { (void)x; (void)y; (void)pointer; }
void blood_ui_screen_stay_end(void) {}
uint64_t blood_ui_screen_area(uint64_t index, uint64_t x, uint64_t y, uint64_t w, uint64_t h, uint8_t *dst, uint64_t dst_cap) {
    (void)index; (void)x; (void)y; (void)w; (void)h; (void)dst; (void)dst_cap;
    return 0;
}
// FORK PATCH: #24: Windows only.
uint64_t blood_ui_screen_front_window(double *out, uint64_t out_cap, uint8_t *title, uint64_t title_cap) {
    (void)out; (void)out_cap; (void)title; (void)title_cap;
    return 0;
}
#endif
// FORK PATCH: #34: input injection is implemented on Linux (input_linux.c) and Windows (input_win.c); 3 is "unsupported".
#if !defined(_WIN32)
uint64_t blood_ui_input_open(void) { return 3; }
void blood_ui_input_close(void) {}
uint64_t blood_ui_input_reason(uint8_t *out, uint64_t out_cap) { (void)out; (void)out_cap; return 0; }
uint64_t blood_ui_input_keys(void) { return 0; }
uint64_t blood_ui_input_move(double x, double y) { (void)x; (void)y; return 0; }
uint64_t blood_ui_input_wheel(int64_t notches) { (void)notches; return 0; }
uint64_t blood_ui_input_key(uint64_t key) { (void)key; return 0; }
uint64_t blood_ui_input_pointer(double *out, uint64_t out_cap) { (void)out; (void)out_cap; return 0; }
#endif
// FORK PATCH: #26: system tray is implemented on Linux (tray_linux.c) and Windows (tray_win.c).
#if !defined(_WIN32)
uint64_t blood_ui_tray_open(
    const uint8_t *id, uint64_t id_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *tooltip, uint64_t tooltip_len,
    const uint8_t *icon_rgba, uint64_t icon_rgba_len,
    uint32_t icon_w, uint32_t icon_h
) {
    (void)id; (void)id_len; (void)title; (void)title_len; (void)tooltip; (void)tooltip_len;
    (void)icon_rgba; (void)icon_rgba_len; (void)icon_w; (void)icon_h;
    return 0;
}
uint64_t blood_ui_tray_set_tooltip(uint64_t handle, const uint8_t *tooltip, uint64_t tooltip_len) {
    (void)handle; (void)tooltip; (void)tooltip_len; return 0;
}
uint64_t blood_ui_tray_set_menu(uint64_t handle, const uint8_t *items_encoded, uint64_t items_len) {
    (void)handle; (void)items_encoded; (void)items_len; return 0;
}
uint64_t blood_ui_tray_poll(uint64_t handle, uint32_t *out, uint64_t out_cap) {
    (void)handle; (void)out; (void)out_cap; return 0;
}
void blood_ui_tray_close(uint64_t handle) { (void)handle; }
// FORK PATCH: #27, #28, #29: stubs for platforms without Linux shell or Windows.
#if !defined(__linux__)
uint64_t blood_ui_raise(uint64_t host) { (void)host; return 0; }
uint64_t blood_ui_is_x11_window(uint64_t host) { (void)host; return 0; }
#endif
uint64_t blood_ui_notify(
    const uint8_t *app, uint64_t app_len,
    const uint8_t *title, uint64_t title_len,
    const uint8_t *body, uint64_t body_len
) {
    (void)app; (void)app_len; (void)title; (void)title_len; (void)body; (void)body_len;
    return 0;
}
uint64_t blood_ui_portal_shortcuts_open(void) { return 0; }
uint64_t blood_ui_portal_shortcuts_bind(uint64_t handle, const uint8_t *encoded, uint64_t encoded_len) {
    (void)handle; (void)encoded; (void)encoded_len; return 0;
}
uint64_t blood_ui_portal_shortcuts_poll(uint64_t handle, uint8_t *out_id, uint64_t out_cap) {
    (void)handle; (void)out_id; (void)out_cap; return 0;
}
void blood_ui_portal_shortcuts_close(uint64_t handle) { (void)handle; }
#endif
#endif
