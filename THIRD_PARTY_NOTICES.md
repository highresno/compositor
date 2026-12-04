# Third-party notices

## Compositor for macOS

This program is a Windows port of [Compositor](https://github.com/robbietilton/Compositor), whose design,
behavior and parts of whose code it reproduces. The pixel routines in `src/pixels/` are its `Rendering/*.c`
files, brought over as C++ with their Grand Central Dispatch blocks run on standard threads. The app icon
(`packaging/windows/app.ico`, `resources/brand/app-icon-*.png`) is its icon artwork
(`packaging/icons/original-mac-1024.png`), reframed for Windows by `packaging/icons/make_icons.py`.

    MIT License
    Copyright (c) 2026 Wonder Assembly LLC

The full license text is in [LICENSE](LICENSE).

## Tabler Icons

Icons in `resources/icons/tabler/` are from [Tabler Icons](https://tabler.io/icons) 3.55.0 (`bug`, `trending-up` and
`external-link` from its main branch).

    MIT License
    Copyright (c) 2020-2026 Paweł Kuna

The full license text is in [resources/icons/tabler/LICENSE](resources/icons/tabler/LICENSE).

## Qt

Built with [Qt 6](https://www.qt.io) under the GNU Lesser General Public License v3, linked dynamically.
Qt's source code is available from https://download.qt.io.

## Little CMS

CMYK proofing, CMYK export and CMYK Photoshop files go through [Little CMS](https://www.littlecms.com) 2, built into
the app on Windows.

    MIT License
    Copyright (c) 1998-2024 Marti Maria Saguer

## TinyEXR and miniz

HDR layers' OpenEXR files are read and written with [TinyEXR](https://github.com/syoyo/tinyexr) 1.0.8, built into the
app on Windows together with the [miniz](https://github.com/richgel999/miniz) it bundles.

    TinyEXR: BSD 3-Clause License
    Copyright (c) 2014 - 2021, Syoyo Fujita and many contributors. All rights reserved.

    miniz: MIT License
    Copyright 2013-2014 RAD Game Tools and Valve Software
    Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC

## ONNX Runtime

The subject and depth models run on [ONNX Runtime](https://onnxruntime.ai) 1.20.1, shipped beside the app as
`onnxruntime.dll`.

    MIT License
    Copyright (c) Microsoft Corporation

## Models downloaded on first use

These aren't part of the app. The first time a filter needs one, it is downloaded into the app's data folder from
Hugging Face:

- Subject: [BiRefNet lite](https://huggingface.co/onnx-community/BiRefNet_lite-ONNX), from
  [BiRefNet](https://github.com/ZhengPeng7/BiRefNet), MIT License, Copyright (c) 2024 ZhengPeng.
- Depth: [Depth Anything V2 Small](https://huggingface.co/onnx-community/depth-anything-v2-small), from
  [Depth Anything V2](https://github.com/DepthAnything/Depth-Anything-V2), Apache License 2.0 (the Small model).
