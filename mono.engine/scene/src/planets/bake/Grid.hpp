#pragma once

// The cells of a map at one size, for whatever runs over all of them many times.
//
// @tier L7 · shared

#include "BakeMath.hpp"

#include <vector>

namespace engine::scene::bake {
	class Grid {
		// Calls `with` for the cell at a place and how far right and down of its middle that is,
		// in cells.
		template <class F> auto Find(const Vec &way, F &&with) const {
			const PlanetPlace at = Place(way);
			const uint32_t face = FaceOf(at);
			const FaceAxes &axes = FACE_AXES[face];
			const double out = detail::Dot(axes.Out, at);
			const auto place = [&](const std::array<int32_t, 3> &axis) {
				return (AngleOf(detail::Dot(axis, at) / out) * (2.0 / std::numbers::pi) + 0.5) * Side;
			};
			const double x = place(axes.Right), y = place(axes.Down);
			const double column = std::clamp(std::floor(x), 0.0, Side - 1.0);
			const double row = std::clamp(std::floor(y), 0.0, Side - 1.0);
			return with(
				std::clamp(x - column - 0.5, -0.5, 0.5),
				std::clamp(y - row - 0.5, -0.5, 0.5),
				(face * Side + uint32_t(row)) * Side + uint32_t(column)
			);
		}

	  public:
		explicit Grid(uint32_t side)
			: Side(side), Count(size_t(6) * side * side), Tangents(ColumnTangents(side)) {
			Offsets = {
				1,
				-1,
				int32_t(side),
				-int32_t(side),
				int32_t(side) + 1,
				int32_t(side) - 1,
				-int32_t(side) + 1,
				-int32_t(side) - 1
			};
		}

		uint32_t Side;
		size_t Count;
		std::vector<double> Tangents;

		Vec WayOf(size_t cell) const {
			const size_t face = cell / (size_t(Side) * Side), in = cell % (size_t(Side) * Side);
			const FaceAxes &axes = FACE_AXES[face];
			const double right = Tangents[in % Side], down = Tangents[in / Side];
			const auto part = [&](size_t axis) {
				return axes.Out[axis] + axes.Right[axis] * right + axes.Down[axis] * down;
			};
			return Unit(Vec{part(0), part(1), part(2)});
		}
		// `PlanetMap::Beside`, quicker away from the edges. All but the corners have eight.
		uint32_t Beside(uint32_t cell, uint32_t way) const {
			const uint32_t in = cell % (Side * Side), x = in % Side, y = in / Side;
			if (x - 1u < Side - 2u && y - 1u < Side - 2u) return cell + uint32_t(Offsets[way]);
			return PlanetMap::Beside(Side, cell, way);
		}
		// Whether a cell lies at an edge of its face.
		bool AtEdge(uint32_t cell) const {
			const uint32_t in = cell % (Side * Side), x = in % Side, y = in / Side;
			return !(x - 1u < Side - 2u && y - 1u < Side - 2u);
		}
		// How far it is to the cell beside, as an angle.
		double Far(uint32_t cell, uint32_t way) const {
			const uint32_t in = cell % (Side * Side);
			const double x = Tangents[in % Side], y = Tangents[in / Side];
			const double wide = 1.0 + x * x, high = 1.0 + y * y, out = wide + y * y;
			const double by = 0.5 * std::numbers::pi / Side / out;
			if (way < 2) return by * wide * std::sqrt(high);
			if (way < 4) return by * high * std::sqrt(wide);
			const double skew = way == 4 || way == 7 ? -2.0 : 2.0;
			return by * std::sqrt(wide * wide * high + high * high * wide + skew * x * y * wide * high);
		}
		// Of a ball of radius one.
		double AreaOf(uint32_t cell) const {
			const uint32_t in = cell % (Side * Side);
			const double x = Tangents[in % Side], y = Tangents[in / Side];
			const double out = 1.0 + x * x + y * y, by = 0.5 * std::numbers::pi / Side;
			return by * by * (1.0 + x * x) * (1.0 + y * y) / (out * std::sqrt(out));
		}
		// The cell of a grid with half as many a side that a cell lies in, and those to its sides,
		// for smoothing between them: by 9, 3, 3 and 1 of 16.
		std::array<uint32_t, 4> Over(uint32_t cell) const {
			const uint32_t half = Side / 2, face = cell / (Side * Side), in = cell % (Side * Side);
			const uint32_t x = in % Side, y = in / Side;
			const uint32_t own = (face * half + y / 2) * half + x / 2;
			const uint32_t across = x % 2 != 0 ? 0u : 1u, along = y % 2 != 0 ? 2u : 3u;
			const uint32_t slant = along == 2 ? (across == 0 ? 4u : 5u) : (across == 0 ? 6u : 7u);
			const uint32_t beside = PlanetMap::Beside(half, own, across),
						   below = PlanetMap::Beside(half, own, along);
			const uint32_t corner = PlanetMap::Beside(half, own, slant);
			return {own, beside, below, corner == PlanetMap::NO_CELL ? own : corner};
		}
		uint32_t CellAt(const Vec &way) const {
			return Find(way, [](double, double, uint32_t cell) { return cell; });
		}
		// A value at any place, straight between the cells round it.
		template <class T> double Between(const std::vector<T> &of, const Vec &way) const {
			return Find(way, [&](double x, double y, uint32_t cell) {
				const uint32_t across = x < 0.0 ? 1u : 0u, along = y < 0.0 ? 3u : 2u;
				const uint32_t slant = y < 0.0 ? 7u - (1u - across) : 5u - (1u - across);
				const double shareX = std::abs(x), shareY = std::abs(y);
				const auto at = [&](uint32_t to) {
					const uint32_t beside = PlanetMap::Beside(Side, cell, to);
					return double(of[beside == PlanetMap::NO_CELL ? cell : beside]);
				};
				return Mix(
					Mix(double(of[cell]), at(across), shareX), Mix(at(along), at(slant), shareX), shareY
				);
			});
		}
		// A value of the coarser grid at a cell.
		template <class T> double Widened(const std::vector<T> &of, uint32_t cell) const {
			const std::array<uint32_t, 4> over = Over(cell);
			return (9.0 * double(of[over[0]]) + 3.0 * double(of[over[1]]) + 3.0 * double(of[over[2]]) +
					double(of[over[3]])) /
				   16.0;
		}

	  private:
		std::array<int32_t, 8> Offsets{};
	};
}
