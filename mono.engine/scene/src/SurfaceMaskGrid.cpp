#include "SurfaceMaskGrid.hpp"

#include <bit>
#include <cstring>

namespace engine::scene::detail {
	namespace {
		// Three bits of facing over three signed twenty-bit places.
		constexpr uint32_t PLACE_BITS = 20;
		constexpr int64_t PLACE_BIAS = int64_t{1} << (PLACE_BITS - 1);
		constexpr uint64_t PLACE_MASK = (uint64_t{1} << PLACE_BITS) - 1;
		constexpr uint32_t FACINGS = 6;

		int64_t FloorDivide(int64_t value, int64_t by) {
			const int64_t quotient = value / by;
			return quotient - (value % by < 0 ? 1 : 0);
		}

		size_t IndexInTile(int64_t cellU, int64_t cellV) {
			const auto inside = [](int64_t cell) {
				return static_cast<size_t>(cell & (MASK_TILE_CELLS - 1));
			};
			return inside(cellV) * MASK_TILE_CELLS + inside(cellU);
		}

		uint8_t ReadCell(
			const SurfaceMaskLayer &layer, uint32_t facing, int64_t slice, int64_t cellU, int64_t cellV
		) {
			const std::optional<uint64_t> key = TileKey(
				facing, slice, FloorDivide(cellU, MASK_TILE_CELLS), FloorDivide(cellV, MASK_TILE_CELLS)
			);
			if (!key) return 0;
			const auto found = std::ranges::lower_bound(layer.Keys, *key);
			if (found == layer.Keys.end() || *found != *key) return 0;
			return layer.Tiles[static_cast<size_t>(found - layer.Keys.begin())]
				.Weights[IndexInTile(cellU, cellV)];
		}
	}

	PaintedColumns::PaintedColumns(const SurfaceMaskLayer &layer) {
		for (const uint64_t key : layer.Keys) {
			const TilePlace place = PlaceOfTile(key);
			Columns[place.Facing].push_back({place.U, place.V});
		}
		for (auto &columns : Columns) {
			std::ranges::sort(columns);
			const auto rest = std::ranges::unique(columns);
			columns.erase(rest.begin(), rest.end());
		}
	}

	FacingPlane FacingPlane::Through(const GridPoint &point, const GridPoint &normal) {
		FacingPlane plane;
		const size_t axis = MainAxis(normal);
		const size_t axisU = AcrossU(axis), axisV = AcrossV(axis);
		plane.Axis = static_cast<uint8_t>(axis);
		plane.Negative = normal[axis] < 0.0;
		if (normal[axis] == 0.0) {
			// No normal at all: a level plane through the point.
			plane.Depth = point[axis];
			return plane;
		}
		plane.SlopeU = -normal[axisU] / normal[axis];
		plane.SlopeV = -normal[axisV] / normal[axis];
		plane.Depth = point[axis] - plane.SlopeU * point[axisU] - plane.SlopeV * point[axisV];
		return plane;
	}

