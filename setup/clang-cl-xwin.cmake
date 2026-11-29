# CMake toolchain: build with clang-cl + lld-link and a Microsoft CRT/SDK that xwin fetched on this PC
# (deps/xwin), without Visual Studio. setup/toolchain.py passes RAIDOU_LLVM_BIN and puts the SDK's include and
# library folders in the INCLUDE and LIB environment variables, which clang-cl and lld-link read the way
# cl.exe and link.exe do.
# Only a non-Windows host cross-compiles. On Windows, naming the system would make CMake treat the build as
# a cross build (custom commands that run tools built in the same tree then stop finding them).
if(NOT CMAKE_HOST_WIN32)
    set(CMAKE_SYSTEM_NAME Windows)
    set(CMAKE_SYSTEM_VERSION 10.0)
    set(CMAKE_SYSTEM_PROCESSOR AMD64)
endif()

# try_compile projects re-read this file without the -D values of the main configure
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES RAIDOU_LLVM_BIN RAIDOU_MSVC_COMPAT)
# Project-mode try_compile (CheckIPOSupported's LTO test, used by PS2Recomp's ReleaseMode.cmake) does not get the
# platform variables above: hand them on through the environment, which its child cmake inherits.
foreach(_raidou_var RAIDOU_LLVM_BIN RAIDOU_MSVC_COMPAT)
    if(${_raidou_var})
        set(ENV{${_raidou_var}} "${${_raidou_var}}")
    elseif(DEFINED ENV{${_raidou_var}})
        set(${_raidou_var} "$ENV{${_raidou_var}}")
    endif()
endforeach()
if(NOT RAIDOU_LLVM_BIN)
    message(FATAL_ERROR "RAIDOU_LLVM_BIN (the LLVM bin folder with clang-cl and lld-link) is not set; build with SETUP.bat")
endif()
if(CMAKE_HOST_WIN32)
    set(_raidou_exe ".exe")
else()
    set(_raidou_exe "")
endif()

set(CMAKE_C_COMPILER "${RAIDOU_LLVM_BIN}/clang-cl${_raidou_exe}")
set(CMAKE_CXX_COMPILER "${RAIDOU_LLVM_BIN}/clang-cl${_raidou_exe}")
set(CMAKE_LINKER "${RAIDOU_LLVM_BIN}/lld-link${_raidou_exe}")
set(CMAKE_AR "${RAIDOU_LLVM_BIN}/llvm-lib${_raidou_exe}")
set(CMAKE_RC_COMPILER "${RAIDOU_LLVM_BIN}/llvm-rc${_raidou_exe}")
set(CMAKE_MT "${RAIDOU_LLVM_BIN}/llvm-mt${_raidou_exe}")

# Without Visual Studio clang-cl cannot tell which MSVC to imitate: the CRT's (toolchain.py reads it from
# the folder name, 14.44 -> 19.44 = Visual Studio 2022 17.14).
if(NOT RAIDOU_MSVC_COMPAT)
    set(RAIDOU_MSVC_COMPAT 19.40)
endif()
string(APPEND CMAKE_C_FLAGS_INIT " --target=x86_64-pc-windows-msvc -fms-compatibility-version=${RAIDOU_MSVC_COMPAT}")
string(APPEND CMAKE_CXX_FLAGS_INIT " --target=x86_64-pc-windows-msvc -fms-compatibility-version=${RAIDOU_MSVC_COMPAT}")
# No manifest step: it needs llvm-mt built with libxml2, which some LLVM builds lack. The game and the tools need
# none; RaidouLauncher.exe carries its manifest (DPI awareness, Common Controls 6) in launcher.rc.
string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " /manifest:no")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
