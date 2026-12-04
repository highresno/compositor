# The launcher

A small app beside the editor, in the same look, that works like Blender Launcher: it lists the ready-made builds on
GitHub, installs as many as you like side by side, and starts the one you pick. Nothing is compiled on your computer,
so you need neither Visual Studio nor Qt, and a new version is a minute away.

**Download:** <https://github.com/highresno/compositor/releases/download/launcher/Compositor-Launcher-windows.zip>.
Unpack it anywhere and run `PhotoEditorLauncher.exe`. The installer also puts a "Compositor Launcher" shortcut in the
Start menu.

## What it lists

| Line | Comes from | Updated |
| --- | --- | --- |
| Stable | `v*` tags on `main` | when a release is tagged |
| Experimental | every approved push to `experimental` | after each green build |
| Each open pull request | the pull request's branch | on every push to it; removed when it closes |

Each line shows what is installed and one button: **Download**, **Update** (beside **Start**, for the version you
already have) or **Start**. Selecting a line shows its release notes (New / Improved / Fixed, as
`packaging/release_notes.py` writes them). The ⋯ menu starts or removes older versions, opens the folder and the
release or pull request on GitHub. Double-clicking a line starts it.

An update replaces the line's previous version, unless **Keep the previous version when updating** is on in Settings.
Versions are kept in `%LOCALAPPDATA%\Highres\PhotoEditorLauncher\versions` (changeable in Settings), a folder each,
and they share the editor's settings. A pull request whose build is gone (merged or closed) stays listed while it is
installed, marked "pull request closed".

Copies the launcher installed have `launcher-managed.json` beside the program; the editor then leaves updating to the
launcher (Help › Check for Updates says so). Copies from the installer keep updating themselves as before
(docs/releasing.md).

## Developer mode

Settings › Developer mode adds a **Build locally** page: choose your clone of the repository and a branch (the
channels' and every pull request's branch are listed), and **Build and start** runs `bygg.bat` there
(docs/bygge-lokalt.md), showing its output. The ⋯ menu of a pull request offers **Build this branch locally**.

## How builds reach it (CI)

`.github/workflows/windows.yml`:

- The build job makes `Compositor-<version>-windows.zip` (the app without the launcher) and
  `Compositor-Launcher-windows.zip` (the launcher alone), both with Windows' own tar.
- `publish` (pushes to `experimental`, `v*` tags) attaches the app's zip to the channel's release beside the installer,
  and replaces the file of the rolling `launcher` release (`packaging/launcher_release.sh`).
- `publish-pr` (pull requests from this repository) keeps the release `pr-<number>`: a pre-release named
  "PR #n: title", whose text starts with `<!-- launcher {"pr":n,"branch":"…","title":"…"} -->` followed by the pull
  request's notes, and holding its zip. Pull request builds are numbered like Experimental (`x.y.z.<run>`).
- `.github/workflows/pr-builds.yml` deletes that release and its tag when the pull request closes.

The launcher reads `GET /repos/{repository}/releases?per_page=100` and `/releases/latest` (the repository is
`repository` in `resources/brand/brand.json`), at start, every 30 minutes and on ⟳, with ETags so an unchanged list
doesn't count against GitHub's limit of 60 unsigned requests an hour. It keeps the last list for when GitHub can't be
reached. A release counts when it has an archive for this system: `*-windows.zip` here, `*-linux.tar.gz` once Linux
builds are published, so the launcher works on Linux unchanged.

Each download is checked against the size and SHA-256 GitHub reports, unpacked into a hidden folder and moved into
place only when complete.

## Code

`src/launcher`: `Catalog` (releases → builds), `Library` (installed versions), `Installer` (download, check, unpack),
`LocalBuild` (developer mode), `LauncherWindow`, `main.cpp`. It shares the brand, design tokens, theme and icons with
the editor through the `pe_look` library. Tests: `tests/LauncherTests.cpp`. Screenshot from sample releases:

    PhotoEditorLauncher --releases tests/data/launcher-releases.json --library <empty folder> --screenshot launcher.png
