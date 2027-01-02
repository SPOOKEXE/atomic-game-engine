# mono.installer - the checkbox installer. A library plus a thin executable.
#
# Like `mono.launcher`, this is a window over a small, headless-testable
# core: it links none of the programs it installs, and it decides nothing
# about them. It fetches a GitHub release through `Engine::net::fetch`,
# verifies each component archive against its published SHA-256, extracts
# it safely, and records what landed in `<root>/.atomic-install.json`.
#
# **It ships as one file, so it links neither `Engine::render` nor
# `Engine::ui`.** Those two bring the engine's shaders, six typefaces and the
# shared SDL library with them, and the installer is what somebody downloads
# before they have any of that. It draws through Dear ImGui's own SDL GPU
# backend, whose shaders are compiled into it, over a statically linked SDL,
# with its one typeface embedded below.
#
# `client` tier and `MONO_BUILD_CLIENT` only, because SDL and Dear ImGui are
# configured under that option and nowhere else.

mono_add_library(installer
	TIER client
	NAMESPACE Mono
	DEPS
		Engine::core
		Engine::net
		Engine::parallel

	# The window, SHA-256 verification of downloaded archives, zip reading and
	# raw deflate for `.tar.gz` extraction, and GitHub release / manifest JSON.
	# All private: no installer header names a vendor type.
	VENDOR Vendor::imgui Vendor::cryptopp Vendor::miniz Vendor::json
)

set(installer_font "${CMAKE_SOURCE_DIR}/mono.vendor/fonts/Inter.ttf")
set(installer_font_source "${CMAKE_CURRENT_BINARY_DIR}/EmbeddedFont.cpp")
add_custom_command(
	OUTPUT "${installer_font_source}"
	COMMAND "${CMAKE_COMMAND}"
		"-DINPUT=${installer_font}"
		"-DOUTPUT=${installer_font_source}"
		"-DHEADER=installer/EmbeddedFont.hpp"
		"-DNAMESPACE=installer"
		"-DSYMBOL=INTERFACE_FONT"
		-P "${CMAKE_SOURCE_DIR}/mono.build/EmbedFile.cmake"
	DEPENDS "${installer_font}" "${CMAKE_SOURCE_DIR}/mono.build/EmbedFile.cmake"
	COMMENT "Embedding the installer's typeface"
	VERBATIM
)
if(TARGET installer_lib)
	target_sources(installer_lib PRIVATE "${installer_font_source}")
	if(WIN32)
		# Shell links, for desktop shortcuts.
		target_link_libraries(installer_lib PRIVATE ole32 shell32 uuid)
	endif()
endif()

mono_add_program(installer
	STANDALONE
	TIER client
	SOURCE app/main.cpp
	NO_STAGED_ICON
	DEPS
		Mono::installer
		Engine::core
)

# Vendored code keeps the build type's full `-g`, which is most of the size of
# the program. The packager strips it, but this program is also handed around
# straight from the build tree. Function names stay, so a backtrace still reads.
if(MONO_OPTIMISE AND MONO_DEBUG_INFO STREQUAL "line-tables" AND NOT MSVC AND NOT APPLE)
	target_link_options(installer PRIVATE -Wl,--strip-debug)
endif()
