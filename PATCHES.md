# Our patches on Blood

Base: upstream release `v0.0.25` (`427981f4d5a53da52eaa1f70b75170bd23c2de46`). ShareX Blood pins an exact commit of branch `sharex`, versioned `0.0.25+sharex.2` until the next upstream release.
Check this list against the branch: `git log --first-parent --no-merges 427981f4d5a53da52eaa1f70b75170bd23c2de46..sharex`.
Each replay starts from the release tag. A merge that takes nothing (`-s ours`) then joins the old branch, so commits pinned earlier stay reachable and `sharex` is never force-pushed.

This fork follows the grow-together skill in
[skills/grow-together/SKILL.md](skills/grow-together/SKILL.md): smallest patched
fork, one commit per fix, exact pin in the product, replay on each upstream
release, offer every fix back. Upstream anomalyco/blood takes no outside pull
requests, so offering back means an upstream issue with the patch commit linked.
Drop a patch when an upstream release has it. Drop the fork when none is left.

## Fork settings (not patches)

- **Windows Native CI is disabled** in ShareX/blood (1 January 2027; `gh workflow disable windows.yml`). The fork
  publishes no Windows seed, so its nightly built and tested nothing. Its `windows-2022` job also failed, because
  the LLVM cache is limited to `anomalyco/blood` and unpacking from cold ran past the 15-minute step limit. Test
  Windows on SHAREX-NB1. Re-enable with `gh workflow enable windows.yml` once the fork publishes a Windows seed.

## Active patches (31)

Patch numbers stay stable across replays so `FORK PATCH: #<N>` markers in source files keep matching this ledger.

