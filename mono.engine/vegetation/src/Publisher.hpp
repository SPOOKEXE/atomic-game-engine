#pragma once

// How grown plants reach the renderer. Everything that knows it is in
// `Publisher.cpp`; streaming only says what should stand where.
//
// A region of chunks is one `FoliageField` with a batch for each individual that
// grows there, and an individual is one `FoliageSpecies` naming its four meshes.
// Both are made here and belong to this machine: what replicates is the layer's
// recipe, so nothing in a field is ever saved or sent. The fields hold batches
// rather than naming a generator, because a generator runs on the owner's thread
// and placing plants does not.

#include "PlantGeometry.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/vegetation/Layer.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::vegetation {

	// A registered class by its name.
	ecs::ClassId ClassOf(std::string_view name);

	// What one world's layers share.
	struct FieldPool {
		// Mesh and species instances nothing uses. The renderer keeps a mesh for as
		// long as its world, whether or not its instance is alive, and a name is
		// never forgotten, so both are used again rather than destroyed.
		std::vector<ecs::Entity> Meshes;
		std::vector<ecs::Entity> Kinds;
		// Species ever made here, which names the next one.
		uint64_t Named = 0;
		// Fields standing now.
		size_t Fields = 0;
	};

	// One grown individual in the world.
	struct IndividualMesh {
		std::array<ecs::Entity, PLANT_LEVELS> Meshes{};
		ecs::Entity Kind;
		// What a batch calls it.
		core::Name Name;
		std::array<uint32_t, PLANT_LEVELS> Triangles{};
		size_t Bytes = 0;
		float Size = 0.0f;
		// How far a character pushes it over where its layer lets it.
		float Bend = 0.0f;
	};

	// @return False, leaving nothing behind, when the world made no instance or
	//         refused the geometry.
	bool PublishIndividual(
		ecs::Store &store,
		FieldPool &pool,
		ecs::Entity layer,
		const FoliageMeshes &meshes,
		IndividualMesh &out
	);
	void ReleaseIndividual(ecs::Store &store, FieldPool &pool, IndividualMesh &individual);

	// How far a layer's canopy trees are drawn from tiles, or zero where its chunks
	// draw them all: on paint, which is read on the owner's thread, and where
	// `FarDistance` is no further than `ViewDistance`.
	float FarReachOf(const VegetationLayer &layer);

	// How a layer has an individual drawn: metres at which levels one to three take
	// over and where a plant ends, for one of scale one.
	struct DrawDistances {
		std::array<float, PLANT_LEVELS - 1> Levels{};
		float End = 0.0f;
		// The share of its own `Bend` it has.
		float Bend = 0.0f;
		// The layer's own.
		float CrownShade = 0.0f;
	};
	// @param largest The scale of the largest plant there can be of it.
	DrawDistances
	DistancesOf(const VegetationLayer &layer, Stratum stratum, uint8_t variant, float size, float largest);
	void
	PublishDistances(ecs::Store &store, const IndividualMesh &individual, const DrawDistances &distances);

	// Appends one individual's plants, cut where a batch is full. Those within one
	// of `cleared`, in the field's frame, are left out.
	//
	// @param wind A layer's `Wind`.
	void AppendBatches(
		core::Name individual,
		std::span<const scene::FoliageInstance> plants,
		std::span<const VegetationClearing> cleared,
		float wind,
		std::vector<scene::FoliageBatch> &out
	);

	// Drops batches off the end until a field may hold the rest.
	//
	// @return How many plants went.
	size_t FitField(std::vector<scene::FoliageBatch> &batches);

	// Stands a region's field, changes the one `field` is, or takes it down when
	// `batches` is empty.
	//
	// @param frame Where it stands, unturned.
	// @param room  The most fields the world's layers may have between them.
	// @return False when there was no room for it.
	bool PublishField(
		ecs::Store &store,
		FieldPool &pool,
		ecs::Entity layer,
		const core::Vector3 &frame,
		std::vector<scene::FoliageBatch> batches,
		size_t room,
		ecs::Entity &field
	);
	void ReleaseField(ecs::Store &store, FieldPool &pool, ecs::Entity &field);

	// Stands the collider of a plant's stem.
	ecs::Entity
	PublishTrunk(ecs::Store &store, ecs::Entity layer, const PlantInstance &plant, const Trunk &trunk);
}
