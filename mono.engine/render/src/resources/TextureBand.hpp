#pragma once

// Banded texture uploads on a renderer.
//
// Uploads a large texture a band of rows at a time, so one frame never pays
// for the whole image. Call again with the same image until it is `Added`.
//
//     while (render::AddTextureBand(renderer, name, image, 1 << 20) == render::TextureBandStatus::Partial)
//         ...next frame...
//
// @tier L12 · client

#include <engine/core/ChannelLayout.hpp>
#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::assets {
	struct TextureData;
}

namespace engine::render {

	class Renderer;
	enum class TextureBandStatus : uint8_t;

	// `AddTexture` spread over calls; see `TextureTable::AddBand`.
	TextureBandStatus AddTextureBand(
		Renderer &renderer,
		const core::Name &name,
		const assets::TextureData &image,
		size_t bandBytes,
		core::Name owner = {},
		const core::ChannelLayout &layout = {}
	);
}
