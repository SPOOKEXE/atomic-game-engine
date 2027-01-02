#pragma once

// What a frame carries of the world's `FoliageField`s.
//
// The plants themselves are not copied: a view holds the handles of the batches,
// which are immutable, and the renderer keeps their plants on the device for as
// long as some view shows them.
//
// @tier L12 · client

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/foliage/Trample.hpp>

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	// The most fields one world draws.
	inline constexpr size_t MAXIMUM_FOLIAGE_FIELDS = 4096;

	// One field as a frame sees it.
	struct FoliageFieldView {
		ecs::Entity Source = ecs::NULL_ENTITY;
		core::CFrame Frame;
		// The batches, and which of `Species` each one is.
		//@{
		std::vector<scene::FoliageBatch> Batches;
		std::vector<uint32_t> SpeciesOf;
		//@}
		// The names the batches ask for and what each one means here. A name nobody
		// carries has no mesh, so its batches draw nothing until somebody does.
		//@{
		std::vector<core::Name> Names;
		std::vector<scene::FoliageSpecies> Species;
		// A signature of each species, by which fields share one.
		std::vector<uint64_t> SpeciesKeys;
		//@}
		// The box round the plants' origins in the field's frame.
		core::Vector3 Minimum;
		core::Vector3 Maximum;
		// The same round where they stand in the world.
		core::AABB Bounds;
		// Whether any plant casts a shadow.
		bool Casts = false;
		// A signature of everything above but `Frame` and `Source`. Never zero.
		uint64_t Revision = 0;
		// Which batches those are, whatever their species look like. Never zero once it is read.
		uint64_t BatchesKey = 0;
		// The change versions this was read at, and what all species of the world were then, for
		// the collector alone.
		//@{
		uint64_t BatchesRead = 0;
		uint64_t SpeciesRead = 0;
		uint64_t WorldSpecies = 0;
		//@}
	};

	// The most characters and things that push plants aside in one view, nearest first.
	inline constexpr size_t MAXIMUM_FOLIAGE_TREADS = 16;

	// Somebody plants bend away from, for a species with a `BendStrength`.
	struct FoliageBender {
		ecs::Entity Source = ecs::NULL_ENTITY;
		core::Vector3 Feet;
		// Metres from the feet to the last plant that gives way.
		float Reach = 0.0f;
		// Level, from the feet to the middle of one round end of a long body.
		core::Vector3 Axis{};
		// Half the body's width, and how tall it is. A bush parts that far and that high.
		//@{
		float Side = 0.4f;
		float Tall = 1.8f;
		//@}
	};

	// Lists the characters of a world, and what else moves through its plants where they keep
	// a trail. Only the picture: `scene::TrampleTrail` remembers who walked where.
	void CollectFoliageBenders(ecs::Store &store, std::vector<FoliageBender> &benders);

	// Brings a copy of a world's trail up to date, or empties it where there is none.
	void CollectTrampleTrail(const ecs::Store &store, scene::TrampleTrail &trail);

	// Whether plants rise from a trail or go down into it now, so that they stand elsewhere in
	// the next frame.
	bool TrampleMoves(const scene::TrampleTrail &trail, std::span<const FoliageFieldView> fields);
	// The same for plants with one `TrailSeconds`. The first is whether any goes down.
	std::pair<bool, bool> TrampleMoves(const scene::TrampleTrail &trail, float seconds);

	// Builds what a generator owes, then lists a world's drawn fields into a list
	// kept between frames. A field nobody changed copies nothing.
	void CollectFoliage(ecs::Store &store, std::vector<FoliageFieldView> &fields);
}
