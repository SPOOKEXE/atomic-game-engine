#pragma once

// How paint lies on a surface: facings, slices, tiles and cells, and the
// drawn triangles they are laid over. Private to the surface mask files.
//
// A triangle's paint is kept under one facing, the axis its normal in grid
// space points along most. On that facing the triangle is a slope over a flat
// grid, so a cell is a place across it and a depth. Painting writes every cell
// a point of the triangle can read, each at the depth the triangle's plane has
// there, and sampling reads them back at the same depths. That is why a dense
// mesh, a steep one and a single huge triangle all read back what was painted,
// with no gap at an edge.

#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/math/Shapes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/meshes/MeshFit.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::scene {
	struct EditableMesh;
}

namespace engine::scene::detail {

	// A place in grid space, or in the world from its true zero.
	using GridPoint = std::array<double, 3>;

	// The axes across a facing's grid, for a facing along `axis`.
	constexpr size_t AcrossU(size_t axis) {
		return (axis + 1) % 3;
	}
	constexpr size_t AcrossV(size_t axis) {
		return (axis + 2) % 3;
	}

	// The axis a normal points along most. Y wins a tie and then X, by a margin
	// wider than a rounding error, so a slope of exactly 45 degrees has one
	// answer however its normal was computed.
	inline size_t MainAxis(const GridPoint &normal) {
		constexpr double MARGIN = 1e-4;
		const double x = std::abs(normal[0]), y = std::abs(normal[1]), z = std::abs(normal[2]);
		const double margin = MARGIN * (x + y + z);
		if (y + margin >= x && y + margin >= z) return 1;
		return x + margin >= z ? 0 : 2;
	}

	// A plane as a slope over one facing's grid.
	struct FacingPlane {
		uint8_t Axis = 1;
		bool Negative = false;
		// Depth along the axis where both across coordinates are zero, and how it
		// changes with each.
		double Depth = 0.0;
		double SlopeU = 0.0;
		double SlopeV = 0.0;

		double DepthAt(double u, double v) const {
			return Depth + SlopeU * u + SlopeV * v;
		}
		uint32_t Facing() const {
			return uint32_t{Axis} * 2 + (Negative ? 1 : 0);
		}
		// The plane through a point with a normal, which need not be unit.
		static FacingPlane Through(const GridPoint &point, const GridPoint &normal);
	};

	// A drawn triangle in grid space.
	struct GridTriangle {
		std::array<GridPoint, 3> Corners;
		FacingPlane Plane;
		GridPoint Normal{};

		static GridTriangle Of(const std::array<GridPoint, 3> &corners);
	};

	// The cell an across coordinate falls in.
	inline int64_t CellOf(double coordinate, double cell) {
		return static_cast<int64_t>(std::floor(coordinate / cell));
	}

	// Metres of depth one slice of tiles holds.
	inline double SliceDepth(double cell) {
		return cell * 2.0;
	}

	// A tile's place in a sortable number, or nothing past the grid's edge at
	// about 524,000 tiles from its middle.
	std::optional<uint64_t> TileKey(uint32_t facing, int64_t slice, int64_t tileU, int64_t tileV);

	struct TilePlace {
		uint32_t Facing = 0;
		int64_t Slice = 0;
		int64_t U = 0;
		int64_t V = 0;
	};
	TilePlace PlaceOfTile(uint64_t key);

	// A slice or tile place held to the grid, and a little past it: `TileKey` has
	// none there, and a whole number has room for no more.
	inline int64_t PlaceOnGrid(double place) {
		constexpr double EDGE = 1e6;
		return static_cast<int64_t>(std::clamp(place, -EDGE, EDGE));
	}

	// Whether `key` is one `TileKey` makes.
	bool IsTileKey(uint64_t key);

	// Whether `point` across a facing is left of the edge from `a` to `b`, with a
	// point exactly on it counted for one of the two triangles that share it.
	// The answer for the edge walked the other way is the opposite, to the bit.
	bool LeftOfEdge(double au, double av, double bu, double bv, double u, double v);

	// Whether a place across a triangle's facing lies on it. Two triangles that
	// share an edge never both answer yes and never both no.
	bool Covers(const GridTriangle &triangle, double u, double v);

