cmake_minimum_required(VERSION 3.24)

# The project's working name. The name users see lives in resources/brand/brand.json, not here.
project(compositor VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Svg Test Concurrent Network)

# The original's pixel routines (Rendering/*.c), brought over as C++: no Qt, nothing but the pixels they're handed.
add_library(pe_pixels STATIC
    src/pixels/AdjustPixels.cpp
    src/pixels/DitherPixels.cpp
    src/pixels/HealPixels.cpp
    src/pixels/LensPixels.cpp
    src/pixels/NoisePixels.cpp
    src/pixels/PatchPixels.cpp
)
target_include_directories(pe_pixels PUBLIC src)
if(MSVC)
    target_compile_definitions(pe_pixels PRIVATE _USE_MATH_DEFINES)
endif()

# The document model and file format: no interface code, so it can be tested on its own.
add_library(pe_core STATIC
    src/document/BlendMode.cpp
    src/document/BlendMath.cpp
    src/document/Flatten.cpp
    src/document/Document.cpp
    src/document/History.cpp
    src/document/ProjectStore.cpp
    src/document/EditorSession.cpp
    src/document/LayerActions.cpp
    src/document/TransformActions.cpp
    src/document/TransformMath.cpp
    src/document/BrushStroke.cpp
    src/document/BrushActions.cpp
    src/document/ColorPicker.cpp
    src/document/MaskActions.cpp
    src/document/Selection.cpp
    src/document/MagicWand.cpp
    src/document/GradientActions.cpp
    src/document/Shape.cpp
    src/document/Artboard.cpp
    src/document/Swatches.cpp
    src/document/Symbols.cpp
    src/document/LibraryActions.cpp
    src/document/SharpRender.cpp
    src/document/PdfImport.cpp
    src/document/ArtboardActions.cpp
    src/document/SmartObject.cpp
    src/document/SmartObjectActions.cpp
    src/document/Vector.cpp
    src/document/Retouch.cpp
    src/document/ShapeActions.cpp
    src/document/VectorActions.cpp
    src/document/VectorGeometry.cpp
    src/document/VectorExport.cpp
    src/document/SvgImport.cpp
    src/document/Text.cpp
    src/document/TypeActions.cpp
    src/document/LayerEffects.cpp
    src/document/EffectActions.cpp
    src/document/SelectionActions.cpp
    src/document/EditActions.cpp
    src/document/CanvasActions.cpp
    src/document/CropMath.cpp
    src/document/Guides.cpp
    src/document/LayerAlign.cpp
    src/document/Distort.cpp
    src/document/LayerDistances.cpp
    src/document/ImageExport.cpp
    src/document/ImageImport.cpp
    src/document/PsdImport.cpp
    src/document/Gif.cpp
    src/document/GifActions.cpp
    src/document/DepthActions.cpp
    src/document/PsdLive.cpp
    src/document/PsdExport.cpp
    src/document/Cmyk.cpp
    src/document/Movie.cpp
    src/document/FloatingSelection.cpp
    src/document/RawDevelop.cpp
    src/document/MovieActions.cpp
    src/document/ColorRangeActions.cpp
    src/document/AutomationActions.cpp
    src/document/Hdr.cpp
    src/document/InkFiles.cpp
    src/document/ProjectWatcher.cpp
    src/document/Adjustments.cpp
    src/document/Filters.cpp
    src/document/LensEffects.cpp
    src/document/LightEffects.cpp
    src/document/SubjectRemoval.cpp
    src/document/CameraRaw.cpp
    src/document/CameraRawActions.cpp
    src/document/AdjustmentJson.cpp
    src/document/AdjustmentActions.cpp
    src/document/Viewport.cpp
    src/document/Navigation.cpp
    src/ml/Models.cpp
)
target_include_directories(pe_core PUBLIC src)
# Camera Raw's color tables and Shadows' coefficients, measured from Photoshop by the original (resources/cameraraw).
qt_add_resources(pe_core "cameraraw" PREFIX "/cameraraw" BASE resources/cameraraw
    FILES resources/cameraraw/CameraRawTables.bin resources/cameraraw/CameraRawShadows.bin)
