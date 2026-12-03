cmake_minimum_required(VERSION 3.24)

# The project's working name. The name users see lives in resources/brand/brand.json, not here.
project(compositor VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Svg Test)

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
    src/document/SelectionActions.cpp
    src/document/EditActions.cpp
    src/document/CanvasActions.cpp
    src/document/CropMath.cpp
    src/document/Guides.cpp
    src/document/LayerAlign.cpp
    src/document/Distort.cpp
    src/document/LayerDistances.cpp
    src/document/ImageExport.cpp
    src/document/Adjustments.cpp
    src/document/Filters.cpp
    src/document/LensEffects.cpp
    src/document/LightEffects.cpp
    src/document/AdjustmentJson.cpp
    src/document/AdjustmentActions.cpp
    src/document/Viewport.cpp
)
target_include_directories(pe_core PUBLIC src)
find_package(Threads REQUIRED)
target_link_libraries(pe_pixels PUBLIC Threads::Threads)
target_link_libraries(pe_core PUBLIC Qt6::Core Qt6::Gui Threads::Threads pe_pixels)

# Generic internal name: nothing in the code depends on the product name.
set(APP_TARGET PhotoEditor)

# Everything but main(): the window and its widgets, in a library the interface tests link too.
set(UI_SOURCES
    src/app/Brand.cpp
    src/theme/Tokens.cpp
    src/theme/Theme.cpp
    src/icons/IconProvider.cpp
    src/icons/SvgIconProvider.cpp
    src/ui/MainWindow.cpp
    src/ui/ToolRail.cpp
    src/ui/ToolHeaderBar.cpp
    src/ui/Controls.cpp
    src/ui/ColorPalette.cpp
    src/ui/CommandPalette.cpp
    src/ui/ImageDialogs.cpp
    src/ui/LayersPanel.cpp
    src/ui/LayerList.cpp
    src/ui/StatusBar.cpp
    src/ui/Tools.cpp
    src/ui/NewCanvasPanel.cpp
    src/ui/ProjectTabs.cpp
    src/ui/ExportDialog.cpp
    src/ui/AdjustmentControls.cpp
    src/ui/AdjustmentPanel.cpp
    src/render/CanvasView.cpp
    src/render/CanvasRulers.cpp
    src/render/Navigator.cpp
)

add_library(pe_ui STATIC ${UI_SOURCES})
target_include_directories(pe_ui PUBLIC src)
target_link_libraries(pe_ui PUBLIC pe_core Qt6::Widgets Qt6::Svg)

qt_add_executable(${APP_TARGET} WIN32 src/main.cpp resources/resources.qrc)
target_include_directories(${APP_TARGET} PRIVATE src)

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

if(WIN32)
    target_compile_definitions(pe_ui PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
endif()

foreach(target IN ITEMS pe_core pe_ui ${APP_TARGET})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()

enable_testing()
foreach(test IN ITEMS DocumentTests FlattenTests LayerTests TransformTests BrushTests MaskTests SelectionTests EditTests ExportTests AdjustmentTests FilterTests)
    qt_add_executable(${test} tests/${test}.cpp)
    target_link_libraries(${test} PRIVATE pe_core Qt6::Test)
    if(MSVC)
        target_compile_options(${test} PRIVATE /utf-8)
    endif()
    add_test(NAME ${test} COMMAND ${test})
endforeach()

# The interface, driven with simulated mouse and keys on the offscreen platform.
qt_add_executable(InterfaceTests tests/InterfaceTests.cpp resources/resources.qrc)
target_link_libraries(InterfaceTests PRIVATE pe_ui Qt6::Test)
if(MSVC)
    target_compile_options(InterfaceTests PRIVATE /utf-8)
endif()
add_test(NAME InterfaceTests COMMAND InterfaceTests)
set_tests_properties(InterfaceTests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
