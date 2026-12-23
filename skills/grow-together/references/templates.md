# Templates

## PATCHES.md (in the fork)

```markdown
# Our patches on <project>

Base: upstream `<tag>` (`<sha>`). The product builds branch `<branch>` as `<version>+<org>.<N>` (e.g. `1.4.2+kovaforge.1`).
Check this list against the branch: `git log --no-merges <tag>..<branch>`.

| # | Where | What was wrong | Our issue | Commits | Upstream |
|---|---|---|---|---|---|
| 1 | <platform or module> | <one plain sentence> | <issue> | <sha> <sha> | <PR link / branch ready / not proposed: why> |

## Details

### 1. <short title>
What it did before, what it does now, files touched, tests, what was not checked, and
what to watch for on the next upgrade.

Drop a patch when an upstream release has it. Drop the fork when none is left.
```

## Upstream pull request

```markdown
<What goes wrong, in one or two sentences, for someone who does not know your project.>

**Reproduce:** <steps, platform, upstream version>

**Cause:** <file and function, and the one fact that explains it>

**Fix:** <what changed, and why this way>

**Checked:** <commands and results, platforms>. Not checked: <what>.
```

Follow upstream's own template instead when it has one.