	// The size paint is laid over on a part of `size`: none of its sides is so thin
	// that nothing can be told apart across it, as none is where it is drawn.
	inline core::Vector3 PaintedSizeFor(const core::Vector3 &size) {
		return {
			std::max(size.X, THINNEST_SIDE), std::max(size.Y, THINNEST_SIDE), std::max(size.Z, THINNEST_SIDE)
		};
	}

	// The world an instance's paint is laid out in.
	struct MaskSpace {
		// Grid from the surface's own space, for a part.
		core::Vector3 Scale{1.0f, 1.0f, 1.0f};
		// For terrain: the grid is the world from its true zero.
		bool World = false;
		core::CFrame Frame;
		GridPoint Origin{};
		double Cell = DEFAULT_MASK_CELL_SIZE;

		GridPoint ToGrid(const core::Vector3 &local) const;
		core::Vector3 ToLocal(const GridPoint &grid) const;
		GridPoint NormalToGrid(const core::Vector3 &localNormal) const;
	};

	// The drawn geometry of one part, placed.
	struct PlacedSurface {
		ecs::Entity Surface;
		ecs::Entity Holder;
		core::CFrame Frame;
		// Full size, in metres, at least a tenth of a millimetre on every axis.
		core::Vector3 Size;
		// Local space from mesh space: `(vertex - Centre) * Stretch`.
		core::Vector3 Centre;
		core::Vector3 Stretch;
		// One of `Shape` and `Mesh` is set. `Mesh` is a script's own, not yet baked
		// for physics.
		const collision::TriangleMesh *Shape = nullptr;
		// arch-waiver ecs-copy: a borrowed pointer, not a copy. A placed surface
		// lives inside one call and is not read after that call writes the store.
		const EditableMesh *Mesh = nullptr;
		// The tree built over `Mesh` by `IndexTriangles`.
		std::shared_ptr<const collision::TriangleMesh> Built;

		size_t TriangleCount() const;
		// A triangle in the part's own space, wound counter-clockwise from outside.
		core::math::Triangle TriangleAt(size_t triangle) const;
		core::AABB WorldBounds() const;
		// The triangles whose box meets a box in the part's own space.
		void TrianglesIn(const core::AABB &local, std::vector<uint32_t> &out) const;
		// Builds a tree when there is none, for a caller about to ask many times.
		void IndexTriangles();
	};

	// A part's drawn geometry, or nothing for an instance that is not a part.
	// `Workspace.Terrain` is not one: `SurfacesOf` gives its chunks.
	std::optional<PlacedSurface> PlaceSurface(const ecs::Store &store, ecs::Entity surface);

	// The parts whose geometry a holder's paint lies on.
	void SurfacesOf(const ecs::Store &store, ecs::Entity holder, std::vector<ecs::Entity> &out);

	// Those of them that have geometry, placed.
	std::vector<PlacedSurface> PlaceSurfaces(const ecs::Store &store, ecs::Entity holder);

	// The place on any of `surfaces` nearest to one in the world.
	std::optional<SurfaceHit>
	ClosestOf(std::span<const PlacedSurface> surfaces, const core::Vector3 &position);

	// How a holder's paint is laid over one of its surfaces.
	MaskSpace SpaceOf(const ecs::Store &store, const PlacedSurface &surface, const SurfaceMasks &masks);

	// A box in the part's own space around what a layer has painted on it.
	std::optional<core::AABB>
	PaintedBox(const SurfaceMaskLayer &layer, const MaskSpace &space, const PlacedSurface &placed);

	// A box in a part's own space around a world one.
	core::AABB LocalBox(const core::CFrame &frame, const core::AABB &world);

	bool InWorkspace(const ecs::Store &store, ecs::Entity instance);

	// What a painted part's cells and points are made from. While it stays the same,
	// what was made from the part does. The paint and the shape go by their revisions.
	struct SurfaceLook {
		core::Vector3 Position;
		std::array<float, 4> Turn{};
		core::Vector3 HalfExtent;
		core::Name Mesh;
		// The bake of a named mesh, or the revision of a script's own.
		uint64_t Edition = 0;
		std::array<core::Vector3, 2> Fit;
		uint64_t Paint = 0;
		float Cell = 0.0f;
		core::Vector3 PaintedSize;

