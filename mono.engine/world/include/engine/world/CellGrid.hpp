#pragma once

// Which streaming cell a position is in, and what that cell is called.
//
// A cell is one box of an axis-aligned grid. Its identity is its name,
// `<World>/cell/<x>/<y>/<z>`, or `<World>/group/<n>` for a group region, and that
// is the only form a file or a message carries. The integer coordinate exists inside one process, after
// parsing.
//
// Cell dimensions are a world setting. A different size is a different set of
// cells and needs a new bake; nothing here reinterprets an old coordinate.
//
// @tier L4 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::world {

	// Hard ceilings every streaming file, setting and request is held to. A game
	// may ask for less and never for more.
	namespace cell_limits {
		// Declared cells in one world.
		inline constexpr size_t CELLS_PER_WORLD = 65'536;
		// Furthest cell from the origin on one axis.
		inline constexpr int32_t COORDINATE = 1 << 20;
		// Shortest and longest cell edge, in metres.
		inline constexpr float MINIMUM_EDGE = 4.0f;
		inline constexpr float MAXIMUM_EDGE = 16'384.0f;
		// Encoded cell name or alias, in bytes.
		inline constexpr size_t NAME_BYTES = 256;
		// Interest sources one world resolves in one tick.
		inline constexpr size_t INTEREST_SOURCES = 1'024;
		// Furthest any source may reach, in metres.
		inline constexpr float RANGE = 65'536.0f;
		// Cells one source may demand.
		inline constexpr size_t CELLS_PER_SOURCE = 4'096;
		// Cells one coverage box may span.
		inline constexpr size_t COVERAGE_CELLS = 4'096;
		// Regions one world may have, and the highest number one is named by.
		inline constexpr size_t REGIONS = 256;
		inline constexpr uint32_t REGION_NUMBER = 1 << 20;
		// Furthest a region reaches from its middle on one of its axes, in metres.
		inline constexpr float REGION_HALF_EXTENT = 4'096.0f;
	}

	// One cell's integer position on the grid.
	struct CellCoordinate {
		// Cells from the origin along the world X axis.
		int32_t X = 0;
		// Cells from the origin along the world Y axis.
		int32_t Y = 0;
		// Cells from the origin along the world Z axis.
		int32_t Z = 0;

		// Orders by X, then Y, then Z.
		constexpr auto operator<=>(const CellCoordinate &) const = default;
	};

	// The cell that is a group region's own (`CellSpace.hpp`). It is off the grid,
	// so no position and no span of cells ever comes to it by coordinate.
	//
	// @param number From one to `cell_limits::REGION_NUMBER`.
	constexpr CellCoordinate GroupCell(uint32_t number) {
		return {1 << 30, static_cast<int32_t>(number), 0};
	}

	// Whether a coordinate is one of those. `CellGrid` says nothing about such a
	// cell; `CellSpace` knows where it is.
	constexpr bool IsGroup(const CellCoordinate &coordinate) {
		return coordinate.X == 1 << 30 && coordinate.Z == 0 && coordinate.Y >= 1 &&
			   coordinate.Y <= static_cast<int32_t>(cell_limits::REGION_NUMBER);
	}

	// Whether every axis is inside `cell_limits::COORDINATE`, or it is a group's.
	bool IsValid(const CellCoordinate &coordinate);

	// An inclusive box of cells.
	struct CellSpan {
		// The smallest coordinate on every axis.
		CellCoordinate Minimum;
		// The largest coordinate on every axis.
		CellCoordinate Maximum;

		// Whether the box holds `coordinate`.
		constexpr bool Contains(const CellCoordinate &coordinate) const {
			return coordinate.X >= Minimum.X && coordinate.X <= Maximum.X && coordinate.Y >= Minimum.Y &&
				   coordinate.Y <= Maximum.Y && coordinate.Z >= Minimum.Z && coordinate.Z <= Maximum.Z;
		}

		// How many cells the box holds. Saturates rather than overflowing.
		uint64_t Count() const;

		constexpr bool operator==(const CellSpan &) const = default;
	};

	// The grid one world is cut by.
	struct CellGrid {
		// Cell edge on each axis, in metres.
		core::Vector3 Size{256.0f, 256.0f, 256.0f};

		// Where the positions handed in are measured from, in metres from the
		// world's true zero: the world origin (`scene::WorldOrigin`). In double,
		// so a cell keeps its coordinate and its name when the origin moves.
		std::array<double, 3> Origin{};

		bool operator==(const CellGrid &) const = default;

		// Whether every edge is finite and inside the hard limits, and the
		// origin finite.
		bool IsValid() const;

		// The cell holding a position. A position on a shared face belongs to
		// the cell on its positive side, for negative coordinates too.
		//
		// @return Nothing for a non-finite position or one past the last cell.
		std::optional<CellCoordinate> CoordinateOf(const core::Vector3 &position) const;

		// The box of one cell, relative to `Origin`.
		core::AABB BoundsOf(const CellCoordinate &coordinate) const;

		// Every cell a box touches. A box ending exactly on a face does not
		// reach the cell beyond it.
		//
		// @return Nothing for a non-finite, inverted or out-of-range box.
		std::optional<CellSpan> SpanOf(const core::AABB &bounds) const;

		// As `SpanOf`, with the box clamped to the last cell first.
		CellSpan ClampedSpanOf(const core::AABB &bounds) const;
	};

	// Squared distance from a point to the nearest point of a box.
	float DistanceSquaredTo(const core::AABB &bounds, const core::Vector3 &point);

	// The canonical persistent name of one cell.
	//
	// @param world The world's name. Not empty.
	// @return The name, or empty when it would exceed `cell_limits::NAME_BYTES`
	//         or either half is not valid.
	std::string CellNameOf(std::string_view world, const CellCoordinate &coordinate);

	// What a canonical cell name says.
	struct ParsedCellName {
		// The world half, as a view into the parsed text.
		std::string_view World;
		// The decoded grid position.
		CellCoordinate Coordinate;
	};

	// Reads a canonical cell name. Only the exact text `CellNameOf` writes is
	// accepted: no plus sign, no leading zero, no `-0`.
	std::optional<ParsedCellName> ParseCellName(std::string_view text);

	// Positions of declared cells by coordinate, for span queries.
	//
	// Derived from a declaration list and holds indices into it, so it is rebuilt
	// with the list and never edited beside it.
	class CellIndex {
	  public:
		// Indexes `coordinates`; an entry's answer is its position in the span.
		//
		// @return `false` when a coordinate repeats or is out of range. The index
		//         is then empty.
		bool Build(std::span<const CellCoordinate> coordinates);

		// Adds one cell, whose answer is `position`.
		//
		// @return `false` when it is there already, is out of range, or is one too
		//         many. Nothing is added then.
		bool Insert(const CellCoordinate &coordinate, uint32_t position);

		// Takes one cell out, if it is there.
		void Erase(const CellCoordinate &coordinate);

		// The position of one cell, or nothing when it is not declared.
		std::optional<uint32_t> Find(const CellCoordinate &coordinate) const;

		// Appends the position of every declared cell in `span`, in coordinate
		// order. Walks rows of the span, or the whole index when that is shorter,
		// and stops at `maximum` answers.
		//
		// @return `false` when more than `maximum` cells matched.
		bool Query(const CellSpan &span, std::vector<uint32_t> &out, size_t maximum) const;

		// How many cells are indexed.
		size_t Size() const {
			return Ordered.size();
		}

	  private:
		struct Entry {
			CellCoordinate Coordinate;
			uint32_t Position = 0;
		};
		// Where a cell is, or where it would go.
		std::vector<Entry>::const_iterator At(const CellCoordinate &coordinate) const;

		std::vector<Entry> Ordered;
	};
}
