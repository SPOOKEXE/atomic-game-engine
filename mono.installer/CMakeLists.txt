# mono.installer - the checkbox installer. A library plus a thin executable.
#
# Like `mono.launcher`, this is a window over a small, headless-testable
# core: it links none of the programs it installs, and it decides nothing
# about them. It fetches a GitHub release through `Engine::net::fetch`,
# verifies each component archive against its published SHA-256, extracts
# it safely, and records what landed in `<root>/.atomic-install.json`.
#
# `client` tier and `MONO_BUILD_CLIENT` only, for the launcher's reason:
# it links a renderer and Dear ImGui, and under the `server` preset there
# is no graphics stack to link. The portable AppImage is built by
# `scripts/package-appimage.sh` like the other windowed programs.

mono_add_library(installer
	TIER client
	NAMESPACE Mono
	DEPS
		Engine::core
		Engine::net
		Engine::parallel
		Engine::render
		Engine::ui

	# SHA-256 verification of downloaded archives, zip reading and raw
	# deflate for `.tar.gz` extraction, and GitHub release / manifest JSON.
	# All private: no installer header names a vendor type.
	VENDOR SDL3::SDL3 Vendor::cryptopp Vendor::miniz Vendor::json
)

mono_add_program(installer
	TIER client
	SOURCE app/main.cpp
	DEPS
		Mono::installer
		Engine::core
)