find_package(Threads REQUIRED)
target_link_libraries(pe_pixels PUBLIC Threads::Threads)
target_link_libraries(pe_core PUBLIC Qt6::Core Qt6::Gui Qt6::Svg Qt6::Concurrent Threads::Threads pe_pixels)

# Import decoders (src/document/ImageImport.cpp). PDF pages through Qt PDF where it's installed; HEIC/HEIF and camera
# RAW through Windows Imaging Component on Windows, and libheif and LibRaw elsewhere when found. Without one, that kind
# of file is refused with a message saying so.
find_package(Qt6 6.4 QUIET COMPONENTS Pdf)
if(TARGET Qt6::Pdf)
    target_link_libraries(pe_core PUBLIC Qt6::Pdf)
    target_compile_definitions(pe_core PUBLIC PE_HAS_PDF)
    message(STATUS "PDF import: Qt PDF")
else()
    message(STATUS "PDF import: off (install the Qt PDF module)")
endif()
if(WIN32)
    target_link_libraries(pe_core PUBLIC windowscodecs ole32)
    target_compile_definitions(pe_core PUBLIC PE_HAS_WIC)
    message(STATUS "HEIC and RAW import: Windows Imaging Component")
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBHEIF QUIET IMPORTED_TARGET libheif)
        pkg_check_modules(LIBRAW QUIET IMPORTED_TARGET libraw_r)
    endif()
    if(LIBHEIF_FOUND)
        target_link_libraries(pe_core PUBLIC PkgConfig::LIBHEIF)
        target_compile_definitions(pe_core PUBLIC PE_HAS_HEIF)
    endif()
    if(LIBRAW_FOUND)
        target_link_libraries(pe_core PUBLIC PkgConfig::LIBRAW)
        target_compile_definitions(pe_core PUBLIC PE_HAS_LIBRAW)
    endif()
    message(STATUS "HEIC import: ${LIBHEIF_FOUND}; RAW import: ${LIBRAW_FOUND}")
endif()

# Little CMS (MIT), for CMYK proofing and export (src/document/Cmyk.cpp): the system's where pkg-config finds it, otherwise
# its release built here (always on Windows).
option(PE_BUNDLED_LCMS "Build Little CMS from its release instead of using the system's" OFF)
if(NOT WIN32 AND NOT PE_BUNDLED_LCMS)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LCMS2 QUIET IMPORTED_TARGET lcms2)
    endif()
endif()
if(LCMS2_FOUND)
    target_link_libraries(pe_core PUBLIC PkgConfig::LCMS2)
    message(STATUS "Little CMS: system")
