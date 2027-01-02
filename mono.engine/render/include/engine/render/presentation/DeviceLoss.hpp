#pragma once

// Whether a renderer can still draw.
// @tier L12 · client

#include <string_view>

namespace engine::render {
	class Renderer;

	// Why this renderer can never draw again, in the driver's words, or empty while it
	// can. A frame the device refused is only lost: the next one tries again. A lost
	// device refuses all of them, so a program that sees a reason here keeps the
	// person's work and ends.
	//
	// @param renderer The renderer to ask. The text is valid as long as it lives.
	// @return The reason, or empty.
	std::string_view DeviceLossOf(const Renderer &renderer);
}
