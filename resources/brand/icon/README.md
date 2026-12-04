# App icon

A sheet of colour peeling back to show transparency, redrawn as vectors after the original Compositor icon.

- `app-icon.svg`: the icon, used for 64 px and up.
- `app-icon-small.svg`: the same drawing simplified for 16 to 48 px (bigger peel, coarser checks).
- `png/`, `app.ico`: generated from the SVGs by `node tools/icon/build_icons.cjs`. Committed, so builds don't need Node.

Where it shows up: `app.ico` becomes the .exe's icon (CMakeLists.txt, `packaging/windows/app.rc.in`) and the
installer's (`packaging/windows/installer.iss`); the PNGs are the window and taskbar icon (`Brand::appIcon()`), and
are ready for a Linux .desktop entry. To rebrand, replace the two SVGs and run the script.
