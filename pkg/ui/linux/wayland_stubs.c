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
// FORK PATCH: #10: screen reading is Linux-only for now; 3 is "unsupported".
uint64_t blood_ui_screen_read(void) { return 3; }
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
#endif
