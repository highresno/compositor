# Compositor for Windows

A Windows version of the [Compositor](https://github.com/robbietilton/Compositor) image editor, built to look and
work the same. C++20, Qt 6 for the interface and Direct3D 12 for the canvas.

The plan and the order of work are in [docs/porting-checklist.md](docs/porting-checklist.md).

## Try it

The [launcher](docs/launcher.md) downloads ready-made builds of Stable, Experimental and every open pull request
and keeps them side by side: [Compositor-Launcher-windows.zip](https://github.com/highresno/compositor/releases/download/launcher/Compositor-Launcher-windows.zip).

## Build

Needs Windows 10 or 11, Visual Studio 2022 (Desktop development with C++), CMake 3.24+ and Qt 6.8 for MSVC 2022
64-bit.

```powershell
# From a "x64 Native Tools Command Prompt for VS 2022", with Qt's bin folder on PATH or CMAKE_PREFIX_PATH set:
cmake --preset windows-release
cmake --build --preset windows-release
build\release\PhotoEditor.exe
```

On your own PC the quickest way is `bygg.bat`: it sets everything up the first time, then builds only what changed and
starts the app ([docs/bygge-lokalt.md](docs/bygge-lokalt.md)).

Every push to `main` is also built by GitHub Actions; the ready-to-run app is under the run's **Artifacts**.

## Rules of the code

- **No product name in code.** The app is `PhotoEditor` inside the code. The name people see, and anything tied to
  it, is in [resources/brand/brand.json](resources/brand/brand.json).
- **Design tokens for all styling.** Colors, sizes, radii and fonts live in
  [resources/theme/tokens.json](resources/theme/tokens.json), with a dark and a light theme. The style sheet
  ([app.qss](resources/theme/app.qss)) and widgets that paint themselves only read tokens; no literal colors or
  sizes in widgets.
- **Icons by meaning.** Widgets ask for `Icon::ToolBrush`, never a file. The artwork comes from an `IconProvider`;
  the current one reads [Tabler Icons](resources/icons/tabler/) through its `map.json`. To switch library, add a
  folder with the new SVGs and a `map.json`, and point `main.cpp` at it.
- **The macOS original is the reference.** Each part is ported from the matching Swift file, and the values in the
  tokens name where they come from.

## License

MIT. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