else()
    include(FetchContent)
    FetchContent_Declare(lcms2
        URL https://github.com/mm2/Little-CMS/releases/download/lcms2.16/lcms2-2.16.tar.gz
        URL_HASH SHA256=d873d34ad8b9b4cea010631f1a6228d2087475e4dc5e763eb81acc23d9d45a51
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(lcms2)
    file(GLOB LCMS2_SOURCES ${lcms2_SOURCE_DIR}/src/*.c)
    add_library(lcms2_bundled STATIC ${LCMS2_SOURCES})
    target_include_directories(lcms2_bundled PUBLIC ${lcms2_SOURCE_DIR}/include)
    target_compile_definitions(lcms2_bundled PUBLIC CMS_NO_REGISTER_KEYWORD)
    set_target_properties(lcms2_bundled PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(pe_core PUBLIC lcms2_bundled)
    message(STATUS "Little CMS: built from its 2.16 release")
endif()

# TinyEXR reads and writes HDR layers' OpenEXR files (src/document/Hdr.cpp): the system's where there is one, otherwise
# its 1.0.8 release built here with its bundled miniz (always on Windows).
option(PE_BUNDLED_TINYEXR "Build TinyEXR from its release instead of using the system's" OFF)
if(NOT WIN32 AND NOT PE_BUNDLED_TINYEXR)
    find_package(tinyexr CONFIG QUIET)
endif()
if(TARGET tinyexr::tinyexr)
    target_link_libraries(pe_core PUBLIC tinyexr::tinyexr)
    target_compile_definitions(pe_core PUBLIC PE_HAS_EXR)
    message(STATUS "OpenEXR (HDR layers): system TinyEXR")
else()
    include(FetchContent)
    FetchContent_Declare(tinyexr
        GIT_REPOSITORY https://github.com/syoyo/tinyexr.git
        GIT_TAG 6c8742cc8145c8f629698cd8248900990946d6b1 # v1.0.8
        SOURCE_SUBDIR none)
    FetchContent_MakeAvailable(tinyexr)
    file(WRITE "${CMAKE_BINARY_DIR}/tinyexr_bundled.cc" "#define TINYEXR_IMPLEMENTATION\n#include \"tinyexr.h\"\n")
    add_library(tinyexr_bundled STATIC "${CMAKE_BINARY_DIR}/tinyexr_bundled.cc" "${tinyexr_SOURCE_DIR}/deps/miniz/miniz.c")
    target_include_directories(tinyexr_bundled PUBLIC "${tinyexr_SOURCE_DIR}" "${tinyexr_SOURCE_DIR}/deps/miniz")
    target_compile_definitions(tinyexr_bundled PUBLIC TINYEXR_USE_MINIZ=1 TINYEXR_USE_THREAD=0 TINYEXR_USE_OPENMP=0)
    set_target_properties(tinyexr_bundled PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_link_libraries(pe_core PUBLIC tinyexr_bundled)
    target_compile_definitions(pe_core PUBLIC PE_HAS_EXR)
    message(STATUS "OpenEXR (HDR layers): TinyEXR built from its 1.0.8 release")
endif()

# ONNX Runtime, which runs the subject and depth models (src/ml): the Microsoft.ML.OnnxRuntime NuGet package unpacked
# at PE_ONNXRUNTIME_DIR (see .github/workflows). Without it the app builds and runs, and the filters that want a
# subject use the layer's transparency instead.
set(PE_ONNXRUNTIME_DIR "" CACHE PATH "The unpacked Microsoft.ML.OnnxRuntime NuGet package")
set(PE_ONNXRUNTIME_RUNTIME "")
if(PE_ONNXRUNTIME_DIR)
    if(WIN32)
        set(ort_native "${PE_ONNXRUNTIME_DIR}/runtimes/win-x64/native")
        add_library(onnxruntime SHARED IMPORTED)
        set_target_properties(onnxruntime PROPERTIES IMPORTED_LOCATION "${ort_native}/onnxruntime.dll"
                                                     IMPORTED_IMPLIB "${ort_native}/onnxruntime.lib")
        set(PE_ONNXRUNTIME_RUNTIME "${ort_native}/onnxruntime.dll")
    else()
        # The package's library answers to libonnxruntime.so.1, a name it doesn't ship under: copied in as that.
        set(ort_native "${PE_ONNXRUNTIME_DIR}/runtimes/linux-x64/native")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/onnxruntime")
        file(COPY_FILE "${ort_native}/libonnxruntime.so" "${CMAKE_BINARY_DIR}/onnxruntime/libonnxruntime.so.1" ONLY_IF_DIFFERENT)
        add_library(onnxruntime SHARED IMPORTED)
        set_target_properties(onnxruntime PROPERTIES IMPORTED_LOCATION "${CMAKE_BINARY_DIR}/onnxruntime/libonnxruntime.so.1"
                                                     IMPORTED_SONAME "libonnxruntime.so.1")
        set(PE_ONNXRUNTIME_RUNTIME "${CMAKE_BINARY_DIR}/onnxruntime/libonnxruntime.so.1")
    endif()
    set_target_properties(onnxruntime PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${PE_ONNXRUNTIME_DIR}/build/native/include")
    target_link_libraries(pe_core PUBLIC onnxruntime)
    target_compile_definitions(pe_core PUBLIC PE_HAS_ONNXRUNTIME)
    message(STATUS "Subject and depth models: ONNX Runtime from ${PE_ONNXRUNTIME_DIR}")
else()
    message(STATUS "Subject and depth models: off (set PE_ONNXRUNTIME_DIR to the unpacked Microsoft.ML.OnnxRuntime package)")
endif()

# Generic internal name: nothing in the code depends on the product name.
set(APP_TARGET PhotoEditor)

# What AI apps can ask over MCP, shared by the editor and its companion (docs/mcp.md).
add_library(pe_automation STATIC src/automation/AutomationProtocol.cpp)
target_include_directories(pe_automation PUBLIC src)
target_link_libraries(pe_automation PUBLIC Qt6::Core Qt6::Network)

# The MCP server AI apps start, installed next to the editor: it hands their tool calls to the running editor.
string(TOLOWER "${APP_TARGET}-mcp" MCP_TARGET)
qt_add_executable(${MCP_TARGET} tools/mcp/main.cpp tools/mcp/mcp.qrc)
target_link_libraries(${MCP_TARGET} PRIVATE pe_automation)
target_compile_definitions(${MCP_TARGET} PRIVATE PE_APP_NAME="${APP_TARGET}")

# Everything but main(): the window and its widgets, in a library the interface tests link too.
# The look shared by the editor and the launcher: the brand, design tokens, theme and icons.
add_library(pe_look STATIC
    src/app/Brand.cpp
    src/theme/Tokens.cpp
    src/theme/Theme.cpp
    src/icons/IconProvider.cpp
    src/icons/SvgIconProvider.cpp
)
target_include_directories(pe_look PUBLIC src)
target_link_libraries(pe_look PUBLIC Qt6::Widgets Qt6::Svg)

set(UI_SOURCES
    src/app/Updater.cpp
    src/ui/MainWindow.cpp
    src/ui/ToolRail.cpp
    src/ui/GifTimeline.cpp
    src/ui/Shortcuts.cpp
    src/ui/ToolHeaderBar.cpp
    src/ui/AppearancePanel.cpp
    src/ui/LibraryPanel.cpp
    src/ui/Controls.cpp
    src/ui/ColorPalette.cpp
    src/ui/CommandPalette.cpp
    src/ui/FontPicker.cpp
    src/ui/RawDevelopDialog.cpp
    src/ui/ImageDialogs.cpp
    src/ui/LayersPanel.cpp
    src/ui/LayerList.cpp
    src/ui/StatusBar.cpp
    src/ui/CanvasPills.cpp
    src/ui/Tools.cpp
    src/ui/NewCanvasPanel.cpp
    src/ui/ProjectTabs.cpp
    src/ui/ExportDialog.cpp
    src/ui/AdjustmentControls.cpp
    src/ui/AdjustmentPanel.cpp
    src/ui/ColorRangePanel.cpp
    src/ui/EditorAutomation.cpp
    src/ui/McpConnect.cpp
    src/ui/SettingsDialog.cpp
    src/ui/UpdateDialog.cpp
    src/ui/CameraRawPanel.cpp
    src/ui/EffectsPanel.cpp
    src/ui/ModelDownloads.cpp
    src/render/CanvasView.cpp
    src/render/CanvasTextEditor.cpp
    src/render/CanvasRulers.cpp
    src/render/Navigator.cpp
)

add_library(pe_ui STATIC ${UI_SOURCES})
target_include_directories(pe_ui PUBLIC src)
target_link_libraries(pe_ui PUBLIC pe_look pe_core pe_automation Qt6::Widgets Qt6::Svg Qt6::Network)
target_compile_definitions(pe_ui PUBLIC PE_MCP_NAME="${MCP_TARGET}")
# Release builds from CI: the update channel they belong to (the default one a fresh install follows) and, for
# Experimental, the build number added to the version (0.2.0.57), so every build is newer than the last.
set(PE_UPDATE_CHANNEL "" CACHE STRING "The update channel this build belongs to (stable, experimental)")
set(PE_BUILD_NUMBER "" CACHE STRING "A build number added to the version")
set(PE_APP_VERSION "${PROJECT_VERSION}")
if(PE_BUILD_NUMBER)
    set(PE_APP_VERSION "${PROJECT_VERSION}.${PE_BUILD_NUMBER}")
endif()
# Only on the files that read them: the build number changes with every Experimental build, and as a definition on
# the whole library it would make every file compile again (and miss the compiler cache) each time.
set_property(SOURCE src/app/Updater.cpp src/main.cpp tests/InterfaceTests.cpp APPEND PROPERTY COMPILE_DEFINITIONS
             PE_VERSION="${PE_APP_VERSION}" PE_UPDATE_CHANNEL="${PE_UPDATE_CHANNEL}")
if(WIN32)
    target_link_libraries(pe_ui PRIVATE wintrust crypt32)
endif()

qt_add_executable(${APP_TARGET} WIN32 src/main.cpp resources/resources.qrc)
target_include_directories(${APP_TARGET} PRIVATE src)
# The .exe's icon, as Explorer, the Start menu and the installer show it (resources/brand/icon, see tools/icon).
if(WIN32)
    set(PE_APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/brand/icon/app.ico")
    configure_file(packaging/windows/app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)
    target_sources(${APP_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
endif()

# The GPU canvas needs Qt 6.7+ (QRhiWidget) and Qt Shader Tools. Without them the canvas is painted by Qt,
# which is enough for building and testing on older systems.
find_package(Qt6 QUIET COMPONENTS ShaderTools)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.7 AND TARGET Qt6::ShaderTools)
    target_sources(pe_ui PRIVATE src/render/GpuCanvasSurface.cpp)
    target_compile_definitions(pe_ui PRIVATE PE_HAS_RHI)
    target_link_libraries(pe_ui PUBLIC Qt6::GuiPrivate)
    qt_add_shaders(${APP_TARGET} "canvas_shaders"
        PREFIX "/shaders"
        BASE shaders
        FILES shaders/canvas.vert shaders/canvas.frag
    )
    message(STATUS "GPU canvas: Qt RHI")
else()
    message(STATUS "GPU canvas: off (needs Qt 6.7+ with Shader Tools); the canvas is painted by Qt")
endif()
target_link_libraries(${APP_TARGET} PRIVATE pe_ui)

# Movie layers (src/ui/MovieSource.cpp) play and pick frames through Qt Multimedia; without it, movies can't be imported.
find_package(Qt6 QUIET COMPONENTS Multimedia)
if(TARGET Qt6::Multimedia)
    target_sources(pe_ui PRIVATE src/ui/MovieSource.cpp src/ui/MovieTimeline.cpp)
    target_link_libraries(pe_ui PUBLIC Qt6::Multimedia)
    target_compile_definitions(pe_ui PUBLIC PE_HAS_MULTIMEDIA)
    message(STATUS "Movie layers: Qt Multimedia")
else()
    message(STATUS "Movie layers: off (install the Qt Multimedia module)")
endif()

if(WIN32)
    target_compile_definitions(pe_ui PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
endif()

# The launcher (docs/launcher.md): downloads ready-made builds of every channel and open pull request from GitHub,
# keeps several side by side and starts the one chosen. Its logic in a library the tests link too.
add_library(pe_launcher STATIC
    src/launcher/Catalog.cpp
    src/launcher/Library.cpp
    src/launcher/Installer.cpp
    src/launcher/LocalBuild.cpp
    src/launcher/LauncherWindow.cpp
)
target_include_directories(pe_launcher PUBLIC src)
target_link_libraries(pe_launcher PUBLIC pe_look Qt6::Widgets Qt6::Network Qt6::Concurrent)
target_compile_definitions(pe_launcher PUBLIC PE_APP_EXECUTABLE="${APP_TARGET}" PE_VERSION="${PE_APP_VERSION}")
set(LAUNCHER_TARGET ${APP_TARGET}Launcher)
qt_add_executable(${LAUNCHER_TARGET} WIN32 src/launcher/main.cpp resources/resources.qrc)
target_link_libraries(${LAUNCHER_TARGET} PRIVATE pe_launcher)
if(WIN32)
    target_sources(${LAUNCHER_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
endif()

foreach(target IN ITEMS pe_core pe_look pe_ui pe_automation pe_launcher ${MCP_TARGET} ${APP_TARGET} ${LAUNCHER_TARGET})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()

enable_testing()
foreach(test IN ITEMS DocumentTests FlattenTests LayerTests TransformTests BrushTests MaskTests SelectionTests EditTests ExportTests AdjustmentTests FilterTests CameraRawTests EffectTests ShapeTests TextTests RetouchTests PsdTests VectorTests SmartObjectTests)
    qt_add_executable(${test} tests/${test}.cpp)
    target_link_libraries(${test} PRIVATE pe_core Qt6::Test)
    if(MSVC)
        target_compile_options(${test} PRIVATE /utf-8)
    endif()
    target_compile_definitions(${test} PRIVATE PE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
    add_test(NAME ${test} COMMAND ${test})
endforeach()

# The models' plumbing, with stand-in models in tests/data.
qt_add_executable(ModelTests tests/ModelTests.cpp)
target_link_libraries(ModelTests PRIVATE pe_ui Qt6::Test)
target_compile_definitions(ModelTests PRIVATE PE_TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")
if(MSVC)
    target_compile_options(ModelTests PRIVATE /utf-8)
endif()
add_test(NAME ModelTests COMMAND ModelTests)

# The interface, driven with simulated mouse and keys on the offscreen platform.
qt_add_executable(InterfaceTests tests/InterfaceTests.cpp resources/resources.qrc)
target_link_libraries(InterfaceTests PRIVATE pe_ui Qt6::Test)
target_compile_definitions(InterfaceTests PRIVATE PE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data" PE_MCP_PATH="$<TARGET_FILE:${MCP_TARGET}>")
add_dependencies(InterfaceTests ${MCP_TARGET})
if(MSVC)
    target_compile_options(InterfaceTests PRIVATE /utf-8)
endif()
add_test(NAME InterfaceTests COMMAND InterfaceTests)

# The launcher: reading GitHub's releases, installing and removing versions, and its window, offscreen.
qt_add_executable(LauncherTests tests/LauncherTests.cpp resources/resources.qrc)
target_link_libraries(LauncherTests PRIVATE pe_launcher Qt6::Test)
if(MSVC)
    target_compile_options(LauncherTests PRIVATE /utf-8)
endif()
add_test(NAME LauncherTests COMMAND LauncherTests)
set_tests_properties(LauncherTests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The runtime beside each program that loads it, as the installer puts it beside the app.
if(PE_ONNXRUNTIME_RUNTIME AND WIN32)
    foreach(target IN ITEMS ${APP_TARGET} FilterTests ModelTests InterfaceTests)
        add_custom_command(TARGET ${target} POST_BUILD
                           COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PE_ONNXRUNTIME_RUNTIME}" "$<TARGET_FILE_DIR:${target}>")
    endforeach()
endif()
# Movies decode in software: CI machines have no video hardware, and hardware decoding offscreen can fail or crash.
set_tests_properties(InterfaceTests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FFMPEG_DECODING_HW_DEVICE_TYPES=none")
# The canvas again on a display scaled to 150%, as Windows often is: outlines must still land under the pointer.
add_test(NAME InterfaceTestsScaled COMMAND InterfaceTests selectionOutlinesFollowThePointer)
set_tests_properties(InterfaceTestsScaled PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FFMPEG_DECODING_HW_DEVICE_TYPES=none;QT_SCALE_FACTOR=1.5")
