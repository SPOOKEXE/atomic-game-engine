# Cross-compiling device-free targets to static aarch64 Linux with zig, so the
# NEON branches can run under qemu-aarch64 on an x86_64 machine.
#
# `just weather-neon` fetches zig and passes this file. It covers shared-tier
# libraries and their tests; no program is shipped from here and no graphics
# target configures.
#
#   cmake --preset server -B <dir> --toolchain mono.build/Toolchain-zig-aarch64.cmake -DMONO_ZIG=<path to zig>

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(MONO_ZIG "" CACHE FILEPATH "The zig program that provides the C and C++ compilers")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MONO_ZIG)
if(NOT MONO_ZIG)
	message(FATAL_ERROR "Set MONO_ZIG to a zig program. `just weather-neon` does.")
endif()

# Subcommands of one program, which CMake takes as a compiler plus fixed arguments.
set(CMAKE_C_COMPILER   "${MONO_ZIG}" cc -target aarch64-linux-musl)
set(CMAKE_CXX_COMPILER "${MONO_ZIG}" c++ -target aarch64-linux-musl)

# Archive tools hold one program name each, so the rules spell the subcommand.
set(CMAKE_AR     "${MONO_ZIG}" CACHE FILEPATH "Archiver" FORCE)
set(CMAKE_RANLIB "${MONO_ZIG}" CACHE FILEPATH "Archive indexer" FORCE)
foreach(language IN ITEMS C CXX)
	set(CMAKE_${language}_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <OBJECTS>")
	set(CMAKE_${language}_ARCHIVE_APPEND "<CMAKE_AR> ar q <TARGET> <OBJECTS>")
	set(CMAKE_${language}_ARCHIVE_FINISH "<CMAKE_RANLIB> ranlib <TARGET>")
endforeach()

# The host's headers and libraries are for another architecture.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

find_program(MONO_QEMU_AARCH64 NAMES qemu-aarch64 qemu-aarch64-static
	DOC "Runs the aarch64 build-time tools and tests")
set(CMAKE_CROSSCOMPILING_EMULATOR "${MONO_QEMU_AARCH64}")
