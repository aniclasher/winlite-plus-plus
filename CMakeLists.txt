cmake_minimum_required(VERSION 3.20)
project(winlite-pp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build type default
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(WINLITE_UIACCESS "Embed uiAccess=true manifest (requires Authenticode signing + Program Files install)" OFF)

# Compile src/app.rc via windres from src/ so paths containing spaces never break cc1.exe
set(APP_RC_OBJ ${CMAKE_CURRENT_BINARY_DIR}/app.rc.obj)
set(APP_RC_FLAGS "")
if(WINLITE_UIACCESS)
    set(APP_RC_FLAGS -DWINLITE_UIACCESS)
endif()
find_program(WINDRES_EXECUTABLE windres REQUIRED)
add_custom_command(
    OUTPUT ${APP_RC_OBJ}
    COMMAND ${WINDRES_EXECUTABLE} ${APP_RC_FLAGS} -O coff app.rc -o ${APP_RC_OBJ}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/app.rc
            ${CMAKE_CURRENT_SOURCE_DIR}/src/app.manifest
            ${CMAKE_CURRENT_SOURCE_DIR}/src/app.uiaccess.manifest
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/src
    COMMENT "Compiling app.rc manifest and version resource"
    VERBATIM
)

# Companion Open-Shell / ExplorerPatcher-style taskbar suppression hook DLL
add_library(winlite-pp-hook SHARED
    src/hook/taskbar_hook.cpp
)
set_target_properties(winlite-pp-hook PROPERTIES
    PREFIX ""
    OUTPUT_NAME "winlite-pp-hook"
)
target_compile_definitions(winlite-pp-hook PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
)
if(MINGW OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(winlite-pp-hook PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
        -ffunction-sections
        -fdata-sections
        $<$<CONFIG:Release>:-O2>
    )
    target_link_options(winlite-pp-hook PRIVATE
        -static-libgcc
        -static-libstdc++
        -Wl,--gc-sections
        -Wl,--kill-at
        $<$<CONFIG:Release>:-s>
    )
endif()
target_link_libraries(winlite-pp-hook PRIVATE
    user32
    comctl32
    kernel32
    ole32
)

add_executable(winlite-pp WIN32
    # Entry point & Win32 manifest (coordinator / integration)
    src/main.cpp
    ${APP_RC_OBJ}

    # Core engine [worker: core-engine]
    src/core/config.cpp
    src/core/theme.cpp
    src/core/anim.cpp
    src/core/geometry.cpp
    src/core/draw_surface.cpp

    # Windows platform services [worker: win-services]
    src/platform/audio.cpp
    src/platform/workspaces.cpp
    src/platform/wm.cpp
    src/platform/sysinfo.cpp
    src/platform/apps.cpp
    src/platform/power.cpp
    src/platform/media.cpp
    src/platform/notifications.cpp
    src/platform/tray.cpp

    # Bar & primary drawers [worker: bar-and-drawers-left]
    src/modules/bar.cpp
    src/modules/dashboard.cpp
    src/modules/launcher.cpp

    # Overlays & controls [worker: overlays-and-controls]
    src/overlays/controlcenter.cpp
    src/overlays/session.cpp
    src/overlays/osd.cpp
    src/overlays/toasts.cpp
    src/overlays/alttab.cpp
    src/overlays/dock.cpp
    src/overlays/notifications.cpp
    src/overlays/tray_popup.cpp
)

target_include_directories(winlite-pp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(winlite-pp PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
)

if(WINLITE_UIACCESS)
    target_compile_definitions(winlite-pp PRIVATE WINLITE_UIACCESS)
endif()

if(MINGW OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(winlite-pp PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
        -Wno-missing-field-initializers
        -ffunction-sections
        -fdata-sections
        $<$<CONFIG:Release>:-O2>
    )
    target_link_options(winlite-pp PRIVATE
        -municode
        -static-libgcc
        -static-libstdc++
        -mwindows
        -Wl,--gc-sections
        $<$<CONFIG:Release>:-s>
    )
endif()

target_link_libraries(winlite-pp PRIVATE
    d2d1
    dwrite
    dcomp
    d3d11
    dxgi
    dwmapi
    windowscodecs
    ole32
    oleaut32
    uuid
    shell32
    shlwapi
    powrprof
    wlanapi
    winmm
    dxva2
    wtsapi32
    propsys
    runtimeobject
    gdi32
    user32
    advapi32
    winhttp
    comctl32
    iphlpapi
    ws2_32
)
