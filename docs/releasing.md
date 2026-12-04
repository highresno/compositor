# Releasing and automatic updates

The app checks its update channel's feed once a day (Settings › Updates) and on demand (Help › Check for Updates…).

## Update channels

People choose a channel in Settings › Updates. Each channel has its own appcast, set in `updateChannels` in
`resources/brand/brand.json` (id, name, branch, description, feed); add an entry there to add a channel.

| Channel | Branch | What it gets |
| --- | --- | --- |
| Stable | `main` | Tested and approved releases: a `v*` tag pushed on `main`. |
| Experimental | `experimental` | Every push to `experimental` whose build and tests pass, numbered `x.y.z.<run>`. |

A fresh install follows the channel its installer came from. Right after a switch, the new channel's newest build is
offered even when it is older than the installed one, so going back from Experimental to Stable is one install.

## Publishing (CI)

The `publish` job in `.github/workflows/windows.yml` runs after the Windows build and all tests pass, on a push to
`experimental` or a `v*` tag. It makes a GitHub release of this (public) repository with the installer (a
pre-release, tagged `experimental-<version>`, for Experimental) and adds it to `appcast-<channel>.xml` on the
`updates` branch with `packaging/appcast.py` (size, SHA-256, a link to the release's page, and what's new; see below). The `updates` branch builds nothing, so writing a feed never starts another run. The feeds in
`brand.json` point at `https://raw.githubusercontent.com/highresno/compositor/updates/appcast-<channel>.xml`.

## Making a stable release

1. Raise `VERSION` in `project(compositor VERSION x.y.z ...)` in `CMakeLists.txt` on `main`.
2. Tag it: `git tag -a v0.2.0 -m "Faster brush strokes\nFixed: Crash when closing a tab"` and push the tag. The
   tag's message is the release's "what's new", one change a line (sorted as below). Without a message, the commits
   since the previous `v*` tag are used.

Experimental builds use the same base version with the run number added, so raise `VERSION` on `experimental` too
once a stable release with that version is out.

## What's new (release notes)

Every update offer shows a short "What's new", so you can decide whether to install it now, later or skip it.

- **Written by CI.** The publish job runs `packaging/release_notes.py` over the commits a build brought (Experimental:
  the push; Stable: the tag's message or the commits since the last stable tag). It keeps what people using the app
  would notice and sorts each line into **New**, **Improved** or **Fixed**: a `feat:` / `perf:` / `fix:` prefix decides,
  otherwise the wording does ("crash", "no longer", "fix" → Fixed; "faster", "smoother", "better" → Improved; the rest
  New). Commits about CI, tests, docs, builds or upstream bookkeeping, merges (a merged PR's title is used instead),
  reverts and duplicates are left out, as are `(#12)` suffixes. So: write commit subjects as the change someone
  would see ("Open SVG files as editable paths"), and prefix internal ones with `CI:`, `Tests:`, `Docs:` …
- **Folded together in the app.** When several builds came out since the installed one, the update window lists the
  changes of all of them (newest first, each once) and says how many builds that is. After a channel switch it shows
  only the offered build's own notes.
- **The window** (`src/ui/UpdateDialog.cpp`): the app icon, the new and installed versions and channel, the notes
  grouped with an icon and color per kind (design tokens `color.update.*`, icons `update.*`), the first
  `size.update.collapsed` lines with "Show all N changes" for the rest, a link to the full release notes on GitHub,
  and Skip This Version / Remind Me Later / Install Update.

Try the script locally: `python3 packaging/release_notes.py HEAD~20..HEAD`.

## The appcast format

The feeds are Sparkle-style appcasts, the format the original Mac app uses:

```xml
<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <item>
      <title>Version 0.2.0</title>
      <sparkle:version>0.2.0</sparkle:version>
      <sparkle:shortVersionString>0.2.0</sparkle:shortVersionString>
      <changes>Improved: Faster brush strokes
New: Split Channels command</changes>
      <sparkle:releaseNotesLink>https://github.com/highresno/compositor/releases/tag/v0.2.0</sparkle:releaseNotesLink>
      <enclosure url="https://example.com/Compositor-0.2.0-setup.exe" length="123456789"
                 sparkle:os="windows" sparkle:sha256="<64 hex digits>" type="application/octet-stream"/>
    </item>
  </channel>
</rss>
```

`<changes>` is plain text, one change a line, each starting with `New:`, `Improved:` or `Fixed:` (a line without
one counts as New); the update window groups it. `<sparkle:releaseNotesLink>` (optional, HTTPS) is the "Full release
notes" link. Items for other systems use
`sparkle:os="linux"` (or `macos`); each copy of the app only looks at its own.

## What the app checks before installing

- The download comes from an `https` address and has exactly the feed's `length` and `sha256`.
- On Windows, a signed copy only installs an installer signed by the same publisher. A copy built without a
  certificate installs what its feed describes, held to the feed's size and SHA-256 over HTTPS.
- The installer then runs with `/SILENT`, closes the running copy and opens the new one.

On Linux the update is downloaded and its folder opened, for the system's own package tools.

## Code signing (Windows)

Store a code-signing certificate as repository secrets:

- `WINDOWS_CERTIFICATE`: the `.pfx` file, base64-encoded (`base64 -w0 cert.pfx`).
- `WINDOWS_CERTIFICATE_PASSWORD`: its password.

With them set, CI signs `PhotoEditor.exe` and the installer (SHA-256, timestamped). Without them it builds unsigned,
and Windows SmartScreen warns on first launch. An EV or Azure Trusted Signing certificate clears SmartScreen at once;
an ordinary OV one builds reputation over time.

## The app icon

The icon is the original Mac app's artwork (`packaging/icons/original-mac-1024.png`), reframed for Windows: no macOS
margin or shadow, nearly filling its square with gently rounded corners, and zoomed in on the page peel at 24 px and
below so it still reads in the taskbar. `python3 packaging/icons/make_icons.py` (needs Pillow) writes
`packaging/windows/app.ico` (16–256 px: the .exe through `app.rc`, and the installer) and
`resources/brand/app-icon-*.png` (every window's icon, set in `main.cpp`). The outputs are committed, so building
doesn't need Python.
