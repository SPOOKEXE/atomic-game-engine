#pragma once

// What a frame carries of the world's smooth ground.
//
// The ground itself is not copied: a view holds a `TerrainSnapshot`, which is a
// handle to the edited bricks and the recipe of the rest, and the renderer meshes
// it on its own threads.
//
// @tier L12 · client

#include <engine/ecs/Entity.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	// The smooth ground of one world as a view draws it.
	struct TerrainView {
		scene::TerrainSnapshot Ground;
		world::WorldOrigin Origin;
		// The `Terrain`'s handle and its `scene::TagBits`, for what asks whose surface a
		// pixel shows.
		//@{
		uint64_t Source = 0;
		uint64_t Tags = 0;
		//@}
		float Horizon = 4096.0f;
		float Detail = 3.0f;
		// By their order of drawing.
		std::vector<scene::TerrainLayer> Layers;
		// What the material of each names, all empty for a plain colour or a material
		// that has not arrived.
		std::vector<scene::MaterialMaps> Maps;
		// How the water in the ground's rivers looks, or nothing while they are dry.
		std::optional<scene::WaterAppearance> Rivers;
		// How the woods of round ground go on past the last tree, or null.
		std::shared_ptr<const scene::FarWoods> Woods;
		// Where its low plants have not come yet, or null.
		std::shared_ptr<const std::vector<scene::BareSquare>> Bare;
		// Where its trees were felled, or null.
		std::shared_ptr<const std::vector<scene::ClearedPlace>> Cleared;
		// Signatures of the layers and of the edits. Never zero.
		//@{
		uint64_t LayersKey = 0;
		uint64_t EditsKey = 0;
		//@}
	};

	// Fills what a world draws of its ground, or nothing when it is not smooth.
	void CollectTerrain(ecs::Store &store, std::optional<TerrainView> &view);
}
