# RaidouLauncher.exe: the window that starts the game (launcher.cpp). Plain Win32 + GDI+, nothing to install.
#   cmake -S launcher -B build/launcher -G "Visual Studio 18 2026" -A x64
#   cmake --build build/launcher --config Release -j 12
# After each build the exe is copied next to PLAY_RAIDOU.bat (the repo root), where it finds the game and keeps
# launcher.ini. An open launcher locks its exe: the copy then warns and the next build copies it.
# The icon, raidou.ico, is drawn by tools/make_launcher_icon.py (run it again after changing the emblem).
cmake_minimum_required(VERSION 3.21)
project(RaidouLauncher LANGUAGES CXX RC)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static CRT: one exe, no redistributable

add_executable(RaidouLauncher WIN32 launcher.cpp launcher.rc)
target_compile_features(RaidouLauncher PRIVATE cxx_std_17)
target_compile_definitions(RaidouLauncher PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
                           _WIN32_WINNT=0x0A00 WINVER=0x0A00)
if(MSVC)
    # /external: the Windows SDK's own headers (gdiplus.h) are not ours to fix.
    target_compile_options(RaidouLauncher PRIVATE /W4 /permissive- /utf-8 /external:anglebrackets /external:W0)
    # launcher.rc carries the manifest (DPI awareness, Common Controls 6); no second one from the linker.
    target_link_options(RaidouLauncher PRIVATE /MANIFEST:NO)
endif()
target_link_libraries(RaidouLauncher PRIVATE user32 gdi32 comctl32 comdlg32 shell32 ole32 uuid gdiplus dwmapi)

set(RAIDOU_LAUNCHER_DEST "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "Where the launcher is copied (next to PLAY_RAIDOU.bat)")
add_custom_command(TARGET RaidouLauncher POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DSRC=$<TARGET_FILE:RaidouLauncher>" "-DDST=${RAIDOU_LAUNCHER_DEST}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/copy_to_root.cmake"
    VERBATIM)
