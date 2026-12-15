#pragma once

// Which welds and fixed joints hold something that can move.
//
// A building of anchored parts may be welded together a hundred thousand times,
// and none of those welds is ever solved. The rows that name a part that can
// move are kept in a list, put right from what changed, so the rest cost a step
// nothing.
//
// Workspace's rows only. A `ViewportFrame` root walks its own few.
//
// @tier L8 · shared

#include "PairLinks.hpp"

#include <engine/core/IdMap.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	class LiveWelds {
	  public:
		// The rows with a `JointInstance`, or with a `WeldConstraint`, whose two
		// parts are named and at least one of them has `Simulated`, by entity.
		//@{
		std::span<const ecs::Entity> Joints() const {
			return Kinds[0].Live;
		}
		std::span<const ecs::Entity> Constraints() const {
			return Kinds[1].Live;
		}
		//@}

		// Brings the lists up to date. Every row is read the first time, after a
		// load, and in a world that does not observe both components.
		void Sync(ecs::Store &store);

		size_t RetainedBytes() const;

	  private:
		struct Kind {
			// A row's two parts, its entity by slot, and the slot by entity.
			PairLinks Parts;
			std::vector<ecs::Entity> Owners;
			core::IdMap Slots;
			std::vector<uint8_t> Moves;
			std::vector<ecs::Entity> Live;
			bool Stale = false;
		};

		template <class Joint> void Look(const ecs::Store &store, Kind &kind, ecs::Entity row);
		template <class Joint> void LookAll(ecs::Store &store, Kind &kind);

		Kind Kinds[2];
		bool Gathered = false;
	};
}
