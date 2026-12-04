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

## How upstream PRs come in

Every upstream pull request after the baseline gets a row in the PR log below, with one of these statuses:

- **Not reviewed**: listed but not yet looked at.
- **Proposed**: an AI has summarized it and recommends taking it; waiting for Magnus.
- **Implemented**: ported, with the commit here that did it.
- **Rejected**: Magnus decided not to take it, with the reason.
- **Not applicable**: Mac-only (AppKit, Metal, Sparkle, notarization …) with nothing to port.

The routine, run whenever Magnus asks ("check upstream"):

1. List upstream PRs and commits newer than the last row in the log:
   `git log --reverse --format="%h %cs %s" <last logged commit>..origin/main` in a clone of upstream, and the
   repository's pull requests on GitHub (merged ones; open ones only if asked).
2. Add each new PR to the log as **Not reviewed**, then read it and change it to **Proposed** (worth porting: say
   briefly why) or **Not applicable**.
3. Ask Magnus which of the proposed ones to take. **Nothing is ported without his yes.** (The only exception was the
   first build of the app, up to the baseline above.)
4. For each yes: port it the way this app is built (tokens in `resources/theme/tokens.json`, icons through
   `IconProvider`, the display name in `resources/brand/brand.json`, tests on Linux), then mark it **Implemented**
   with the commit. For each no: mark it **Rejected** with his reason.
5. Move the baseline table up to the newest upstream commit that's been reviewed.

Porting notes: the C++ keeps the Swift file names in comments (e.g. `(ToolRail.swift)`), so a change to a Swift
file leads to the code to look at. A bug fix upstream may not apply here; check that the bug exists first.

## Our own changes come first

This port is its own app now and gets changes of its own. When an upstream change conflicts with a deliberate change made
here (look, behavior, shortcuts, file handling), **keep ours**: such a PR is Rejected, or ported only in part, and the log
says so. Upstream is a source of ideas and bug fixes, not something to follow line by line.

## PR log

| PR | Upstream title | Status | Notes / our commit |
|---|---|---|---|
| #1–#344 | Everything merged up to commit `1747d98` | Implemented | The first build of the port (see `docs/porting-checklist.md`) |
| #345–#350 | Not merged at the baseline | Not reviewed | Check at the next "check upstream" |