		bool operator==(const SurfaceLook &) const = default;
	};
	SurfaceLook LookOf(
		const ecs::Store &store, ecs::Entity surface, const SurfaceMasks &masks, const SurfaceMaskLayer &layer
	);

	inline GridTriangle PlaceTriangle(const MaskSpace &space, const core::math::Triangle &local) {
		return GridTriangle::Of({space.ToGrid(local.A), space.ToGrid(local.B), space.ToGrid(local.C)});
	}

	// The weight, 0 to 255, at a place on a plane.
	float
	ReadWeight(const SurfaceMaskLayer &layer, const FacingPlane &plane, double cell, double u, double v);

	// Tiles an edit is putting together. Overlapping writes keep the highest.
	class TileScratch {
	  public:
		void Raise(uint32_t facing, int64_t slice, int64_t cellU, int64_t cellV, uint8_t value);
		bool Empty() const {
			return Tiles.empty();
		}
		// The tiles by ascending key. Ends the scratch's use.
		void Take(std::vector<uint64_t> &keys, std::vector<MaskTile> &tiles);

	  private:
		std::unordered_map<uint64_t, uint32_t> Places;
		std::vector<uint64_t> Order;
		std::vector<MaskTile> Tiles;
		uint64_t LastKey = ~uint64_t{0};
		uint32_t LastTile = 0;
	};

	// Calls `body(cellU, cellV)` for every cell some point of the triangle can
	// read, between two across corners given in metres.
	template <class Body>
	void EachReadCell(
		const GridTriangle &triangle,
		double cell,
		double lowU,
		double lowV,
		double highU,
		double highV,
		Body &&body
	) {
		const size_t axisU = AcrossU(triangle.Plane.Axis), axisV = AcrossV(triangle.Plane.Axis);
		std::array<double, 3> u, v;
		for (size_t corner = 0; corner < 3; corner++) {
			u[corner] = triangle.Corners[corner][axisU];
			v[corner] = triangle.Corners[corner][axisV];
		}
		const auto [leastU, mostU] = std::minmax({u[0], u[1], u[2]});
		const auto [leastV, mostV] = std::minmax({v[0], v[1], v[2]});
		// A point reads the four cells whose middles are around it, so a cell is
		// read from less than one cell away on each axis.
		const double fromU = std::max(leastU - cell, lowU), toU = std::min(mostU + cell, highU);
		const double fromV = std::max(leastV - cell, lowV), toV = std::min(mostV + cell, highV);
		if (!(fromU <= toU) || !(fromV <= toV)) return;

		struct Edge {
			double A, B, Limit;
		};
		std::array<Edge, 3> edges;
		const double turn = (u[1] - u[0]) * (v[2] - v[0]) - (v[1] - v[0]) * (u[2] - u[0]) >= 0.0 ? 1.0 : -1.0;
		for (size_t corner = 0; corner < 3; corner++) {
			const size_t next = (corner + 1) % 3;
			const double a = -(v[next] - v[corner]) * turn, b = (u[next] - u[corner]) * turn;
			edges[corner] = {a, b, a * u[corner] + b * v[corner] - (std::abs(a) + std::abs(b)) * cell};
		}
		const int64_t lastU = CellOf(toU, cell), lastV = CellOf(toV, cell);
		for (int64_t cellV = CellOf(fromV, cell); cellV <= lastV; cellV++) {
			const double middleV = (static_cast<double>(cellV) + 0.5) * cell;
			for (int64_t cellU = CellOf(fromU, cell); cellU <= lastU; cellU++) {
				const double middleU = (static_cast<double>(cellU) + 0.5) * cell;
				const bool near = std::ranges::all_of(edges, [&](const Edge &edge) {
					return edge.A * middleU + edge.B * middleV >= edge.Limit;
				});
				if (near) body(cellU, cellV);
			}
		}
	}

