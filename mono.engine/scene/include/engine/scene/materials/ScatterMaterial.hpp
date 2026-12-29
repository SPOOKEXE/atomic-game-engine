#pragma once

// A `Material` whose shader grows a stack of biomes, read as one thing: what
// `ScatterService` answers from and Studio's Biome Editor edits.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/ScatterStyle.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The shader that draws a stack and nothing else.
	inline constexpr const char *SCATTER_SHADER = "engine.Scatter";

	// A stack and the numbers of `engine.Scatter` that go with it.
	struct ScatterMaterial {
		ScatterStyle Style;
		// Metres the shares of the stack are of, and how tall its tallest piece is in them.
		float Size = 1.0f;
		float Height = 0.25f;
		float Wind = 0.3f;
		// Whether the biomes are laid over the world and not over each part.
		bool World = false;

		bool operator==(const ScatterMaterial &) const = default;
	};

	// What `engine.Scatter` declares.
	const MaterialLayout &ScatterLayout();

	// The stack a `Material` draws, or nothing when its shader is another one or its text is
	// refused. A Material with no text yet has an empty one.
	std::optional<ScatterMaterial> ScatterOf(const ecs::Store &store, ecs::Entity material);

	// The numbers as a `DrawInstance` or a `Material` holds them, over those that are there.
	void PutScatterValues(const ScatterMaterial &scatter, std::span<float, 16> values, uint16_t &mask);

	// How much of the ground each biome of the stack a part wears has at a place in the world,
	// in the order of the stack.
	//
	// @param normal Which way the skin faces there, of unit length.
	// @return Nothing when the part wears no stack.
	std::optional<std::vector<std::pair<std::string, float>>> BiomesAt(
		const ecs::Store &store, ecs::Entity part, const core::Vector3 &position, const core::Vector3 &normal
	);
}
