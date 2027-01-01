# Compiling the engine with Microsoft's own compiler on Linux, under wine.
#
#   cmake --preset windows-msvc
#   cmake --build --preset windows-msvc --target client studio server cdn launcher installer -- -k 0
#
# It answers in minutes what the Windows job on GitHub answers in an hour:
# whether MSVC takes the code. MinGW does not tell, because it is GCC and has
# GCC's library. Releases still come from the workflow.
#
# --- What it needs --------------------------------------------------------
#
# wine, a native `glslc` from the `release` preset as `windows-cross` does, and
# the compiler unpacked by https://github.com/mstorsjo/msvc-wine, which asks for
# Microsoft's licence. Take the version the workflow has:
#
#   ./vsdownload.py --major 17 --msvc-version 14.44 --architecture x64 --dest ~/.cache/msvc/opt
#   ./install.sh ~/.cache/msvc/opt
#   rustup target add x86_64-pc-windows-msvc
#
# `MONO_MSVC_ROOT` names another folder, as a cache entry or in the environment.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if(NOT MONO_MSVC_ROOT)
	set(MONO_MSVC_ROOT "$ENV{MONO_MSVC_ROOT}")
endif()
if(NOT MONO_MSVC_ROOT)
	set(MONO_MSVC_ROOT "$ENV{HOME}/.cache/msvc/opt")
endif()
set(MONO_MSVC_ROOT "${MONO_MSVC_ROOT}" CACHE PATH "Folder with the compiler that msvc-wine unpacked")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MONO_MSVC_ROOT)

# Scripts that start each tool under wine with INCLUDE and LIB set.
set(tools "${MONO_MSVC_ROOT}/bin/x64")
if(NOT EXISTS "${tools}/cl")
	message(FATAL_ERROR "No MSVC in ${MONO_MSVC_ROOT}. The head of mono.build/Toolchain-msvc-wine.cmake says how to get it.")
endif()
set(CMAKE_C_COMPILER "${tools}/cl")
set(CMAKE_CXX_COMPILER "${tools}/cl")
set(CMAKE_RC_COMPILER "${tools}/rc")
set(CMAKE_MT "${tools}/mt")
set(CMAKE_LINKER "${tools}/link")
set(CMAKE_AR "${tools}/lib")
set(CMAKE_ASM_MASM_COMPILER "${tools}/ml64")
set(MONO_ACCESSKIT_RUST_TARGET x86_64-pc-windows-msvc CACHE STRING
	"Rust target triple for AccessKit C")

# No debug information, here and in the preset: a .pdb goes through a server process
# that needs more than wine alone.
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)

# Programs of this machine, libraries and headers of the other one alone.
set(CMAKE_FIND_ROOT_PATH "${MONO_MSVC_ROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# For `shadercross`, `assetc` and the other tools the build makes and runs.
find_program(MONO_WINE wine REQUIRED
	DOC "Runs the Windows build-time tools during a cross build")
set(CMAKE_CROSSCOMPILING_EMULATOR "${MONO_WINE}")