	// Calls `body(cellU, cellV, middleU, middleV)` for every cell whose middle is
	// on the triangle. Over a mesh each cell of a column is given once.
	template <class Body>
	void EachCoveredCell(
		const GridTriangle &triangle,
		double cell,
		double lowU,
		double lowV,
		double highU,
		double highV,
		Body &&body
	) {
		const size_t axisU = AcrossU(triangle.Plane.Axis), axisV = AcrossV(triangle.Plane.Axis);
		const auto &c = triangle.Corners;
		const auto [leastU, mostU] = std::minmax({c[0][axisU], c[1][axisU], c[2][axisU]});
		const auto [leastV, mostV] = std::minmax({c[0][axisV], c[1][axisV], c[2][axisV]});
		const double fromU = std::max(leastU, lowU), toU = std::min(mostU, highU);
		const double fromV = std::max(leastV, lowV), toV = std::min(mostV, highV);
		if (!(fromU <= toU) || !(fromV <= toV)) return;
		const int64_t lastU = CellOf(toU, cell), lastV = CellOf(toV, cell);
		for (int64_t cellV = CellOf(fromV, cell); cellV <= lastV; cellV++) {
			const double middleV = (static_cast<double>(cellV) + 0.5) * cell;
			for (int64_t cellU = CellOf(fromU, cell); cellU <= lastU; cellU++) {
				const double middleU = (static_cast<double>(cellU) + 0.5) * cell;
				if (Covers(triangle, middleU, middleV)) body(cellU, cellV, middleU, middleV);
			}
		}
	}

	// The columns of tiles a layer has under each facing, whatever their depth.
	//
	// The grid under a triangle can hold any number of cells, because a row says by
	// itself how large the part was when painted. Only a cell in a column can have
	// paint, and there are no more columns than tiles.
	class PaintedColumns {
	  public:
		explicit PaintedColumns(const SurfaceMaskLayer &layer);

		// Calls `body` as `EachCoveredCell` does, for no cell twice and for every
		// one that can have paint.
		template <class Body>
		void EachCell(
			const GridTriangle &triangle,
			double cell,
			double lowU,
			double lowV,
			double highU,
			double highV,
			Body &&body
		) const {
			const std::vector<std::array<int64_t, 2>> &columns = Columns[triangle.Plane.Facing()];
			const size_t axisU = AcrossU(triangle.Plane.Axis), axisV = AcrossV(triangle.Plane.Axis);
			const auto &c = triangle.Corners;
			const double fromU = std::max(std::min({c[0][axisU], c[1][axisU], c[2][axisU]}), lowU);
			const double fromV = std::max(std::min({c[0][axisV], c[1][axisV], c[2][axisV]}), lowV);
			const double toU = std::min(std::max({c[0][axisU], c[1][axisU], c[2][axisU]}), highU);
			const double toV = std::min(std::max({c[0][axisV], c[1][axisV], c[2][axisV]}), highV);
			if (columns.empty() || !(fromU <= toU) || !(fromV <= toV)) return;
			constexpr double CELLS = static_cast<double>(MASK_TILE_CELLS) * MASK_TILE_CELLS;
			const double walked = ((toU - fromU) / cell + 1.0) * ((toV - fromV) / cell + 1.0);
			if (walked <= static_cast<double>(columns.size()) * CELLS)
				return EachCoveredCell(triangle, cell, fromU, fromV, toU, toV, body);
			const double tile = cell * MASK_TILE_CELLS;
			for (const auto &[tileU, tileV] : columns) {
				// From the middle of a column's first cell to that of its last.
				const double leastU = (static_cast<double>(tileU) * MASK_TILE_CELLS + 0.5) * cell;
				const double leastV = (static_cast<double>(tileV) * MASK_TILE_CELLS + 0.5) * cell;
				EachCoveredCell(
					triangle,
					cell,
					std::max(fromU, leastU),
					std::max(fromV, leastV),
					std::min(toU, leastU + tile - cell),
					std::min(toV, leastV + tile - cell),
					body
				);
			}
		}

	  private:
		// By U and then V, for each facing.
		std::array<std::vector<std::array<int64_t, 2>>, 6> Columns;
	};

	// The layer of a mask to write, added in text order when it is new. Null when
	// the instance carries as many as it may.
	SurfaceMaskLayer *LayerForWriting(SurfaceMasks &masks, const core::Name &mask);

	// The tiles of every layer together.
	size_t TilesOf(const SurfaceMasks &masks);

	// Writes an instance's masks, or takes the row away when nothing is left that
	// the defaults do not say.
	void StoreMasks(ecs::Store &store, ecs::Entity holder, SurfaceMasks masks);

	// The next value of `SurfaceMaskTable::NextRevision`, taken.
	uint64_t TakeMaskRevision(ecs::Store &store);
}
