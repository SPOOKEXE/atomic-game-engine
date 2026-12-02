#pragma once

// Bake shaders on a renderer: the UV-space draw of a `bake/` surface.
//
// A view's `SurfaceBake`s render through the variant registered here.
//
//     render::AddBakeShader(renderer, core::Name("bake/grass"), assembly.BakeSpirV);
//
// @tier L12 · client

#include <engine/core/Name.hpp>

#include <cstdint>
#include <span>

namespace engine::render {

	class Renderer;

	// Builds the UV-space draw of a `bake/` surface from its
	// `ShaderAssembly::Bake` words, for the `SurfaceBake`s a view carries.
	bool AddBakeShader(
		Renderer &renderer, const core::Name &name, std::span<const uint32_t> spirv, core::Name owner = {}
	);
}
