#pragma once

// A material graph's shaders, compiled ahead and written as one `.ashader`.
//
// A bake holds the keyword sets some `Material` turns on and nothing else. Each
// program is filed under the text it was compiled from, so `ShaderLibrary` can
// tell a program that still stands from one an edit or a newer engine replaced.
//
// @tier L12 · client

#include <engine/assets/Shader.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	// The `ShaderData::ShaderAbi` of a bake.
	inline constexpr std::string_view BAKED_SURFACE_ABI = "atomic.baked-surface.v1";

	// What one world may have installed.
	inline constexpr size_t MAXIMUM_BAKED_PROGRAMS = 1024;
	inline constexpr size_t MAXIMUM_BAKED_BYTES = 64 * 1024 * 1024;

	// One validated program of a bake.
	struct BakedProgram {
		// What the container files it under, which its entry point agrees with.
		ShaderStage Stage = ShaderStage::Fragment;
		std::vector<uint32_t> SpirV;
		// Reflected as it was validated, away from the frame that takes it.
		ShaderCapabilities Capabilities = {};
	};

	// Programs by the key of the text each was compiled from. The key is the bake's own
	// word, so a caller also checks that the stage is the one it wants.
	using BakedPrograms = std::unordered_map<std::string, BakedProgram>;

	// What `BakeMaterialGraph` made of one graph, or why it made nothing.
	struct ShaderBake {
		assets::ShaderData Data;
		// The surfaces baked: one per keyword set in use, and one per layer stack
		// drawn over the graph.
		size_t Surfaces = 0;
		// Every keyword set the graph could be asked for.
		size_t Declared = 1;
		// Why nothing was baked, or empty.
		std::string Error;
	};

	// Compiles what `graph` is drawn with in this world. A graph no Material names
	// bakes its shader with no keywords. A graph whose newest text does not compile
	// is refused, so a bake is never of an older text than the document it is of.
	ShaderBake BakeMaterialGraph(ecs::Store &store, ecs::Entity graph, ShaderCompiler &compiler);

	// The programs of a bake, or why it is not one. Every program is validated, so one
	// this fills in may be given to a driver.
	std::optional<std::string> ReadBakedPrograms(const assets::ShaderData &data, BakedPrograms &out);
}
