#pragma once

// Image graph source bindings and the per-evaluation statistics the renderer reports.

#include <engine/assets/Texture.hpp>
#include <engine/core/ChannelLayout.hpp>
#include <engine/core/Name.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/render/ImageGraphStatistics.hpp>

#include <cstdint>
#include <string>

namespace engine::render {
	// Exact resident source for one authored relative path. No owner fallback occurs.
	struct ImageGraphSourceBinding {
		// Authored source path, matched together with Interpretation.
		std::string Path;
		// Ordinary resident texture name and its exact residency namespace.
		core::Name Texture;

		// Content namespace used to resolve this exact resident texture.
		core::Name Owner;
		// Colour imports encoded colour; Data preserves normalized numeric channels.
		imagegraph::SourceInterpretation Interpretation = imagegraph::SourceInterpretation::Colour;
		// The texture's name identifies its pixels, so it need only be resident while an
		// evaluation reads it. Width, Height and Format describe it while it is not;
		// `ImageGraphNeededSource` says when to provide it.
		bool ContentAddressed = false;
		// Declared extent of a content-addressed texture.
		uint32_t Width = 0, Height = 0;
		// Declared format of a content-addressed texture.
		assets::TextureFormat Format = assets::TextureFormat::RGBA8;
		// Channels a content-addressed texture is known to repeat.
		core::ChannelLayout Layout{};
	};

	// Accepted GPU update, unchanged resident output, last-good output retained, or work
	// spread over later calls: call again each frame until it settles.
	enum class ImageGraphEvaluation : uint8_t { Updated, Reused, Refused, Pending };

}
