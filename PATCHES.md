# Our patches on Blood

Base: upstream `dev` at `4626a56252279d192a4b4bc3764486b3f5e01597` (after release `v0.0.19`, `2d107f13`). ShareX Blood pins an exact commit of branch `sharex`, versioned `0.0.19+sharex.<N>` until the next upstream release.
Check this list against the branch: `git log --no-merges 4626a56252279d192a4b4bc3764486b3f5e01597..sharex`.

This fork follows the grow-together skill in
[skills/grow-together/SKILL.md](skills/grow-together/SKILL.md): smallest patched
fork, one commit per fix, exact pin in the product, replay on each upstream
release, offer every fix back. Upstream anomalyco/blood takes no outside pull
requests, so offering back means an upstream issue with the patch commit linked.
Drop a patch when an upstream release has it. Drop the fork when none is left.

| # | Where | What was wrong | Our issue | Commits | Upstream |
|---|---|---|---|---|---|
| 1 | `pkg/ui/linux/ui_linux.h` | No project outside the Blood repository could build a Linux window: fetched packages compile with `-fno-gnu-inline-asm`, which refused `UI_LINUX_DEP_LIB`. | ShareX Blood Indexer | `3f8d4c91` | Open: [anomalyco/blood#229](https://github.com/anomalyco/blood/issues/229). The patch is binoverfl0w's, posted there. |
| 2 | `pkg/ui` (Linux shell, event routing) | Files dragged onto a window were never delivered: Wayland refused the offer and X11 had no XDND. | ShareX Blood hash-checker | `0329d3f8` | Not reported |
| 3 | `pkg/ui` (`Style`, surface encoder) | The keyboard focus ring was always the theme text colour at 80%, so an app could not use its accent. | ShareX Blood shared theme | `3ed402aa` | Not reported |
| 4 | `pkg/ui` (display ABI, Linux Wayland/X11, stubs) | Windows could only inspect one display, lost fractional Wayland scale and connector names, and could not fullscreen onto a chosen display. | ShareX Blood monitor-test | `bf4106c2` | Not reported |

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
   unplugged Wayland slots so removed indices return `0` cleanly instead of crashing. macOS, Windows, Android,
   iOS, and headless Linux return `0` (with `ENOSYS` on headless Linux). Tests: `multi-display Wayland helpers
   ...` in `pkg/ui/linux_shell_tests.blood` and the ABI/stub checks in `pkg/ui/window_host_tests.blood`.
   Checked by hand on Wayland (Sway, two outputs, one at 150%). X11 with two monitors is not tested.

Next candidates, from the ShareX Blood plan: secondary
(right) click delivery in `pkg/ui`, and a Windows arm64 target.

Drop a patch when an upstream release has it. Drop the fork when none is left.
