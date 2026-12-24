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
| 8 | `pkg/ui/win/shell_win.c` | A window program started from Explorer kept an empty console open. | ShareX Blood, all tools | `6e1043cd`, `bb857ac1` | Not reported |
| 9 | `pkg/ui/step.blood` | A wheel event that an `on_input` handler passed skipped the handlers around it and went straight to the scroll view. | ShareX Blood history | `04714ca5` | Not reported |
| 10 | `pkg/ui` (screen reading, picking surface; Linux, stubs) | A program could not read the pixels on screen or cover the displays to pick one. | ShareX Blood color picker | `4954276d`, `16c72361`, `368a6e33` | Not reported |
| 11 | `pkg/ui/desktop`, `pkg/ui/linux/clip_host_linux.h` | A program could read only text, files and PNG from the clipboard, not see or read its other formats. | ShareX Blood clipboard-viewer | `7ee678db` | Not reported |
| 12 | `pkg/ui/linux` (`text_fallback_linux.h`, drawing and measuring) | A character in neither the text's face nor DejaVu Sans or Noto Sans, such as Japanese, Korean or Chinese, was drawn as a box. | ShareX Blood qr-code | `d14af8d4` | Not reported |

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

Next candidates, from the ShareX Blood plan: secondary
(right) click delivery in `pkg/ui`, and a Windows arm64 target.

Drop a patch when an upstream release has it. Drop the fork when none is left.
