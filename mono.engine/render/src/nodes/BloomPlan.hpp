#pragma once

// How the `bloom` node reaches the spread it is asked for: how small an image it blurs
// in, and how wide the blur is there.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace engine::render {

	struct BloomPlan {
		// Times the picture is halved, at least once.
		uint32_t Halvings = 1;
		// The blur's standard deviation, in pixels of the smallest image.
		float Deviation = 0.0f;
	};

	// `BloomEffect::Radius` in terms of light: its variance along each axis is 0.6 of the
	// radius squared, which is what nine taps a radius apart had. Halving and enlarging
	// spread the light as well, so the blur only adds what they leave. Below a radius of
	// about two pixels they alone are wider, and the spread stays at theirs.
	//
	// @param width The picture's size, which cannot be halved below one pixel.
	inline BloomPlan PlanBloom(float radius, uint32_t width, uint32_t height) {
		constexpr uint32_t MOST_HALVINGS = 10;
		// What the taps of the shader's blur still hold.
		constexpr float WIDEST = 3.5f;
		BloomPlan plan;
		// The blur stays at least a pixel wide, so the small image's own pixels never show.
		while (plan.Halvings < MOST_HALVINGS && radius >= 1.63f * float(2u << plan.Halvings) &&
			   (std::max(width, height) >> (plan.Halvings + 1)) > 0)
			++plan.Halvings;
		const float scale = float(1u << plan.Halvings), area = scale * scale;
		const float left = (0.6f * radius * radius - 0.25f * (area - 1.0f)) / area - 1.0f / 3.0f;
		plan.Deviation = std::min(std::sqrt(std::max(left, 0.0f)), WIDEST);
		return plan;
	}
}
