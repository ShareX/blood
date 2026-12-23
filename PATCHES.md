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

## Details

1. Test: `the Linux host compiles without inline assembly, as a fetched ui dependency does` in
   `pkg/ui/linux_shell_tests.blood`. Windows has a separate report, anomalyco/blood#214, not patched here.

Next candidates, from the ShareX Blood plan: secondary
(right) click delivery in `pkg/ui`, and a Windows arm64 target.

Drop a patch when an upstream release has it. Drop the fork when none is left.
