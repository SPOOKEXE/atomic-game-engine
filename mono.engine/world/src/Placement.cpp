#include <engine/world/Placement.hpp>

namespace engine::world {

	namespace {
		bool HasRoom(const PlacementInputs &world, const PlacementHost &host) {
			if (host.Exclusive || host.Worlds >= host.Capacity) {
				return false;
			}
			return world.IsolationLevel != Isolation::Dedicated || host.Worlds == 0;
		}

		bool Better(const PlacementInputs &world, const PlacementHost &left, const PlacementHost &right) {
			if (world.Losses > 0 && (left.Worlds == 0) != (right.Worlds == 0)) {
				return left.Worlds == 0;
			}

			// Compared by cross-multiplying, so equal shares compare equal. Two
			// rounded quotients need not.
			const uint64_t leftUsed = uint64_t{left.Worlds} * right.Capacity;
			const uint64_t rightUsed = uint64_t{right.Worlds} * left.Capacity;
			if (leftUsed != rightUsed) {
				return leftUsed < rightUsed;
			}
			if (left.Milliseconds != right.Milliseconds) {
				return left.Milliseconds < right.Milliseconds;
			}
			return left.Name.Text() < right.Name.Text();
		}
	}

	const char *Describe(PlacementAction action) {
		switch (action) {
		case PlacementAction::Place:
			return "place";
		case PlacementAction::Spawn:
			return "spawn";
		case PlacementAction::Wait:
			return "wait";
		case PlacementAction::HoldDown:
			return "hold-down";
		}
		// No default label, so adding an action is a compiler warning here.
		return "?";
	}

	Placement DecidePlacement(const PlacementInputs &world, std::span<const PlacementHost> hosts) {
		if (world.Losses >= world.LossLimit) {
			return {PlacementAction::HoldDown, {}};
		}

		const PlacementHost *best = nullptr;
		for (const PlacementHost &host : hosts) {
			if (HasRoom(world, host) && (best == nullptr || Better(world, host, *best))) {
				best = &host;
			}
		}
		if (best != nullptr) {
			return {PlacementAction::Place, best->Name};
		}
		return {world.CanSpawn ? PlacementAction::Spawn : PlacementAction::Wait, {}};
	}

	uint32_t CountHostLoss(uint32_t losses, double heldSeconds) {
		return heldSeconds >= SETTLED_SECONDS ? 1 : losses + 1;
	}
}
