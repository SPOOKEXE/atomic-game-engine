#pragma once

// Cloth groups joined into islands for one step: groups that may meet,
// push or follow the same movable body, that read the same
// DeformColliderGroup, or where one follows cloth another draws. Groups in
// different islands touch nothing in common, so their steps run side by side
// and give the answer they give alone.
//
//     std::vector<IslandTies> ties(groups.size());   // by ascending entity id
//     ties[k].Bodies.push_back(ball.Id);
//     Islands islands;   // kept between steps
//     BuildIslands(ties, islands);
//     for (size_t i = 0; i < islands.Count(); ++i) ... islands.GroupsOf(i) ...
//
// Built afresh each step, so two cloths that catch one ball join on the step
// they may both reach it and part on the step they cannot. Static and anchored
// parts join nothing: the caller names only bodies the physics moves. The
// union-find is `physics/src/SolveOrder.cpp`'s: path halving, the lowest
// index the root.
//
// @tier L9 · shared

#include <engine/core/TestHook.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine::deform::detail {

	// Armed with how many ticks lie between logged island summaries; armed at
	// all, each step's islands and a hash of what it left are kept for
	// `ClothIslandsOf`.
	ENGINE_TEST_HOOK(IslandHook, "test.cloth-islands");

	// What ties one group to others this step.
	struct IslandTies {
		// Movable bodies it may meet, push or follow, by entity id, in any
		// order and repeated or not.
		std::vector<uint64_t> Bodies;
		// Its DeformColliderGroup's name (`core::Name::Id`), or 0 for none.
		uint32_t Colliders = 0;
		// Indices of the groups whose drawn cloth its anchors or deform
		// colliders follow.
		std::vector<size_t> Follows;
	};

	// A step's islands, numbered by their lowest group, laid out flat and
	// rebuilt in place, so a step with the islands of the last allocates
	// nothing.
	struct Islands {
		// Every island's groups, ascending, island after island.
		std::vector<size_t> Groups;
		// Island i's groups are `Groups[GroupStarts[i], GroupStarts[i + 1])`.
		std::vector<size_t> GroupStarts;
		// Every island's tying bodies, by ascending entity id, laid out alike.
		std::vector<uint64_t> Bodies;
		std::vector<size_t> BodyStarts;
		// Whether a group of island i follows cloth another draws.
		std::vector<bool> Follows;
		// What a build works in, kept for the next.
		std::vector<size_t> Parent, IslandOf, Next;
		std::vector<std::pair<uint64_t, size_t>> BodyPairs;
		std::vector<std::pair<uint32_t, size_t>> ColliderPairs;

		size_t Count() const {
			return Follows.size();
		}
		std::span<const size_t> GroupsOf(size_t island) const {
			return std::span(Groups).subspan(
				GroupStarts[island], GroupStarts[island + 1] - GroupStarts[island]
			);
		}
		std::span<const uint64_t> BodiesOf(size_t island) const {
			return std::span(Bodies).subspan(BodyStarts[island], BodyStarts[island + 1] - BodyStarts[island]);
		}
	};

	// Rebuilds `islands` as the islands of `groups`.
	void BuildIslands(std::span<const IslandTies> groups, Islands &islands);
}
