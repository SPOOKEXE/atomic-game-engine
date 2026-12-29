#pragma once

// arch-waiver public-header: forward client API. Studio offers the same choices as the menu.

// What a settings screen offers for upscaling: the upscalers with why this machine cannot run
// one, the sizes each one takes and what they come to in pixels.
//
// @tier L13 · client

#include <engine/scene/environment/UpscaleOptions.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::render {
	class Renderer;
}

namespace client {

	// One upscaler of a list.
	struct UpscalerChoice {
		engine::scene::Upscaler Method = engine::scene::Upscaler::Default;

		// Why this machine cannot run it, or empty when it can.
		std::string Refusal;
	};

	// Every upscaler, in the order of the settings.
	//
	// @param renderer The renderer that would run them.
	std::vector<UpscalerChoice> UpscalerChoicesOf(const engine::render::Renderer &renderer);

	// The next upscaler of a list this machine can run, after the last the first again.
	engine::scene::Upscaler
	NextUpscaler(engine::scene::Upscaler from, std::span<const UpscalerChoice> choices);

	// The next smaller size the chosen upscaler takes, after the smallest the largest again.
	float NextRenderScale(const engine::scene::UpscaleOptions &options);

	// The next target, after the last the window again.
	int32_t NextUpscaleTarget(int32_t lines);

	// Width and height in pixels.
	struct PixelSize {
		uint32_t Width = 0;
		uint32_t Height = 0;

		bool operator==(const PixelSize &) const = default;
	};

	// What a picture is built up to in a window of this size.
	PixelSize UpscaleTargetSize(int32_t lines, PixelSize window);

	// What is drawn before that.
	//
	// @param scale 0 for the usual size of `upscaler`.
	PixelSize RenderSize(engine::scene::Upscaler upscaler, float scale, int32_t lines, PixelSize window);

	// A drawn size as `1707 x 960 (67%)`, or the percentage alone while no window is known.
	std::string
	RenderSizeText(engine::scene::Upscaler upscaler, float scale, int32_t lines, PixelSize window);

	// A target as `window 1920 x 1080` or `2560 x 1440`.
	std::string TargetSizeText(int32_t lines, PixelSize window);
}
