cmake_minimum_required(VERSION 3.20)
project(LiteDock VERSION 1.1.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(LiteDock WIN32
    src/main.cpp
    src/utils/Win32Helpers.cpp
    src/utils/Logger.cpp
    src/app/ConfigManager.cpp
    src/app/DockController.cpp
    src/system/MonitorManager.cpp
    src/system/HotkeyManager.cpp
    src/system/TaskbarController.cpp
    src/core/IconCache.cpp
    src/core/Launcher.cpp
    src/core/WindowTracker.cpp
    src/core/EdgeHideManager.cpp
    src/ui/AnimationEngine.cpp
    src/ui/DockRenderer.cpp
    src/ui/ContextMenu.cpp
    src/ui/DockWindow.cpp
    src/ui/WindowPreviewPopup.cpp
    src/ui/SettingsWindow.cpp
    assets/app.rc
)

target_include_directories(LiteDock PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(LiteDock PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    # Statically link VC++ runtime (/MT) so LiteDock.exe runs standalone on any Windows 11 PC without redistributables
    set_property(TARGET LiteDock PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    target_compile_options(LiteDock PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
        $<$<CONFIG:Release>:/O2 /GL>
    )
    target_link_options(LiteDock PRIVATE
        /MANIFEST:NO
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    )
endif()

target_link_libraries(LiteDock PRIVATE
    d2d1
    dwrite
    dwmapi
    windowscodecs
    shell32
    ole32
    oleaut32
    uuid
    shlwapi
    comctl32
    comdlg32
    user32
    gdi32
    advapi32
    psapi
    taskschd
)
