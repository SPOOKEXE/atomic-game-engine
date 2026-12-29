#pragma once

// What a choice of upscaler comes to on this machine: the method that draws it, the next best
// where a card cannot, and any frame made over to use it.
//
// @tier L12 · client

#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/upscale/Upscaler.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace engine::render {
	class Renderer;

	// The size a picture is built up to for an output of this size. The output's shape is kept,
	// and no side is more than eight times the output's or longer than an image may be.
	//
	// @param lines The lines asked for, or 0 for the output's own.
	// @since v0.28
	struct UpscaledSize {
		uint32_t Width = 0, Height = 0;

		bool operator==(const UpscaledSize &) const = default;
	};
	UpscaledSize UpscaledSizeOf(uint32_t outputWidth, uint32_t outputHeight, uint32_t lines);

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

	// A frame made over to be upscaled as the options say. One with an `upscale` node, its own
	// or a subgraph's, has that one set. Any other gets one where its light is finished and its
	// lens effects and tone map begin, with the motion it needs. No upscaler at the output's own
	// size leaves such a frame as it is.
	//
	// @param document The frame. Not a subgraph.
	// @param options  At a size the upscaler takes, as `UpscaleHere` gives them.
	// @param why      Set to the reason when nothing is returned.
	// @param library  The set the frame belongs to. May be null.
	// @since v0.28
	std::optional<graph::PipelineDocument> UpscaledDocument(
		const graph::PipelineDocument &document,
		const scene::UpscaleOptions &options,
		std::string &why,
		const graph::PipelineSet *library = nullptr
	);
}
