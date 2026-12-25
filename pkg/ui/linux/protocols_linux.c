// Conditional wrapper around the generated wayland-scanner protocol sources so third_party/*.c
// stays verbatim and headless Linux hosts without libwayland-dev still compile cleanly.
#include "ui_linux.h"

#if UI_LINUX_HAS_WAYLAND_PROTO && UI_LINUX_HAS_SHELL
UI_LINUX_DEP_LIB("wayland-client");
#include "third_party/xdg-shell-protocol.c"
#undef WL_PRIVATE
#include "third_party/xdg-decoration-unstable-v1-protocol.c"
#undef WL_PRIVATE
// FORK PATCH: #4: xdg-output logical size and name for fractional Wayland scales.
#include "third_party/xdg-output-unstable-v1-protocol.c"
#undef WL_PRIVATE
// FORK PATCH: #10: screen reading (screen_linux.c).
#include "third_party/wlr-screencopy-unstable-v1-protocol.c"
#undef WL_PRIVATE
// FORK PATCH: #17: fake pointer and keys (input_linux.c).
#include "third_party/wlr-virtual-pointer-unstable-v1-protocol.c"
#undef WL_PRIVATE
#include "third_party/virtual-keyboard-unstable-v1-protocol.c"
#undef WL_PRIVATE
// FORK PATCH: #18: how far the mouse went, wherever the window is.
#include "third_party/relative-pointer-unstable-v1-protocol.c"
#undef WL_PRIVATE
// FORK PATCH: #20: names a window for the file dialog that belongs to it.
#include "third_party/xdg-foreign-unstable-v2-protocol.c"
#undef WL_PRIVATE
// FORK PATCH: #27: activate/raise a mapped Wayland surface.
#include "third_party/xdg-activation-v1-protocol.c"
#undef WL_PRIVATE
#include "third_party/cursor-shape-v1-protocol.c"
// Only get_pointer is used. Let real tablet-v2 bindings override this unused request type.
WL_PRIVATE __attribute__((weak)) const struct wl_interface zwp_tablet_tool_v2_interface = {
    .name = "zwp_tablet_tool_v2", .version = 1,
};
#if UI_LINUX_HAS_TEXT_INPUT && __has_include("third_party/text-input-unstable-v3-protocol.c")
#undef WL_PRIVATE
#include "third_party/text-input-unstable-v3-protocol.c"
#endif
#else
typedef int ui_linux_protocols_stub_t;
#endif
