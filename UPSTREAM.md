# Upstream: where this port comes from

This app is a rewrite of the macOS app [robbietilton/Compositor](https://github.com/robbietilton/Compositor) (MIT) in
C++20 and Qt 6. No code is shared: the Swift original is read as the specification, and each behavior is ported.

## The baseline

| | |
|---|---|
| Upstream repository | https://github.com/robbietilton/Compositor |
| Branch | `main` |
| Ported up to commit | `1747d98adf27dde9aea979e24b840039330b4644` (2026-12-02, "Transform bar: widen Scale field to fit two-decimal values") |
| Last merged pull request in that history | #344, "Export a PSD holding about one copy of its pixels at a time" (2026-12-02) |
| Highest PR number on upstream at the time | #350, so open or later PRs from #345 on aren't included |

When upstream changes are ported later, update this table to the new commit and PR.

## Bringing in later upstream changes

1. Clone upstream and list what's new since the baseline commit:
   `git log --reverse --format="%h %cs %s" 1747d98adf27dde9aea979e24b840039330b4644..origin/main`.
   Merged PRs show up as `(#N)` or `Merge pull request #N`.
2. Read each change (`git show <commit>`) and sort it into:
   - **Bug fixes**: find the matching C++ code (the port keeps the Swift file names in comments, e.g. `(ToolRail.swift)`), check
     whether the bug exists here too, and fix it the port's way.
   - **New features**: port them, through design tokens (`resources/theme/tokens.json`), the icon layer
     (`IconProvider`), and the display name in `resources/brand/brand.json`, as the rest of the app does.
   - **Mac-only changes** (AppKit, Metal, Sparkle, notarization …): skip them, or find the Windows/Linux equivalent.
3. Add tests (Linux, offscreen) and update `docs/porting-checklist.md`.
4. Update the baseline table above.

## Our own changes come first

This port is its own app now and gets changes of its own. When an upstream change conflicts with a deliberate change made
here (look, behavior, shortcuts, file handling), **keep ours** and note the upstream change as skipped, with the reason,
in the list below. Upstream is a source of ideas and bug fixes, not something to follow line by line.

## Skipped upstream changes

_None yet._
