#pragma once

// How grown plants reach the renderer. Everything that knows it is in
// `Publisher.cpp`; streaming only says what should stand where.
//
// An individual is four `VegetationMesh` instances. A plant is one
// `VegetationPlant` part that names the first and carries the other three as its
// authored levels, so the renderer chooses between them for each view and draws
// every plant of an individual in one batch. A tile of ground cover is one part
// with one mesh.

#include "ChunkMesh.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/materials/MaterialRef.hpp>

#include <array>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::vegetation {

	// A registered class by its name.
	ecs::ClassId ClassOf(std::string_view name);

	// Mesh instances nothing draws. The renderer keeps a mesh for as long as its
	// world, whether or not its instance is alive, so they are emptied and used
	// again rather than destroyed.
	struct MeshPool {
		std::vector<ecs::Entity> Free;
	};

	// One grown individual in the world.
	struct IndividualMesh {
		std::array<ecs::Entity, PLANT_LEVELS> Meshes{};
		std::array<core::Name, PLANT_LEVELS> Names;
		std::array<float, PLANT_LEVELS> Triangles{};
		// The box every level is fitted by.
		core::Vector3 Centre;
		core::Vector3 HalfExtent;
		size_t Bytes = 0;
	};

	// Puts geometry into a pooled mesh instance.
	//
	// @return Null when the world made no instance or refused the geometry.
	ecs::Entity TakeMesh(ecs::Store &store, MeshPool &pool, ecs::Entity layer, FittedMesh mesh);
	// Replaces the geometry of a mesh `TakeMesh` returned.
	bool RefillMesh(ecs::Store &store, ecs::Entity holder, FittedMesh mesh);
	void ReleaseMesh(ecs::Store &store, MeshPool &pool, ecs::Entity &holder);

	bool PublishIndividual(
		ecs::Store &store,
		MeshPool &pool,
		ecs::Entity layer,
		std::array<FittedMesh, PLANT_LEVELS> meshes,
		IndividualMesh &out
	);
	void ReleaseIndividual(ecs::Store &store, MeshPool &pool, IndividualMesh &individual);

	// What a `Material` holds to draw plants in a wind, and the part colour that
	// leaves them as they were grown.
	scene::MaterialRef LookOfPlants(float wind);
	core::Color3 NeutralTint();

	// The material every plant of a layer shares, made when `material` is null.
	void PublishMaterial(ecs::Store &store, ecs::Entity layer, float wind, ecs::Entity &material);

	// Stands a tree or shrub, or changes the one `part` already is.
	//
	// @param distance Past it the plant is not drawn.
	void PublishPlant(
		ecs::Store &store,
		ecs::Entity layer,
		ecs::Entity material,
		const PlantInstance &plant,
		const IndividualMesh &individual,
		float distance,
		ecs::Entity &part
	);

	// Draws a merged tile, or changes the one `part` already is.
	void PublishTile(
		ecs::Store &store,
		ecs::Entity layer,
		ecs::Entity material,
		ecs::Entity mesh,
		const core::Vector3 &centre,
		const core::Vector3 &halfExtent,
		float distance,
		ecs::Entity &part
	);

	// Stands the collider of a plant's stem.
	ecs::Entity
	PublishTrunk(ecs::Store &store, ecs::Entity layer, const PlantInstance &plant, const Trunk &trunk);
}
