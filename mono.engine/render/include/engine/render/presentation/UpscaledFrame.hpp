#pragma once

// What a choice of upscaler comes to on this machine: the method that draws it, the next best
// where a card cannot, and any frame made over to use it.
//
// @tier L12 · client

#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/upscale/Upscaler.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>

#include <optional>
#include <string>

namespace engine::render {
	class Renderer;

	// The method that draws an upscaler. `Default` has none and gives `None`.
	//
	// @since v0.28
	UpscaleMethod MethodOf(scene::Upscaler upscaler);

	// Options a renderer can draw.
	//
	// @since v0.28
	struct UpscaleAnswer {
		// At a size the upscaler takes.
		scene::UpscaleOptions Options;
		// Why another upscaler stands in for the one that was asked for, or empty.
		std::string Reason;
	};

	// The options as this renderer draws them: DLSS gives way to FSR 2, and every other
	// upscaler that cannot run to `Temporal` and then `None`.
	//
	// @since v0.28
	UpscaleAnswer UpscaleHere(const Renderer &renderer, const scene::UpscaleOptions &wanted);
}
