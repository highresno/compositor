cmake_minimum_required(VERSION 3.24)

# The project's working name. The name users see lives in resources/brand/brand.json, not here.
project(compositor VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Svg Test)

# The document model and file format: no interface code, so it can be tested on its own.
add_library(pe_core STATIC
    src/document/BlendMode.cpp
    src/document/Document.cpp
    src/document/History.cpp
    src/document/ProjectStore.cpp
    src/document/EditorSession.cpp
)
target_include_directories(pe_core PUBLIC src)
target_link_libraries(pe_core PUBLIC Qt6::Core Qt6::Gui)

# Generic internal name: nothing in the code depends on the product name.
set(APP_TARGET PhotoEditor)

set(SOURCES
    src/main.cpp
    src/app/Brand.cpp
    src/theme/Tokens.cpp
    src/theme/Theme.cpp
    src/icons/IconProvider.cpp
    src/icons/SvgIconProvider.cpp
    src/ui/MainWindow.cpp
    src/ui/ToolRail.cpp
    src/ui/ToolHeaderBar.cpp
    src/ui/LayersPanel.cpp
    src/ui/StatusBar.cpp
    src/ui/Tools.cpp
    src/render/CanvasView.cpp
)

if(WIN32)
    list(APPEND SOURCES src/render/D3D12Renderer.cpp)
else()
    # Lets the shell build and run on other systems for quick checks; the canvas is painted by Qt there.
    list(APPEND SOURCES src/render/SoftwareRenderer.cpp)
endif()

qt_add_executable(${APP_TARGET} WIN32 ${SOURCES} resources/resources.qrc)
target_include_directories(${APP_TARGET} PRIVATE src)
target_link_libraries(${APP_TARGET} PRIVATE pe_core Qt6::Widgets Qt6::Svg)

if(WIN32)
    target_link_libraries(${APP_TARGET} PRIVATE d3d12 dxgi)
    target_compile_definitions(${APP_TARGET} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
endif()

foreach(target IN ITEMS pe_core ${APP_TARGET})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()

enable_testing()
qt_add_executable(DocumentTests tests/DocumentTests.cpp)
target_link_libraries(DocumentTests PRIVATE pe_core Qt6::Test)
if(MSVC)
    target_compile_options(DocumentTests PRIVATE /utf-8)
endif()
add_test(NAME DocumentTests COMMAND DocumentTests)
