#pragma once

// A `.flipbook` source: how the picture beside it is cut into frames.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace assetc {

	// What `<picture>.flipbook` says about `<picture>.png`, or about any other
	// still picture of that name. Zero is "not said".
	struct FlipbookSource {
		// Cells along each side of the sheet: 1, 2, 4, 8 or 16.
		uint8_t Side = 0;
		// How many of the cells hold a frame.
		uint16_t Frames = 0;
		// Frames a second. Alone it only sets the speed of a picture that
		// already moves, such as a GIF.
		float Fps = 0.0f;
	};

	// Reads `side`, `frames` and `fps`, one `key = value` line at a time. `#` to
	// the end of the line is a comment.
	//
	// @param out     Left alone on failure.
	// @param failure Names the line that cannot be read.
	bool ReadFlipbookSource(std::span<const std::byte> bytes, FlipbookSource &out, std::string &failure);
}
