#pragma once

// Which cell owns a position: a group region's own cell, or one of the grid.
//
// A region is a box or a ball somebody placed. One that is a group is a cell by
// itself, whatever the grid does around it, and goes by `GroupCell(number)`
// everywhere a cell goes by a coordinate: declarations, members, bundles, spill
// files, replication and names. Only its place is looked up here, because the grid
// does not know it.
//
// **`CellSpace::OwnerOf` is the one answer to who owns a position.** The smallest
// group that holds it does, then the lower number, then the grid. Everything that
// loads, rests, stores, sends or hands over asks this and nothing else.
//
// @tier L4 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellGrid.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::world {

	// A placed box, or the largest ball that fits in one. Tested as it stands,
	// turned or not.
	struct CellVolume {
		core::CFrame Frame;
		core::Vector3 HalfExtent;
		bool Ball = false;

		// Finite, and no larger than `cell_limits::REGION_HALF_EXTENT`.
		bool IsValid() const;

		// Whether a point is in it or within `margin` metres of its faces.
		bool Contains(const core::Vector3 &point, float margin = 0.0f) const;

		// Metres from a point to it, zero inside.
		float DistanceTo(const core::Vector3 &point) const;

		// Whether an axis-aligned box and it touch.
		bool Touches(const core::AABB &box) const;

		// The axis-aligned box around it.
		core::AABB Bounds() const;

		// Cubic metres.
		double Volume() const;

		// Stops a point from getting in.
		//
		// @param from     Where it was.
		// @param to       Where it wants to be. Put on the face it would go in
		//                 through when `from` is outside and `to` is not, so
		//                 whatever moves slides along.
		// @param velocity Loses what points into that face.
		// @return Whether it was stopped.
		bool KeepOut(const core::Vector3 &from, core::Vector3 &to, core::Vector3 &velocity) const;

		bool operator==(const CellVolume &other) const;
	};

	// One group region.
	struct CellGroup {
		uint32_t Number = 0;
		CellVolume Volume;

		bool operator==(const CellGroup &) const = default;
	};

	// Everything that can own a position in one world, in positions relative to
	// the grid's origin.
	class CellSpace {
	  public:
		CellSpace() = default;

		// A grid alone is a space with no groups, so one may be given for it.
		//
		// @param groups In any order. Invalid ones and repeated numbers are left
		//               out.
		CellSpace(const CellGrid &grid, std::vector<CellGroup> groups = {});

		// The cell that owns a position.
		//
		// @return Nothing for a position that is not finite, or off the grid and in
		//         no group.
		std::optional<CellCoordinate> OwnerOf(const core::Vector3 &position) const;

		// The group behind a cell, or null when it is a grid cell or not here.
		const CellGroup *GroupOf(const CellCoordinate &cell) const;

		// The box around a cell. A group that is not here has none.
		std::optional<core::AABB> BoundsOf(const CellCoordinate &cell) const;

		// Metres from a point to a cell, or the largest float for a group that is
		// not here.
		float DistanceTo(const CellCoordinate &cell, const core::Vector3 &point) const;

		const CellGrid &Grid() const {
			return Grid_;
		}

		// Smallest first, then by number, which is the order they are asked in.
		std::span<const CellGroup> Groups() const {
			return Groups_;
		}

		bool operator==(const CellSpace &other) const {
			return Grid_.Size == other.Grid_.Size && Grid_.Origin == other.Grid_.Origin &&
				   Groups_ == other.Groups_;
		}

	  private:
		CellGrid Grid_;
		std::vector<CellGroup> Groups_;
		// The box around each group, in their order, and around all of them.
		std::vector<core::AABB> Boxes;
		core::AABB Around;
	};

	// A region that asks for cells right now.
	struct CellHold {
		// The region's number.
		uint32_t Number = 0;
		// Whether it asks for its own cell, or for every grid cell it touches.
		bool Group = false;
		// Whether its cells run while it holds them, with nobody near.
		bool Runs = false;
		// Where it is.
		CellVolume Volume;
		// How it counts as demand.
		InterestKind Kind = InterestKind::Script;
		CellNeed Needs = CellNeed::Replication | CellNeed::Collision | CellNeed::Presentation;
		CellPriority Class = CellPriority::Gameplay;
		// Metres to whoever it is held for.
		float Distance = 0.0f;
	};

	// Whether a hold asks for a cell whose contents reach over `reach`.
	bool HoldsCell(
		const CellSpace &space, const CellHold &hold, const CellCoordinate &cell, const CellSpan &reach
	);

	// Appends the demand of every hold, for `CellDemandResolver::Resolve`.
	//
	// @param index   The declared cells.
	// @param reaches Those whose contents reach outside them.
	void AppendHoldDemand(
		const CellSpace &space,
		const CellIndex &index,
		std::span<const DeclaredCell> cells,
		std::span<const CellReach> reaches,
		std::span<const CellHold> holds,
		std::vector<DirectDemand> &out
	);
}
