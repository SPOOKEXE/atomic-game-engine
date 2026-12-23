#pragma once

// What `ShardCrossing.cpp` asks of the lists `CellSimulation.cpp` keeps.

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/CellMover.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::world {
	struct ShardLoad;
	struct ShardTransfer;
}

namespace engine::scene {
	// What a neighbour sends may hold anything, and a body at no place breaks physics.
	inline bool IsFiniteVector(const core::Vector3 &value) {
		return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
	}

	// The same for where it stands and how it is turned.
	inline bool IsSoundFrame(const core::CFrame &frame) {
		const float length = frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
							 frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
		return IsFiniteVector(frame.Position) && std::abs(length - 1.0f) < 0.1f;
	}
	// The same for one axis of the place a cell was stored at.
	inline bool IsOriginAxis(double axis) {
		return std::abs(axis) <= static_cast<double>(world::MAXIMUM_ORIGIN_STEPS) *
									 static_cast<double>(world::MAXIMUM_ORIGIN_STEP);
	}
	// Whether everything in a store that was read from a neighbour stands and moves so
	// that physics can work with it. In ShardCrossing.cpp.
	bool HasSoundBodies(ecs::Store &store);
	// The same for some of what is in it.
	bool HasSoundBodies(const ecs::Store &store, std::span<const ecs::Entity> rows);
	// Whether the slot of a handle has an instance of this shard in it under another generation.
	// Making the handle here would destroy that one, so what a neighbour sends may not.
	bool IsSlotOfOwn(const ecs::Store &store, ecs::Entity handle);

	// Subtrees that joints connect and that are past the border of this shard.
	struct LeavingSet {
		// The shard whose cells they are in.
		uint32_t To = 0;
		std::vector<ecs::Entity> Roots;
		// For a pile, how long its bodies stay guests at least.
		uint64_t Holds = 0;
	};

	// Resource: what `OfferPile` asked for in this tick. Never saved.
	struct OfferedPiles {
		std::vector<LeavingSet> Piles;
	};

	// Hands over the piles that were offered, and then the sets the last step found, by the handle that leads
	// each. One that is not taken after all is found again some ticks later.
	void TakeLeavingSets(ecs::Store &store, size_t most, std::vector<LeavingSet> &out);

	// Takes instances that are live here out, with all that is under them. Their handles
	// are left taken and empty.
	void WithdrawInstances(ecs::Store &store, const std::vector<ecs::Entity> &handles);

	// A subtree as a ghost would hold it.
	struct KeptCopy {
		ecs::Entity Parent;
		// The root and everything under it.
		std::vector<ecs::Entity> Rows;
		std::vector<std::byte> Bytes;
	};
	// Copies a subtree that is about to be sealed.
	//
	// @return False for one that is never shown past a border.
	bool CopyForGhost(const ecs::Store &store, ecs::Entity root, KeptCopy &out);
	// Leaves that copy in the place of what was sealed, or whoever looks from here would
	// miss it until its new owner shows it. It goes when that shard does not within a
	// second.
	void LeaveGhost(ecs::Store &store, const KeptCopy &copy, uint32_t owner);
	// The state each humanoid among some rows is in.
	using KeptStates = std::vector<std::pair<ecs::Entity, core::Name>>;
	KeptStates StatesOf(const ecs::Store &store, const std::vector<ecs::Entity> &rows);
	// Lets scripts hear which of them are in another state since. For rows that were written over
	// with what their shard says.
	void NoteStates(ecs::Store &store, const KeptStates &before);

	// Shows these to the neighbours as something new.
	void ShowAgain(ecs::Store &store, const std::vector<ecs::Entity> &handles);

	// Whether this shard was ever told all that another one has near the border.
	bool SeesShard(const ecs::Store &store, uint32_t shard);

	// Gives up handles that have no row here any more, but not those this store mints.
	void ForgetInstances(ecs::Store &store, const std::vector<ecs::Entity> &handles);

	// Makes every handle ready for `Store::Unshelve`, whatever was written on one while
	// its body was elsewhere.
	void ExpectInstances(ecs::Store &store, const std::vector<ecs::Entity> &handles);

	// `world::ShardTransferCallbacks` for whole cells. In ShardCells.cpp.
	world::CellMoveState SealShardCell(
		ecs::Store &store,
		const world::CellMoveCommand &command,
		std::vector<std::byte> &bytes,
		std::string &reason
	);
	// `ShardTransferCallbacks::Load`. In CellSimulation.cpp.
	void MeasureShardCells(ecs::Store &store, float milliseconds, world::ShardLoad &out);
	void ReleaseShardCell(ecs::Store &store);
	bool CheckShardCell(std::span<const std::byte> bytes);
	std::optional<std::vector<uint64_t>> ListShardCell(std::span<const std::byte> bytes);
	bool TakeShardCell(ecs::Store &store, const world::ShardTransfer &transfer);
}
