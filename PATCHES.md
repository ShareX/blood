# Our patches on Blood

Base: upstream release `v0.0.22` (`0d07ddcf89721ce27cff19f8a346029fc0f28937`). ShareX Blood pins an exact commit of branch `sharex`, versioned `0.0.22+sharex.<N>` until the next upstream release.
Check this list against the branch: `git log --first-parent --no-merges 0d07ddcf89721ce27cff19f8a346029fc0f28937..sharex`.
Each replay starts from the release tag. A merge that takes nothing (`-s ours`) then joins the old branch, so commits pinned earlier stay reachable and `sharex` is never force-pushed.

This fork follows the grow-together skill in
[skills/grow-together/SKILL.md](skills/grow-together/SKILL.md): smallest patched
fork, one commit per fix, exact pin in the product, replay on each upstream
release, offer every fix back. Upstream anomalyco/blood takes no outside pull
requests, so offering back means an upstream issue with the patch commit linked.
Drop a patch when an upstream release has it. Drop the fork when none is left.

| # | Where | What was wrong | Our issue | Commits | Upstream |
|---|---|---|---|---|---|
| 1 | `pkg/ui/linux/ui_linux.h` | No project outside the Blood repository could build a Linux window: fetched packages compile with `-fno-gnu-inline-asm`, which refused `UI_LINUX_DEP_LIB`. | ShareX Blood Indexer | `93c5139a` | Open: [anomalyco/blood#229](https://github.com/anomalyco/blood/issues/229). The patch is binoverfl0w's, posted there. |
| 2 | `pkg/ui` (Linux shell, event routing) | Files dragged onto a window were never delivered: Wayland refused the offer and X11 had no XDND. | ShareX Blood hash-checker | `b57524da` | Commented: [anomalyco/blood#166](https://github.com/anomalyco/blood/issues/166#issuecomment-8013238952) |
| 3 | `pkg/ui` (`Style`, surface encoder) | The keyboard focus ring was always the theme text colour at 80%, so an app could not use its accent. | ShareX Blood shared theme | `673593c8` | Open: [anomalyco/blood#3155](https://github.com/anomalyco/blood/issues/3155) |
| 4 | `pkg/ui` (display ABI, Linux Wayland/X11, stubs) | Windows could only inspect one display, lost fractional Wayland scale and connector names, and could not fullscreen onto a chosen display. | ShareX Blood monitor-test | `bf4269f7` | Commented: [anomalyco/blood#164](https://github.com/anomalyco/blood/issues/164#issuecomment-8013246025) |
| 5 | `pkg/ui/desktop`, `pkg/ui/linux` | `ui.desktop` refused files and PNG images on the Linux clipboard. | ShareX Blood history | `2068fc65` | Not reported |
| 6 | `pkg/ui/win/shell_win.c` | The display calls of patch 4 returned nothing on Windows. | ShareX Blood monitor-test | `0ed4be65`, `bb857ac1` | Not reported |
| 7 | `pkg/ui/win/shell_win.c` | A window and its taskbar button never showed the program's own icon. | ShareX Blood, all tools | `613a6090`, `bb857ac1` | Not reported |
| 8 | `pkg/ui/win/shell_win.c` | A window program started from Explorer kept an empty console open. | ShareX Blood, all tools | `6e1043cd`, `bb857ac1` | Open: [anomalyco/blood#4796](https://github.com/anomalyco/blood/issues/4796) |
| 9 | `pkg/ui/step.blood` | A wheel event that an `on_input` handler passed skipped the handlers around it and went straight to the scroll view. | ShareX Blood history | `04714ca5` | Open: [anomalyco/blood#4799](https://github.com/anomalyco/blood/issues/4799) |
| 10 | `pkg/ui` (screen reading, picking surface; Linux, stubs) | A program could not read the pixels on screen or cover the displays to pick one. | ShareX Blood color picker | `4954276d`, `16c72361`, `368a6e33` | Not reported |
| 11 | `pkg/ui/desktop`, `pkg/ui/linux/clip_host_linux.h` | A program could read only text, files and PNG from the clipboard, not see or read its other formats. | ShareX Blood clipboard-viewer | `7ee678db` | Open: [anomalyco/blood#4802](https://github.com/anomalyco/blood/issues/4802) |
| 12 | `pkg/ui/linux` (`text_fallback_linux.h`, drawing and measuring) | A character in neither the text's face nor DejaVu Sans or Noto Sans, such as Japanese, Korean or Chinese, was drawn as a box. | ShareX Blood qr-code | `d14af8d4` | Not reported |
| 13 | `pkg/ui/linux` (panel origin and size) | A layer-shell panel on Wayland could not say where it was, be moved or be resized while open. | ShareX Blood pin-to-screen | `8fc4a12b` | Open: [anomalyco/blood#4803](https://github.com/anomalyco/blood/issues/4803) |
| 14 | `pkg/ui/linux/wayland_linux.c` | On Wayland every mouse button arrived as the left one. | ShareX Blood pin-to-screen | `8fc4a12b` | Not reported |
| 15 | `pkg/ui/linux/wayland_linux.c` | `set_overlay_hits` did nothing for Wayland panels, so their see-through margins caught clicks. | ShareX Blood pin-to-screen | `8fc4a12b` | Not reported |
| 16 | `pkg/ui/window/wayland.blood`, `pkg/ui/linux` | A live layer panel could not start or stop taking the keyboard. | ShareX Blood pin-to-screen | `8fc4a12b` | Open: [anomalyco/blood#4804](https://github.com/anomalyco/blood/issues/4804) |
| 17 | `pkg/ui/window/{input,screen}.blood`, `pkg/ui/linux` | A program could not turn the wheel of another window, nor read one part of the screen again and again. | ShareX Blood scrolling-capture | `174592e0` | Not reported |
| 18 | `pkg/ui/window/wayland.blood`, `pkg/ui/linux` | A panel dragged from its own pointer positions lagged and jumped. | ShareX Blood pin-to-screen | `8fc4a12b` | Open: [anomalyco/blood#4805](https://github.com/anomalyco/blood/issues/4805) |
| 19 | `pkg/ui/linux/wgpu_linux.c` | Half see-through colours in a see-through window came out too bright. | ShareX Blood pin-to-screen | `7a528d3c` | Open: [anomalyco/blood#4800](https://github.com/anomalyco/blood/issues/4800) |
| 20 | `pkg/ui/desktop`, `pkg/ui/linux`, `pkg/ui/package.blood` | A Linux program had no open or save dialog, and D-Bus support was never compiled in. | ShareX Blood tools | `c9a9cc77` | Not reported |
| 21 | `pkg/ui/linux/screen_linux.c`, `pkg/ui/window/screen.blood` | A screen picture could not include the mouse pointer. | ShareX Blood screen-recorder | `174592e0` | Not reported |
| 22 | `pkg/ui/step.blood` | Typing in a text field set off the window's shortcuts: Space, letters, Backspace and arrows never reached the field when a `View.key` used them. | ShareX Blood video-editor | `a2ffb0c5` | Open: [anomalyco/blood#4801](https://github.com/anomalyco/blood/issues/4801) |
| 23 | `pkg/ui/win/{screen_win.c,shell_win.c}`, `pkg/ui/window/shell.blood`, `pkg/ui/linux/wayland_stubs.c`, `pkg/ui/package.blood` | Windows had no screen reading (`blood_ui_screen_*`), no picking cover (`Window.open_cover`), and dropped right/middle mouse buttons. | ShareX Blood capture (SHAREX-NB1) | `cd9c6ae4` | Not reported |
| 24 | `pkg/ui/win/{screen_win.c,shell_win.c}`, `pkg/ui/window/screen.blood`, `pkg/ui/linux/{screen_linux.c,wayland_stubs.c}` | A Windows program could not ask which window is in front, held only 16 global hotkeys, and a cover opened by a hotkey did not get the keyboard, so Esc did not close it. | ShareX Blood capture (SHAREX-NB1) | `cd9c6ae4` | Not reported |
| 25 | `pkg/ui/window/screen.blood`, `pkg/ui/linux/{screen_linux.c,wayland_stubs.c}`, `pkg/ui/win/screen_win.c`, `pkg/ui/package.blood` | `ui.read_screen()` had no option to include the mouse pointer, and X11 screen reads never painted the cursor. | ShareX Blood capture | `89d0c066` | Not reported |
| 26 | `pkg/ui/window/tray.blood`, `pkg/ui/linux/{tray_linux.c,wayland_stubs.c}`, `pkg/ui/win/tray_win.c`, `pkg/ui/package.blood` | Blood had no system tray icon or tray popup menu on Linux or Windows. | ShareX Blood sharex | `a9848e9c` | Not reported |
| 27 | `pkg/ui/window/raise.blood`, `pkg/ui/linux/{shell_linux.h,shell_linux.c,wayland_linux.c,x11_linux.c,protocols_linux.c,wayland_stubs.c}`, `pkg/ui/win/shell_win.c` | Showing a window that was already visible (or minimized) was a no-op and could not raise it to the front. | ShareX Blood sharex | `5e62df49` | Not reported |
| 28 | `pkg/ui/window/notify.blood`, `pkg/ui/linux/{tray_linux.c,wayland_stubs.c}`, `pkg/ui/win/tray_win.c`, `pkg/ui/desktop/win/desktop_win.c` | Windows had no desktop notifications (`blood_ui_desktop_notify` returned Unsupported) and Linux notifications needed a subprocess. | ShareX Blood sharex | `a9848e9c` | Not reported |
| 29 | `pkg/ui/window/{hotkeys.blood,shell.blood}`, `pkg/ui/linux/{global_shortcuts_linux.c,x11_linux.c,shell_linux.h,shell_linux.c,wayland_stubs.c}`, `pkg/ui/win/shell_win.c`, `pkg/ui/package.blood` | Linux had no global hotkeys outside Hyprland: no X11 root key grabs and no `org.freedesktop.portal.GlobalShortcuts` client. | ShareX Blood sharex | `5e62df49` | Not reported |
| 30 | `compiler/llvm/{llvm_rt_prelude.blood,llvm_unit_rt.blood,llvm_unit_rt_tests.blood}`, `compiler/llvm/runtime/trap_sites.blood` | `x86_64-apple-darwin` (Intel macOS) LLVM codegen failed in Apple clang with `unsupported relocation with subtraction expression` on cross-shard trap-site records (`{ i32, i32 }` PC-relative subtraction to an `external hidden` function-name global). | ShareX Blood macos-x64 | `470283ef` | Not reported |
| 31 | `pkg/ui/desktop/win/desktop_win.c` | External `ui.desktop` Windows x86_64 builds failed because `<wchar.h>` pulls in Clang `intrin.h` `__asm__`, rejected under `-fno-gnu-inline-asm`. | ShareX Blood windows-x64 CI | `37c5a3e9` | Open: [anomalyco/blood#214](https://github.com/anomalyco/blood/issues/214) |
| 32 | `compiler/llvm/runtime/libc.blood`, `std/rt/term_exit/{abi,state}.blood` | On `x86_64-apple-darwin` (Intel macOS) every file check answered wrongly: `stat`, `lstat`, `fstat` and `fstatat` filled the old 120-byte record while `std` read the 144-byte one, so existing files looked missing. | ShareX Blood macos-x64 CI | `ee272370` | Backport of `d4c1d378` ([anomalyco/blood#4582](https://github.com/anomalyco/blood/pull/4582)); drop it at the next upstream release |
| 33 | `pkg/ui/desktop/win/desktop_win.c` | `clipboard_write_png` on Windows wrote only the registered `"PNG"` format without `CF_DIBV5` or `CF_DIB`, so Paint, Win+V Clipboard History, browsers, and most Windows apps saw no image on the clipboard. | ShareX Blood toast / history (SHAREX-NB1) | `23653446` | Not reported |
| 34 | `pkg/ui/win/input_win.c`, `pkg/ui/linux/wayland_stubs.c`, `pkg/ui/package.blood`, `pkg/ui/window/input.blood`, `pkg/ui/win_shell_tests.blood` | `ui.input_open` and the `blood_ui_input_*` calls linked the Linux stub on Windows and always returned `Unsupported`, preventing scrolling capture from scrolling other windows on Windows. | ShareX Blood scrolling-capture (SHAREX-NB1) | `8591d873` | Not reported |
| 35 | `pkg/ui/win/shell_win.c`, `pkg/ui/win_shell_tests.blood` | `WM_MOUSELEAVE` cleared `mouse_tracked` without pushing an off-window `EV_MOVE`, leaving hover stuck on Windows controls and non-activating panels such as Toast. | ShareX Blood toast | `e92fecde` | Backport of `8e9c2d531` ([anomalyco/blood#4686](https://github.com/anomalyco/blood/pull/4686)); drop it at `v0.0.23` |

## Details

1. Test: `the Linux host compiles without inline assembly, as a fetched ui dependency does` in
   `pkg/ui/linux_shell_tests.blood`. Windows has a separate report, anomalyco/blood#214, not patched here.
2. Wayland data device and XDND 5 targets for `text/uri-list`. New host events 20 to 22 (hover, leave,
   drop), `WindowHost.file_drop`, `on_input` kinds `FileHover`, `FileLeave`, `FileDrop`, and
   `ui.dropped_paths`. Local file URIs only; at most 65536 bytes; the Wayland read is non-blocking with a
   500 ms total limit and, after the first byte, a 100 ms idle limit; X11 refuses oversized and incremental (INCR) transfers. No capability
   bit: `CAP_FILE_DROP` stays reserved because active bits must be contiguous. macOS and Windows report no
   drops. Tests: `pkg/ui/file_drop_tests.blood` and `file drop helpers bound the read ...` in
   `pkg/ui/linux_shell_tests.blood`. Real drags from a GTK 3 source, on X11 (Xvfb) and
   Wayland (Sway), were checked by hand on 2026-12-24; no automatic test covers a real drag source.

3. New field `Style.focus_ink: Option<ui.Color>`, default `.None`, which keeps the old ring. `Style` grows from
   424 to 440 bytes. Test: the focus ring checks in `pkg/ui/quick_wins_tests.blood`.

4. Three additive `WindowHost` functions (keeping the 64-byte `DisplayMetrics` layout and `toggle_fullscreen`
   unchanged): `blood_ui_displays(host, out, cap)`, `blood_ui_display_name(host, index, out, cap)`, and
   `blood_ui_set_fullscreen_on(host, enable, index)`. Two `DisplayMetrics.flags` bits (`DISPLAY_HAS_PRIMARY = 8`,
   `DISPLAY_HAS_WORK_AREA = 16`) distinguish unknown values from false/full-screen guesses. Wayland binds
   `wl_output` up to version 4 for connector names and `zxdg_output_manager_v1` (generated into
   `pkg/ui/linux/third_party/xdg-output-unstable-v1-{client-protocol.h,protocol.c}`) for logical bounds and
   fractional scales (handling 90/270-degree transforms); it leaves `HAS_PRIMARY` and `HAS_WORK_AREA` unset.
   X11 enumerates RandR CRTCs and output names, sets `HAS_PRIMARY` only when `get_output_primary` returns an
   output, and sets `HAS_WORK_AREA` only when `_NET_WORKAREA` is present. Active display indexing compacts out
   unplugged Wayland slots so removed indices return `0` cleanly instead of crashing. macOS, Android,
   iOS, and headless Linux return `0`, with `ENOSYS` on headless Linux (Windows: patch 6). Tests: `multi-display Wayland helpers
   ...` in `pkg/ui/linux_shell_tests.blood` and the ABI/stub checks in `pkg/ui/window_host_tests.blood`.
   Checked by hand on Wayland (Sway, two outputs, one at 150%). X11 with two monitors is not tested.

5. The four clipboard calls of `ui.desktop` go through the open `ui` window, by weak references, so a program
   without `ui` still links and gets `Unsupported`. Wayland data source and X11 selections with INCR in both
   directions. File lists are offered as `text/uri-list`, `x-special/gnome-copied-files` and plain text; reads
   keep local `file:` entries only. Limits: 16 MiB of paths, 64 MiB of PNG; a read gives up after 500 ms of
   silence or 3 s in all. The calls work only on the thread that opened the window. Test: `the Linux file and
   PNG clipboard encodes URI lists ...` in `pkg/ui/linux_shell_tests.blood`. Copy and paste with other programs
   was checked by hand on nested Wayland and on X11 (Xvfb); a real desktop session is not tested.

6. `EnumDisplayMonitors` for the list, `DISPLAY1` style names, and a second `SetWindowPos` because moving to a
   display with another scale resizes the window once. `HAS_PRIMARY` and `HAS_WORK_AREA` are always set.

7. Icon resource 1 of the program, large and small. A program without one keeps the Windows default.

8. The console is released only when no other process shares it, so output in a terminal still works. Windows 11
   24H2 opens none when the manifest says `consoleAllocationPolicy` is `detached`.

   Test for 6 to 8: `Windows shell lists displays, targets fullscreen, ...` in `pkg/ui/win_shell_tests.blood`,
   which reads the source. They were run by hand on one Windows machine on 2026-12-24, on the v0.0.19 base.

9. Wheel and pan ask the handlers under the pointer from the inside out; the view scrolls only when all pass. A
   blocking layer still stops the search. Test: `Wheel Pass on a row reaches the enclosing on_input before the
   scroll view` in `pkg/ui/input_handler_tests.blood`.

10. `ui.read_screen()` (`pkg/ui/window/screen.blood`, `pkg/ui/linux/screen_linux.c`) returns one RGBA picture per
    display with its position, scale, pixel size and connector name, or `Cancelled`, `Denied`, `Unsupported` or
    `Unavailable`. Wayland uses `wlr-screencopy` (generated into
    `pkg/ui/linux/third_party/wlr-screencopy-unstable-v1-{client-protocol.h,protocol.c}`) where the compositor
    offers it, and otherwise the desktop portal's `Screenshot` (needs libdbus and libpng headers at build time;
    without them it is `Unsupported`). The portal gives one picture of the whole desktop, so displays with a
    lower scale than the highest one are resampled and not exact. The portal's file is deleted only when it is a
    new, ordinary file of this user made for this request. X11 reads the root window per RandR CRTC. Pictures
    are kept in memory only; the host copy is zeroed and freed before `read_screen` returns.
    `WindowSpec.cover` and `Window.open_cover` open a picking surface on one display (layer-shell overlay, or a
    fullscreen window without it; X11 override-redirect with a keyboard grab). Escape on it arrives as the
    window's close. Windows and macOS return `Unsupported`. Demo: `pkg/ui/examples/screen_pick.blood`. Tests:
    `DisplayShot maps ...` and the opt-in `read_screen returns ...` in `pkg/ui/window/wayland_tests.blood`.
    Run on nested Sway (scales 1 and 1.5, a negative position, rotations), Xvfb (one monitor) and a real
    Hyprland session (one 4K monitor at scale 1.25). GNOME and KDE are not tested.

11. Four `ui.desktop` calls: `clipboard_formats`, `clipboard_read_format` (at most 64 MiB), `clipboard_clear` and
    `clipboard_sequence`, with the platform's own format names. On Linux they need no window
    (`pkg/ui/desktop/linux/clip_formats_linux.h`): Wayland data-control (ext, else wlr) over its own socket; X11
    through libxcb loaded at run time, used in a Wayland session only when the server is XWayland; otherwise
    `wl-paste` and `wl-copy` from wl-clipboard, where there is no change number (`Unsupported`) and each call takes
    the keyboard focus for a moment. A clipboard that cannot be read is an error, never an empty list. An INCR
    transfer past the limit is drained to its end, and each transfer uses another property. Tests:
    `pkg/ui/desktop/desktop_tests.blood`; the X11 one builds `linux/clip_formats_test_linux.c` against a private
    Xvfb, must be run from the repository root, and passes without checking when `xvfb-run` or the xcb headers are
    missing. Run by hand on Hyprland. The Windows and macOS code is not compiled or run yet.

12. On Linux, a character that neither the run's face nor the fixed fallback has now takes a face from
    Fontconfig: the first face of its sorted `sans-serif` list whose `FC_CHARSET` has the character. Bitmap
    and colour faces are left out, so colour emoji still need another face that has them. Drawing
    (`text_linux.c`) and measuring (`wgpu_linux.c`) share the choice (`text_fallback_linux.h`), so carets and
    selections stay on the glyphs. The list is made at the first such character; 256 recent answers are
    kept, "no face has it" included, and drawing keeps 16 sized faces of its own. Text the run's face
    covers does no more work than before. Shaping is still done in the run's face, so a script that needs
    its own shaping rules (Arabic joining, Indic reordering) is not shaped. Test:
    `pkg/ui/linux_shell_tests.blood`, "a character the main and fallback faces lack".

13. On Wayland, `Window.panel_origin` and `set_panel_origin` work on a layer-shell panel through its margins,
    and a size change is committed with them. A panel that is not shown yet keeps the request and sends it with
    its first commit. Test for 13 to 16 and 18: `pkg/ui/linux_shell_tests.blood`, "Wayland button bit mapping
    and layer panel helpers handle guards cleanly", where a socket stands in for the compositor.

14. A pointer button is packed in bits 16 and 17 (left 0, right 1, middle 2), as `ui.engine.BUTTON_SHIFT` in
    `core.blood` expects. Other buttons send nothing.

15. The overlay hit rectangles become the surface's input region, so a click outside them reaches the window
    below.

16. `Window.set_layer_keyboard` changes a live panel between `None`, `Exclusive` and `OnDemand`. Hyprland focuses
    an `OnDemand` panel as soon as it opens, so a passive one opens with `None` and changes on the first click.

17. `input_open`, `input_move`, `input_wheel`, `input_key` and `input_close` send real input to the desktop, only
    for Home, Down and Page Down: Wayland through `wlr-virtual-pointer` and `virtual-keyboard`, X11 through XTEST
    (optional, `xcb-xtest`). GNOME and KDE on Wayland have neither and answer `Unsupported`, as do Windows and
    macOS. `read_screen_area` reads only the display it needs, and `ScreenHost` may now be called from any thread,
    each with its own picture. Run by hand on Hyprland and Sway.

18. `Window.begin_panel_move` lets the panel follow the pointer until the left button is released. Wayland uses
    `relative-pointer-unstable-v1` where it exists, because positions inside a panel are measured from wherever
    the panel was at that moment, and sends one move per frame callback. X11 uses root positions. Run by hand on
    nested Hyprland (scales 1, 1.25, 1.5) and Sway (1.25). Two displays and X11 are not tested by hand.

19. The renderer blends in linear light and left premultiplied linear colour encoded as sRGB, while desktops
    blend sRGB colour times alpha. A see-through window now draws to a texture first and one more step writes
    what the desktop expects. An opaque window skips it. Test: `pkg/ui/linux_shell_tests.blood`, "a see-through
    Linux window leaves the pixels that a desktop blends"; it needs a GPU and `libwgpu_native.so` in
    `/usr/local/lib`, and passes without checking otherwise.

20. `open_files` and `save_file` ask the desktop's `org.freedesktop.portal.FileChooser` over libdbus. The dialog is
    tied to the program's window (X11 window id, or `xdg-foreign-unstable-v2` on Wayland). While it is open the
    window still answers the desktop but drops clicks and keys; closing the window closes the dialog and answers
    `Cancelled`. A saved name without an extension gets the first one offered, and the user is asked again when
    that file exists. No portal answers `Unsupported`. `package.blood` now names the D-Bus header folders: before
    this, a packaged program was built without them, so the portal screenshots of 10 were missing too. Fedora
    keeps one of them in `/usr/lib64`, which the manifest check refuses, so a program built on Fedora has
    neither. Tests: `pkg/ui/linux_shell_tests.blood` with a stand-in portal on a private bus. Run by hand on
    Sway with the GTK portal.

21. `read_screen_area_with_pointer` is `read_screen_area` with the mouse pointer painted in by the compositor
    (`overlay_cursor` of `wlr-screencopy`). The portal and X11 pictures have no pointer. An upright XRGB/ARGB
    display is now converted a row at a time instead of a call for each pixel, for a caller that records video.
    `read_screen_area_again` keeps the connection, the shared buffer and the caller's picture memory between
    reads until `end_screen_reading`; one read of a whole 4K display no longer allocates and wipes it each time.
    `ask_screen_area_ahead` lets the compositor copy the next picture while the program works on this one.

22. `bound_key_slot` now asks `field_takes_key` before a window or scope shortcut. An editable single-line field with
    the focus takes the keys that type, erase, move the caret, select all, undo and redo; copy and cut only while
    text is selected; paste stays with the window when it binds it. `View.on_key` on the focused node still comes
    first. Test: `pkg/ui/field_shortcut_tests.blood`.

23. `pkg/ui/win/screen_win.c` implements the `blood_ui_screen_*` ABI on Windows using Per-Monitor V2 DPI awareness
    and GDI `BitBlt` (`SRCCOPY | CAPTUREBLT`) into top-down 32-bit DIB sections per monitor (matching `shell_win.c`'s
    `EnumDisplayMonitors` order, zeroing pixel memory with `SecureZeroMemory`, and painting the cursor when
    requested). `Window.open_cover` now allows Windows (`target_os() == 2`), and `pkg/ui/win/shell_win.c` opens
    borderless topmost square-cornered cover windows pinned to each monitor's exact physical rect (keeping bounds
    across `WM_DPICHANGED`, closing on `VK_ESCAPE`, focusing the cover under the pointer, and seeding an initial
    `EV_MOVE`). `shell_win.c` also packs `WM_RBUTTONDOWN`/`WM_RBUTTONUP` (button 1) and
    `WM_MBUTTONDOWN`/`WM_MBUTTONUP` (button 2) in bits 16..17 matching `ui.engine.BUTTON_SHIFT`. Test:
    `pkg/ui/win_shell_tests.blood`.

24. `ui.front_window` answers the title and the visible frame of the window in front, on Windows, in the points
    of `read_screen` (`GetForegroundWindow`, `DWMWA_EXTENDED_FRAME_BOUNDS`). `None` on other systems. A Windows
    shell window holds 64 global hotkeys instead of 16. A pressed hotkey lets the program it starts take the
    keyboard, and a cover window takes it even when Windows refuses the first call, so Esc closes it. Test: `pkg/ui/win_shell_tests.blood`.

25. `ui.read_screen(pointer: bool = false) -> ui.ScreenRead needs { ui.ScreenHost }` adds an optional `pointer`
    parameter backed by `blood_ui_screen_read_pointer` (default `false` keeps all existing `ui.read_screen()`
    callers unchanged). Wayland sets `overlay_cursor = 1` in `zwlr_screencopy_manager_v1_capture_output`; X11
    queries `xcb_xfixes_get_cursor_image` (optional `xcb-xfixes`) and alpha-blends the premultiplied ARGB32
    cursor onto each captured display; Windows sets `g_pointer` so `paint_cursor_on_dc` draws the cursor via
    `GetCursorInfo` + `DrawIconEx`. Tests: `read_screen pointer option compiles and X11 cursor blending handles
    alpha and clipping` in `pkg/ui/linux_shell_tests.blood`, plus `pkg/ui/win_shell_tests.blood`.

26. `ui.Tray` (`pkg/ui/window/tray.blood`) exposes `Tray.open`, `set_tooltip`, `set_menu`, `poll` (`Activate` /
    `Menu { id }`), and `close` over `ui.TrayHost`. Linux (`pkg/ui/linux/tray_linux.c`) implements
    `org.kde.StatusNotifierItem` (`/StatusNotifierItem`, big-endian ARGB32 `IconPixmap`, `ToolTip`, `Activate`,
    watcher re-registration) and `com.canonical.dbusmenu` (`/MenuBar`, `GetLayout`, `GetGroupProperties`,
    `Event`, `EventGroup`, `LayoutUpdated`) on a private D-Bus session thread. Windows (`pkg/ui/win/tray_win.c`)
    implements `Shell_NotifyIconW` (`NOTIFYICON_VERSION_4`) with `TrackPopupMenuEx`, custom RGBA-to-HICON or
    exe icon resource 1 fallback, and `TaskbarCreated` recovery. Tests: `encode_tray_menu` in `tray.blood`,
    live private `dbus-run-session` test in `pkg/ui/linux_shell_tests.blood`, and `pkg/ui/win_shell_tests.blood`.

27. `Window.raise` and `ui.raise_handle` (`pkg/ui/window/raise.blood`, `ui.RaiseHost` -> `blood_ui_raise`) raise
    and focus a window even when it is already visible or minimized. Windows restores iconic windows (`SW_RESTORE`)
    and calls `take_foreground`; X11 raises with `XCB_STACK_MODE_ABOVE` and sends `_NET_ACTIVE_WINDOW`; Wayland
    binds `xdg-activation-v1` (generated into `pkg/ui/linux/third_party/xdg-activation-v1-{client-protocol.h,protocol.c}`)
    and requests + activates a token on `s->wl_surf`. Tests: `pkg/ui/window/raise.blood`, `pkg/ui/linux_shell_tests.blood`,
    and `pkg/ui/win_shell_tests.blood`.

28. `ui.notify_desktop` (`pkg/ui/window/notify.blood`, `ui.NotifyHost` -> `blood_ui_notify`) and
    `pkg/ui/desktop/win/desktop_win.c` (`blood_ui_desktop_notify` / `dismiss_notification` / `poll_notification_click`)
    deliver native Windows 10/11 toast notifications via `Shell_NotifyIconW` (`NIF_INFO`, reusing the live tray icon
    when open so no duplicate tray icon appears) and Linux D-Bus `org.freedesktop.Notifications.Notify` without
    spawning a subprocess. Tests: `pkg/ui/window/notify.blood`, `pkg/ui/linux_shell_tests.blood`, and
    `pkg/ui/win_shell_tests.blood`.

29. Global hotkeys on Linux outside Hyprland: (a) X11 root-window `xcb_grab_key_checked` across CapsLock/NumLock
    combinations in `pkg/ui/linux/x11_linux.c` (rejecting conflicts via `XCB_ACCESS`, delivering `UI_EV_HOTKEY`,
    and enabling `CAP_HOTKEYS` per live X11 window in `pkg/ui/window/shell.blood`); (b) Wayland desktop portal
    `org.freedesktop.portal.GlobalShortcuts` client (`ui.PortalShortcuts` in `pkg/ui/window/hotkeys.blood` backed
    by `pkg/ui/linux/global_shortcuts_linux.c` implementing `CreateSession`, `BindShortcuts`, `Activated` signal
    queue, and `Session.Close`). Tests: `pkg/ui/window/hotkeys.blood` and live mock portal D-Bus test in
    `pkg/ui/linux_shell_tests.blood`.

30. Direct-pointer trap-site records on `x86_64-apple-darwin`: Mach-O x86_64 forbids 32-bit PC-relative
    subtraction relocations against undefined (`external hidden`) symbols defined in another shard, which broke
    every multi-shard Intel macOS build with `unsupported relocation with subtraction expression`. Added
    `site_uses_direct_ptr(target)` in `compiler/llvm/runtime/trap_sites.blood` so `x86_64-apple-darwin` emits
    and decodes `{ ptr, i32[, ptr] }` records (with matching `@.rt_site` and `among` handler layout in
    `llvm_rt_prelude.blood` and `llvm_unit_rt.blood`) while keeping compact `{ i32, i32[, i32] }` on all other
    targets. Tests: `compiler/llvm/llvm_unit_rt_tests.blood` (`trap site records use direct pointers on x86_64
    macOS and relative offsets on arm64 macOS` + full 24-test suite).

32. Backport of upstream `d4c1d378`, applied unchanged. `target_c_symbol_alias` calls the `$INODE64` names of the
    four `stat` functions on `x86_64-apple-darwin` only, and `te_decode_stat_id` reads the same layout on both Mac
    processors. Tests: `compiler/llvm/llvm_preamble_tests.blood` and `std/rt/term_exit/state_tests.blood` (35 pass).

33. `blood_ui_desktop_clipboard_write_png` in `pkg/ui/desktop/win/desktop_win.c` now decodes the PNG via dynamically
    loaded `gdiplus.dll` (`GdipCreateBitmapFromStream` + `GdipBitmapLockBits` as `PixelFormat32bppARGB`) and publishes
    `"PNG"`, `CF_DIBV5` (`BITMAPV5HEADER` + bottom-up 32bpp BGRA), and `CF_DIB` (`BITMAPINFOHEADER` + bottom-up 32bpp
    BGRA, from which Windows also synthesizes `CF_BITMAP`) in one clipboard session with brief `OpenClipboard` retries.
    Non-PNG inputs still publish the raw `"PNG"` format. No new headers or link libraries are added. Test:
    `Windows PNG clipboard also publishes CF_DIBV5 and CF_DIB` in `pkg/ui/win_shell_tests.blood`.

34. `pkg/ui/win/input_win.c` implements the 8 `blood_ui_input_*` symbols on Windows using Per-Monitor V2 DPI awareness,
    `EnumDisplayMonitors` + dynamically loaded `GetDpiForMonitor` (`shcore.dll`) matching `screen_win.c`'s
    `smallest_scale` logical coordinate system, `SetCursorPos` / `GetCursorPos`, and `SendInput` (`MOUSEEVENTF_WHEEL`
    with negated `WHEEL_DELTA` so positive notches scroll down, and extended-key `VK_HOME` / `VK_DOWN` / `VK_NEXT`
    press+release pairs). Thread-safe via `SRWLOCK` + `InitOnceExecuteOnce`; avoids `<wchar.h>` per Patch #31.
    `wayland_stubs.c` guards its `blood_ui_input_*` stubs with `#if !defined(_WIN32)` and `pkg/ui/package.blood` adds
    `win/input_win.c` to Windows `c_sources`. Test: `Windows input wires Win32 SendInput, SetCursorPos, GetCursorPos,
    and mixed-DPI scaling` in `pkg/ui/win_shell_tests.blood`.

35. Minimal backport of the `WM_MOUSELEAVE` portion of upstream `8e9c2d531` (present in `v0.0.23`). When
    `GetCapture() != hwnd`, `WM_MOUSELEAVE` now pushes `EV_MOVE` with `win_current_mods()`, `clamp_fp16(-1.0)`
    (`-16`) for `a` and `b`, and `mono_ns()`, matching macOS `mouseExited` and Linux Wayland `pointer_left` so
    hovered controls and non-activating panels clear hover on pointer leave. Test: `Windows WM_MOUSELEAVE resets
    tracking and emits off-window EV_MOVE when not captured` in `pkg/ui/win_shell_tests.blood`.

Next candidate, from the ShareX Blood plan: a Windows arm64 target.

Drop a patch when an upstream release has it. Drop the fork when none is left.
