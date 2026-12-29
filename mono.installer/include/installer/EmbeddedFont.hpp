#pragma once

// The typeface the window draws with, compiled into the program so that the
// installer is one file. Generated from `mono.vendor/fonts/Inter.ttf` by
// `mono.build/EmbedFile.cmake`.
//
// @tier L13 · client
// @since v0.29

#include <cstddef>

namespace installer {
	// The bytes of the .ttf file.
	extern const unsigned char INTERFACE_FONT[];

	// How many bytes there are.
	extern const std::size_t INTERFACE_FONT_SIZE;
}