	GridTriangle GridTriangle::Of(const std::array<GridPoint, 3> &corners) {
		GridTriangle triangle;
		triangle.Corners = corners;
		GridPoint ab, ac;
		for (size_t axis = 0; axis < 3; axis++) {
			ab[axis] = corners[1][axis] - corners[0][axis];
			ac[axis] = corners[2][axis] - corners[0][axis];
		}
		triangle.Normal = {
			ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]
		};
		triangle.Plane = FacingPlane::Through(corners[0], triangle.Normal);
		return triangle;
	}

	std::optional<uint64_t> TileKey(uint32_t facing, int64_t slice, int64_t tileU, int64_t tileV) {
		uint64_t key = facing;
		for (const int64_t place : {slice, tileU, tileV}) {
			if (place < -PLACE_BIAS || place >= PLACE_BIAS) return std::nullopt;
			key = (key << PLACE_BITS) | static_cast<uint64_t>(place + PLACE_BIAS);
		}
		return key;
	}

	TilePlace PlaceOfTile(uint64_t key) {
		const auto place = [key](uint32_t from) {
			return static_cast<int64_t>((key >> (from * PLACE_BITS)) & PLACE_MASK) - PLACE_BIAS;
		};
		return {static_cast<uint32_t>(key >> (3 * PLACE_BITS)), place(2), place(1), place(0)};
	}

	bool IsTileKey(uint64_t key) {
		return (key >> (3 * PLACE_BITS)) < FACINGS;
	}

	bool LeftOfEdge(double au, double av, double bu, double bv, double u, double v) {
		// Walked from its lower end whichever way it is asked, so both triangles
		// on an edge compute the same number.
		const bool turned = av > bv || (av == bv && au > bu);
		if (turned) {
			std::swap(au, bu);
			std::swap(av, bv);
		}
		const double side = (bu - au) * (v - av) - (bv - av) * (u - au);
		return (side >= 0.0) != turned;
	}

	bool Covers(const GridTriangle &triangle, double u, double v) {
		const size_t axisU = AcrossU(triangle.Plane.Axis), axisV = AcrossV(triangle.Plane.Axis);
		const auto &c = triangle.Corners;
		const bool first = LeftOfEdge(c[0][axisU], c[0][axisV], c[1][axisU], c[1][axisV], u, v);
		return first == LeftOfEdge(c[1][axisU], c[1][axisV], c[2][axisU], c[2][axisV], u, v) &&
			   first == LeftOfEdge(c[2][axisU], c[2][axisV], c[0][axisU], c[0][axisV], u, v);
	}

	GridPoint MaskSpace::ToGrid(const core::Vector3 &local) const {
		if (!World)
			return {
				static_cast<double>(local.X) * Scale.X,
				static_cast<double>(local.Y) * Scale.Y,
				static_cast<double>(local.Z) * Scale.Z
			};
		const core::Vector3 world = Frame.PointToWorldSpace(local);
		return {world.X + Origin[0], world.Y + Origin[1], world.Z + Origin[2]};
	}

	core::Vector3 MaskSpace::ToLocal(const GridPoint &grid) const {
		const core::Vector3 place{
			static_cast<float>(grid[0] - Origin[0]),
			static_cast<float>(grid[1] - Origin[1]),
			static_cast<float>(grid[2] - Origin[2])
		};
		return World ? Frame.PointToObjectSpace(place) : place / Scale;
	}

	GridPoint MaskSpace::NormalToGrid(const core::Vector3 &localNormal) const {
		// A normal goes through a stretch the other way than a point does.
		const core::Vector3 turned = World ? Frame.VectorToWorldSpace(localNormal) : localNormal / Scale;
		return {turned.X, turned.Y, turned.Z};
	}

	float
	ReadWeight(const SurfaceMaskLayer &layer, const FacingPlane &plane, double cell, double u, double v) {
		// How near the next slice a reading also looks there, in slices. The
		// normal a ray or a script brings differs a little from the triangle's
		// own, and so the depth at a cell does.
		constexpr double TOLERANCE = 0.25;
		// Past this many cells from the middle there is no tile, and no whole
		// number to turn the place into either. Not true of a place that is no number.
		constexpr double FARTHEST_CELL = 1e9;
		const double placeU = u / cell - 0.5, placeV = v / cell - 0.5;
		const double steepest = std::abs(plane.SlopeU) + std::abs(plane.SlopeV);
		if (!(std::abs(placeU) < FARTHEST_CELL && std::abs(placeV) < FARTHEST_CELL && steepest < 4.0 &&
			  std::abs(plane.Depth) < FARTHEST_CELL * cell))
			return 0.0f;
		const double lowU = std::floor(placeU), lowV = std::floor(placeV);
		const double shareU = placeU - lowU, shareV = placeV - lowV;
		const uint32_t facing = plane.Facing();
		double weight = 0.0;
		for (int step = 0; step < 4; step++) {
			const int right = step & 1, up = step >> 1;
			const double share = (right != 0 ? shareU : 1.0 - shareU) * (up != 0 ? shareV : 1.0 - shareV);
			if (share <= 0.0) continue;
			const int64_t cellU = static_cast<int64_t>(lowU) + right, cellV = static_cast<int64_t>(lowV) + up;
			const double depth =
				plane.DepthAt(
					(static_cast<double>(cellU) + 0.5) * cell, (static_cast<double>(cellV) + 0.5) * cell
				) /
				SliceDepth(cell);
			const double slice = std::floor(depth);
			uint8_t held = ReadCell(layer, facing, static_cast<int64_t>(slice), cellU, cellV);
			if (held == 0) {
				const double into = depth - slice;
				if (into < TOLERANCE) {
					held = ReadCell(layer, facing, static_cast<int64_t>(slice) - 1, cellU, cellV);
				} else if (into > 1.0 - TOLERANCE) {
					held = ReadCell(layer, facing, static_cast<int64_t>(slice) + 1, cellU, cellV);
				}
			}
			weight += share * held;
		}
		return static_cast<float>(weight);
	}

	void TileScratch::Raise(uint32_t facing, int64_t slice, int64_t cellU, int64_t cellV, uint8_t value) {
		const std::optional<uint64_t> key =
			TileKey(facing, slice, FloorDivide(cellU, MASK_TILE_CELLS), FloorDivide(cellV, MASK_TILE_CELLS));
		if (!key || value == 0) return;
		// Neighbouring cells mostly share a tile.
		if (*key != LastKey) {
			const auto [place, added] = Places.try_emplace(*key, static_cast<uint32_t>(Tiles.size()));
			if (added) {
				Order.push_back(*key);
				Tiles.emplace_back();
			}
			LastKey = *key;
			LastTile = place->second;
		}
		uint8_t &held = Tiles[LastTile].Weights[IndexInTile(cellU, cellV)];
		held = std::max(held, value);
	}

	void TileScratch::Take(std::vector<uint64_t> &keys, std::vector<MaskTile> &tiles) {
		keys = std::move(Order);
		std::ranges::sort(keys);
		tiles.resize(keys.size());
		for (size_t index = 0; index < keys.size(); index++)
			tiles[index] = Tiles[Places.at(keys[index])];
	}
}