| # | Where | What was wrong | Our issue | Commits | Upstream |
|---|---|---|---|---|---|
| 2 | `pkg/ui` (Linux shell, event routing) | Files dragged onto a window were never delivered: Wayland refused the offer and X11 had no XDND. | ShareX Blood hash-checker | `c76eeab1`, `5e5366ad` | Commented: [anomalyco/blood#166](https://github.com/anomalyco/blood/issues/166#issuecomment-8013238952) |
| 3 | `pkg/ui` (`Style`, surface encoder) | The keyboard focus ring was always the theme text colour at 80%, so an app could not use its accent. | ShareX Blood shared theme | `fc7e5a7d`, `fc04a96f` | Open: [anomalyco/blood#3155](https://github.com/anomalyco/blood/issues/3155) |
| 4 | `pkg/ui` (display ABI, Linux Wayland/X11, stubs) | Windows could only inspect one display, lost fractional Wayland scale and connector names, and could not fullscreen onto a chosen display. | ShareX Blood monitor-test | `7f4f2145` | Commented: [anomalyco/blood#164](https://github.com/anomalyco/blood/issues/164#issuecomment-8013246025) |
| 5 | `pkg/ui/desktop`, `pkg/ui/linux` | `ui.desktop` refused files and PNG images on the Linux clipboard. | ShareX Blood history | `0281a5f0` | Not reported |
| 6 | `pkg/ui/win/shell_win.c` | The display calls of patch 4 returned nothing on Windows. | ShareX Blood monitor-test | `4ea3bbdf`, `0772b717` | Not reported |
| 8 | `pkg/ui/win/shell_win.c` | A window program started from Explorer kept an empty console open. | ShareX Blood, all tools | `1faf442e`, `0772b717` | Open: [anomalyco/blood#4796](https://github.com/anomalyco/blood/issues/4796) |
| 9 | `pkg/ui/step.blood` | A wheel event that an `on_input` handler passed skipped the handlers around it and went straight to the scroll view. | ShareX Blood history | `536d84fa` | Open: [anomalyco/blood#4799](https://github.com/anomalyco/blood/issues/4799) |
| 10 | `pkg/ui` (screen reading, picking surface; Linux, stubs) | A program could not read the pixels on screen or cover the displays to pick one. | ShareX Blood color picker | `b239300f`, `ea574b60`, `2fc11468` | Not reported |
| 11 | `pkg/ui/desktop`, `pkg/ui/linux/clip_host_linux.h` | A program could read only text, files and PNG from the clipboard, not see or read its other formats. | ShareX Blood clipboard-viewer | `921c7c46` | Open: [anomalyco/blood#4802](https://github.com/anomalyco/blood/issues/4802) |
| 12 | `pkg/ui/linux` (`text_fallback_linux.h`, drawing and measuring) | A character in neither the text's face nor DejaVu Sans or Noto Sans, such as Japanese, Korean or Chinese, was drawn as a box. | ShareX Blood qr-code | `f7475acb` | Not reported |
| 13 | `pkg/ui/linux` (panel origin and size) | A layer-shell panel on Wayland could not say where it was, be moved or be resized while open. | ShareX Blood pin-to-screen | `80532cb0` | Open: [anomalyco/blood#4803](https://github.com/anomalyco/blood/issues/4803) |
| 15 | `pkg/ui/linux/wayland_linux.c` | `set_overlay_hits` did nothing for Wayland panels, so their see-through margins caught clicks. | ShareX Blood pin-to-screen | `80532cb0` | Not reported |
| 16 | `pkg/ui/window/wayland.blood`, `pkg/ui/linux` | A live layer panel could not start or stop taking the keyboard. | ShareX Blood pin-to-screen | `80532cb0` | Open: [anomalyco/blood#4804](https://github.com/anomalyco/blood/issues/4804) |
| 17 | `pkg/ui/window/{input,screen}.blood`, `pkg/ui/linux` | A program could not turn the wheel of another window, nor read one part of the screen again and again. | ShareX Blood scrolling-capture | `6333a317` | Not reported |
| 18 | `pkg/ui/window/wayland.blood`, `pkg/ui/linux` | A panel dragged from its own pointer positions lagged and jumped. | ShareX Blood pin-to-screen | `80532cb0`, `5e5366ad` | Open: [anomalyco/blood#4805](https://github.com/anomalyco/blood/issues/4805) |
| 19 | `pkg/ui/linux/wgpu_linux.c` | Half see-through colours in a see-through window came out too bright. | ShareX Blood pin-to-screen | `d03d538c` | Open: [anomalyco/blood#4800](https://github.com/anomalyco/blood/issues/4800) |
| 20 | `pkg/ui/desktop`, `pkg/ui/linux`, `pkg/ui/package.blood` | A Linux program had no open or save dialog, and D-Bus support was never compiled in. | ShareX Blood tools | `adb0c1d3` | Not reported |
| 21 | `pkg/ui/linux/screen_linux.c`, `pkg/ui/window/screen.blood` | A screen picture could not include the mouse pointer. | ShareX Blood screen-recorder | `6333a317` | Not reported |
| 23 | `pkg/ui/win/{screen_win.c,shell_win.c}`, `pkg/ui/window/shell.blood`, `pkg/ui/linux/wayland_stubs.c`, `pkg/ui/package.blood` | Windows had no screen reading (`blood_ui_screen_*`) and no picking cover (`Window.open_cover`). (Mouse button identity moved upstream in `#299`.) | ShareX Blood capture (SHAREX-NB1) | `c0b67e17` | Not reported |
| 24 | `pkg/ui/win/{screen_win.c,shell_win.c}`, `pkg/ui/window/screen.blood`, `pkg/ui/linux/{screen_linux.c,wayland_stubs.c}` | A Windows program could not ask which window is in front, and a cover opened by a hotkey did not get the keyboard, so Esc did not close it. (Fixed hotkey cap removed upstream in `#3588`.) | ShareX Blood capture (SHAREX-NB1) | `c0b67e17` | Not reported |
| 25 | `pkg/ui/window/screen.blood`, `pkg/ui/linux/{screen_linux.c,wayland_stubs.c}`, `pkg/ui/win/screen_win.c`, `pkg/ui/package.blood` | `ui.read_screen()` had no option to include the mouse pointer, and X11 screen reads never painted the cursor. | ShareX Blood capture | `ced71006` | Not reported |
| 26 | `pkg/ui/window/tray.blood`, `pkg/ui/linux/{tray_linux.c,wayland_stubs.c}`, `pkg/ui/win/tray_win.c`, `pkg/ui/package.blood` | Blood had no system tray icon or tray popup menu on Linux or Windows. | ShareX Blood sharex | `8fef6f69` | Not reported |
| 27 | `pkg/ui/window/raise.blood`, `pkg/ui/linux/{shell_linux.h,shell_linux.c,wayland_linux.c,x11_linux.c,protocols_linux.c,wayland_stubs.c}`, `pkg/ui/win/shell_win.c` | Showing a window that was already visible (or minimized) was a no-op and could not raise it to the front. | ShareX Blood sharex | `b1068c7f` | Not reported |
| 28 | `pkg/ui/window/notify.blood`, `pkg/ui/linux/{tray_linux.c,wayland_stubs.c}`, `pkg/ui/win/tray_win.c`, `pkg/ui/desktop/win/desktop_win.c` | Windows had no desktop notifications (`blood_ui_desktop_notify` returned Unsupported) and Linux notifications needed a subprocess. | ShareX Blood sharex | `8fef6f69` | Not reported |
| 29 | `pkg/ui/window/{hotkeys.blood,shell.blood}`, `pkg/ui/linux/{global_shortcuts_linux.c,x11_linux.c,shell_linux.h,shell_linux.c,wayland_stubs.c}`, `pkg/ui/win/shell_win.c`, `pkg/ui/package.blood` | Linux had no global hotkeys outside Hyprland: no X11 root key grabs and no `org.freedesktop.portal.GlobalShortcuts` client. | ShareX Blood sharex | `b1068c7f` | Not reported |
| 31 | `pkg/ui/desktop/win/desktop_win.c` | External `ui.desktop` Windows x86_64 builds failed because `<wchar.h>` pulls in Clang `intrin.h` `__asm__`, rejected under `-fno-gnu-inline-asm`. | ShareX Blood windows-x64 CI | `2edbd37a` | Open: [anomalyco/blood#214](https://github.com/anomalyco/blood/issues/214) |
| 33 | `pkg/ui/desktop/win/desktop_win.c` | `clipboard_write_png` on Windows wrote only the registered `"PNG"` format without `CF_DIBV5` or `CF_DIB`, so Paint, Win+V Clipboard History, browsers, and most Windows apps saw no image on the clipboard. | ShareX Blood toast / history (SHAREX-NB1) | `f16a2f76` | Not reported |
| 34 | `pkg/ui/win/input_win.c`, `pkg/ui/linux/wayland_stubs.c`, `pkg/ui/package.blood`, `pkg/ui/window/input.blood`, `pkg/ui/win_shell_tests.blood` | `ui.input_open` and the `blood_ui_input_*` calls linked the Linux stub on Windows and always returned `Unsupported`, preventing scrolling capture from scrolling other windows on Windows. | ShareX Blood scrolling-capture (SHAREX-NB1) | `40e5c82c` | Not reported |
| 36 | `pkg/ui/linux/{shell_linux.c,wgpu_linux.c,ui_linux.h,smoke_linux.c}`, `pkg/ui/linux_shell_tests.blood` | `ui.PaintRect.material` drew a plain quad on Linux: only macOS could register an app shader, so Leech patched the UI library at compile time. | KovaForge Leech | `ee273083` | Not reported |
| 37 | `pkg/ui/win/{d3d12_win.c,shell_win.c,ui_win.h}`, `pkg/ui/win_shell_tests.blood` | `ui.PaintRect.material` had no registration API or PSO dispatch on Windows D3D12, so custom app shaders (like Statistics liquid vessels) fell back to static flat tiles on Windows. | ShareX Blood history (Statistics) | `3b5c0758` | Not reported |
| 38 | `compiler/drive/pkg_git/lock.blood`, `apps/bdev/ci/ci_main.blood` | Git for Windows 2.51.1 stops with `unable to access 'NUL'` when `GIT_CONFIG_GLOBAL` is `NUL`, so `blood pkg fetch` could not run. | ShareX Blood windows-x64 (SHAREX-NB1) | `e5968671` | Open: [anomalyco/blood#13129](https://github.com/anomalyco/blood/issues/13129), reported by another user. |

## Dropped at v0.0.25 (upstreamed)

| # | Previously patched | Upstream commit / PR |
|---|---|---|
| 1 | `pkg/ui/linux/ui_linux.h`: asm-free `UI_LINUX_DEP_LIB` for fetched Linux dependencies (`#229`) | `d2d2f5b59` (`#6534`, `.blood.deplibs` section + ELF reader) |
| 7 | `pkg/ui/win/shell_win.c`: load icon resource 1 onto `wc.hIcon`/`wc.hIconSm` for Windows windows | `1df7a2f8a` (`#6616`, `exe_inst = GetModuleHandleW(NULL)` + DPI-sized `win_apply_default_window_icon`) |
| 14 | `pkg/ui/linux/wayland_linux.c`: pack pointer button (left/right/middle) in bits 16..17 | `5e1ab940b` (`#299`, cross-host `UI_BUTTON_*` identity on `EV_DOWN`/`EV_UP`) |
| 30 | `compiler/llvm/{llvm_rt_prelude.blood,llvm_unit_rt.blood,llvm_unit_rt_tests.blood}`, `compiler/llvm/runtime/trap_sites.blood`: direct-pointer trap-site records on `x86_64-apple-darwin` | `e83dea253` (`#6212`, trailing owner `ptr` with `fn_off = 0` on x86-64 Mach-O) |

## Dropped at v0.0.23 (upstreamed)

| # | Previously patched | Upstream commit / PR |
|---|---|---|
| 22 | `pkg/ui/step.blood`: focused single-line text field keys ahead of window `View.key` shortcuts (`#4801`) | `0204624df` ([anomalyco/blood#4975](https://github.com/anomalyco/blood/pull/4975)) |
| 32 | `compiler/llvm/runtime/libc.blood`, `std/rt/term_exit/{abi,state}.blood`: `stat$INODE64` alias on `x86_64-apple-darwin` | `d4c1d3782` ([anomalyco/blood#4582](https://github.com/anomalyco/blood/pull/4582)) |
| 35 | `pkg/ui/win/shell_win.c`, `pkg/ui/win_shell_tests.blood`: emit off-window `EV_MOVE` on `WM_MOUSELEAVE` | `8e9c2d531` ([anomalyco/blood#4686](https://github.com/anomalyco/blood/pull/4686)) |

## Details

2. Wayland data device and XDND 5 targets for `text/uri-list`. New host events 20 to 22 (hover, leave,
   drop), `WindowHost.file_drop`, `on_input` kinds `FileHover`, `FileLeave`, `FileDrop`, and
   `ui.dropped_paths`. Local file URIs only; at most 65536 bytes; the Wayland read is non-blocking with a
   500 ms total limit and, after the first byte, a 100 ms idle limit; X11 refuses oversized and incremental (INCR) transfers. No capability
   bit: `CAP_FILE_DROP` stays reserved because active bits must be contiguous. macOS and Windows report no
   drops. Tests: `pkg/ui/file_drop_tests.blood` and `file drop helpers bound the read ...` in
   `pkg/ui/linux_shell_tests.blood`. Real drags from a GTK 3 source, on X11 (Xvfb) and
   Wayland (Sway), were checked by hand on 2026-12-24; no automatic test covers a real drag source.

3. New field `Style.focus_ink: Option<ui.Color>`, default `.None`, which keeps the old ring. On `v0.0.25`,
   `Style` grows from 456 to 472 bytes (`phase0_contract_tests.blood`, `slab_tests.blood`, `overscroll_tests.blood`,
   `android/android_tests.blood`, `scale_xy_tests.blood`).
   Test: the focus ring checks in `pkg/ui/quick_wins_tests.blood`.

4. Three additive `WindowHost` functions (keeping the 64-byte `DisplayMetrics` layout and `toggle_fullscreen`
   unchanged): `blood_ui_displays(host, out, cap)`, `blood_ui_display_name(host, index, out, cap)`, and
   `blood_ui_set_fullscreen_on(host, enable, index)`. Two `DisplayMetrics.flags` bits (`DISPLAY_HAS_PRIMARY = 8`,
   `DISPLAY_HAS_WORK_AREA = 16`) distinguish unknown values from false/full-screen guesses. Wayland binds
   `wl_output` up to version 4 for connector names and `zxdg_output_manager_v1` (generated into
   `pkg/ui/linux/third_party/xdg-output-unstable-v1-{client-protocol.h,protocol.c}`) for logical bounds and
   fractional scales (handling 90/270-degree and flipped quarter-turn transforms via upstream
   `wayland_transform_swaps_axes`); it leaves `IS_PRIMARY`, `HAS_PRIMARY`, and `HAS_WORK_AREA` unset.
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

8. The console is released only when no other process shares it, so output in a terminal still works. Windows 11
   24H2 opens none when the manifest says `consoleAllocationPolicy` is `detached`.

   Test for 6 and 8: `Windows shell lists displays, targets fullscreen and releases its own console` in
   `pkg/ui/win_shell_tests.blood`, which reads the source. They were run by hand on one Windows machine on
   2026-12-24, on the v0.0.19 base.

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
    window's close. macOS returns `Unsupported` (Windows: patch 23). Demo: `pkg/ui/examples/screen_pick.blood`
    (calls `ui.app.Runner.*` and `ui.app.Shell.*` explicitly so `ui.examples` does not add a `ui.app` dependency).
    Tests: `DisplayShot maps ...` and the opt-in `read_screen returns ...` in `pkg/ui/window/wayland_tests.blood`.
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
    its first commit. Test for 13, 15, 16, and 18: `pkg/ui/linux_shell_tests.blood`, "Wayland layer panel helpers
    handle guards cleanly", where a socket stands in for the compositor. (The Patch #14 button-bit check was
    dropped on `v0.0.25` after upstream `#299`.)

15. The overlay hit rectangles become the surface's input region, so a click outside them reaches the window
    below.

16. `Window.set_layer_keyboard` changes a live panel between `None`, `Exclusive` and `OnDemand`. Hyprland focuses
    an `OnDemand` panel as soon as it opens, so a passive one opens with `None` and changes on the first click.

17. `input_open`, `input_move`, `input_wheel`, `input_key` and `input_close` send real input to the desktop, only
    for Home, Down and Page Down: Wayland through `wlr-virtual-pointer` and `virtual-keyboard`, X11 through XTEST
    (optional, `xcb-xtest`). GNOME and KDE on Wayland have neither and answer `Unsupported`, as does macOS
    (Windows: patch 34). `read_screen_area` reads only the display it needs, and `ScreenHost` may now be called
    from any thread, each with its own picture. Run by hand on Hyprland and Sway.

18. `Window.begin_panel_move` lets the panel follow the pointer until the left button is released. Wayland uses
    `relative-pointer-unstable-v1` where it exists, because positions inside a panel are measured from wherever
    the panel was at that moment, and sends one move per frame callback. X11 uses root positions. On `v0.0.25`,
    button tracking uses upstream `s->ptr_buttons` / `UI_BUTTON_LEFT` from `#299`. Run by hand on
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

23. `pkg/ui/win/screen_win.c` implements the `blood_ui_screen_*` ABI on Windows using Per-Monitor V2 DPI awareness
    and GDI `BitBlt` (`SRCCOPY | CAPTUREBLT`) into top-down 32-bit DIB sections per monitor (matching `shell_win.c`'s
    `EnumDisplayMonitors` order, zeroing pixel memory with `SecureZeroMemory`, and painting the cursor when
    requested). `Window.open_cover` now allows Windows (`target_os() == 2`), and `pkg/ui/win/shell_win.c` opens
    borderless topmost square-cornered cover windows pinned to each monitor's exact physical rect (keeping bounds
    across `WM_DPICHANGED`, closing on `VK_ESCAPE`, focusing the cover under the pointer, and seeding an initial
    `EV_MOVE`). Windows right/middle mouse button packing was dropped on `v0.0.25` after upstream `#299`. Test:
    `pkg/ui/win_shell_tests.blood`.

24. `ui.front_window` answers the title and the visible frame of the window in front, on Windows, in the points
    of `read_screen` (`GetForegroundWindow`, `DWMWA_EXTENDED_FRAME_BOUNDS`). `None` on other systems. A pressed
    hotkey lets the program it starts take the keyboard, and a cover window takes it even when Windows refuses
    the first call, so Esc closes it. The fixed 16-hotkey cap was removed upstream in `#3588` (`reserve_hotkey_slot`),
    so the `#define MAX_HOTKEYS 64u` hunk was dropped on `v0.0.25`. Test: `pkg/ui/win_shell_tests.blood`.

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
    guarding against zero `xroot` in unit probes, and enabling `CAP_HOTKEYS` per live X11 window in
    `pkg/ui/window/shell.blood`); (b) Wayland desktop portal `org.freedesktop.portal.GlobalShortcuts` client
    (`ui.PortalShortcuts` in `pkg/ui/window/hotkeys.blood` backed by `pkg/ui/linux/global_shortcuts_linux.c`
    implementing `CreateSession`, `BindShortcuts`, `Activated` signal queue, and `Session.Close`). Tests:
    `pkg/ui/window/hotkeys.blood` and live mock portal D-Bus test in `pkg/ui/linux_shell_tests.blood`.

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

36. `blood_linux_register_material` compiles an app WGSL fragment behind the shared `shaders.wgsl.inc` prelude and draws
    quads of kind `64 + slot` (slots 1 to 8) with it, in painter's order. It returns the slot, or 0 when the slot, the
    source or the entry name is refused or the shader does not compile, and then the slot keeps its previous shader.
    An empty slot draws the plain quad, and a build without wgpu refuses every shader. Adapted from Aravinth-Earth's
    cyriltovena/leech#22 (`1d6882b3`), MIT. Tests: `draws_materials` in `pkg/ui/linux/smoke_linux.c` (`materials=ok`)
    and the headless stub list, both in `pkg/ui/linux_shell_tests.blood`.

37. `blood_win_register_material` and `ui_gpu_register_material` compile an app HLSL fragment (`ps_5_1`) behind the
    shared D3D12 `QuadInst`/`ClipRect`/`quad_vs` (`vs_5_1`) prelude using the existing lazy inbox `d3dcompiler_47.dll`
    loader (zero startup DLL load) and dispatch quads of kind `64 + slot` (slots 1 to 8) in painter's order under
    premultiplied alpha blending (`UI_BLEND_PREMUL`). Invalid HLSL or bad slot/entry returns `0` and leaves the slot's
    previous pipeline intact; passing `src == NULL && len == 0` clears the slot; retained DXBC blobs rebuild the
    material PSOs across `DXGI_ERROR_DEVICE_REMOVED` recovery, and per-ring COM refs keep in-flight PSOs alive.
    Tests: `Windows D3D12 supports per-window HLSL app materials via blood_win_register_material` in
    `pkg/ui/win_shell_tests.blood`.

38. `pkg_git` and `bdev ci` give Git `GIT_CONFIG_GLOBAL=/dev/null` on every host. Git for Windows maps that path
    itself, while some versions refuse `NUL` as a config file. Tests: `pkg_git_isolated_env points Git at an empty
    global config that this host's Git accepts` in `compiler/drive/pkg_git/pkg_git_tests.blood` and
    `ci_git_isolated_env and git object helpers ignore replace refs` in `apps/bdev/ci/ci_tests.blood`.

Next candidate, from the ShareX Blood plan: a Windows arm64 target.

Drop a patch when an upstream release has it. Drop the fork when none is left.
