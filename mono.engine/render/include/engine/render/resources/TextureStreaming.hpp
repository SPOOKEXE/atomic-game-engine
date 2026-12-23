#pragma once

// View-driven mip residency (R06) on a renderer.
//
// Each frame every view, mirrors and portals included, asks for the detail its
// drawn textures need: from how far they are, how densely the mesh lays them and
// where the camera is heading. The table keeps the resident levels inside a byte
// budget and an upload limit per frame.
//
//     render::SetTextureStreaming(renderer, 256 << 20, 8 << 20);
//     render::PrewarmTexture(renderer, core::Name("street.0"), 0, 30);
//     const auto state = render::TextureStreaming(renderer, core::Name("street.0"));
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::render {

	class Renderer;

	// Turns streaming on with a byte budget; see `TextureTable::SetStreaming`.
	void
	SetTextureStreaming(Renderer &renderer, size_t budget, size_t uploadPerFrame, uint32_t baseSide = 256);
	// How many places along a surface seen at a low angle a material reads; see
	// `TextureTable::SetAnisotropy`.
	void SetTextureAnisotropy(Renderer &renderer, uint32_t places);
	// Holds a texture at `level` for `frames` frames, ahead of a teleport.
	void PrewarmTexture(
		Renderer &renderer, const core::Name &name, uint32_t level, uint32_t frames, core::Name owner = {}
	);
	// A streamed texture's requested and resident levels.
	TextureTable::StreamState
	TextureStreaming(const Renderer &renderer, const core::Name &name, core::Name owner = {});
	// What the whole table asks for and holds.
	TextureTable::StreamTotals TextureStreamingTotals(const Renderer &renderer);
	// Device bytes of every content texture.
	size_t TextureBytes(const Renderer &renderer);
}
