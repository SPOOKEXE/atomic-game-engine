#pragma once

// How the cells of a planet's map lie on the ball: six faces of a cube, each cell as wide an
// angle as the next.
//
// Only for files that `CMakeLists.txt` compiles without fusing products, as `GroundNoise.hpp`
// says, whose way of keeping each file's copy its own it shares.
//
// @tier L7 · shared

#include <engine/core/TestHook.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace engine::scene::detail {
	ENGINE_TEST_HOOK(NarrowHeights, "test.planet-narrow-heights");

	// Each face's way out, the way its columns go and the way its rows go: those of the
	// faces of a cube picture.
	struct FaceAxes {
		std::array<int32_t, 3> Out, Right, Down;
	};
	inline constexpr std::array<FaceAxes, PlanetMap::FACES> FACE_AXES{{
		{{1, 0, 0}, {0, 0, -1}, {0, -1, 0}},
		{{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
		{{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},
		{{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
		{{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},
		{{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}},
	}};

	namespace {
		[[maybe_unused]] double Dot(const std::array<int32_t, 3> &axis, const PlanetPlace &way) {
			return axis[0] * way[0] + axis[1] * way[1] + axis[2] * way[2];
		}
		[[maybe_unused]] double Dot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		[[maybe_unused]] PlanetPlace Unit(const PlanetPlace &way) {
			const double length = std::sqrt(Dot(way, way));
			return {way[0] / length, way[1] / length, way[2] / length};
		}

		// The angle whose tangent this is, for tangents of about one and less, to 2e-11.
		[[maybe_unused]] double AngleOf(double tangent) {
			// Half the angle, where a short series is enough.
			const double half = tangent / (1.0 + std::sqrt(1.0 + tangent * tangent)), at = half * half;
			const double series =
				0.9999999999661107 +
				at * (-0.3333333151567854 +
					  at * (0.19999840174302363 +
							at * (-0.14280409257423843 +
								  at * (0.11026276090174333 +
										at * (-0.08378054356199918 + at * 0.04547584360557167)))));
			return 2.0 * half * series;
		}
		// The tangent of an angle of up to an eighth of a turn.
		[[maybe_unused]] double TangentOf(double angle) {
			const double at = angle * angle;
			double sine = 1.0, cosine = 1.0;
			for (int term = 18; term >= 2; term -= 2) {
				sine = 1.0 - sine * at / (term * (term + 1));
				cosine = 1.0 - cosine * at / (term * (term - 1));
			}
			return angle * sine / cosine;
		}

		// The tangent of the angle of each column's middle, or each row's.
		[[maybe_unused]] std::vector<double> ColumnTangents(uint32_t side) {
			std::vector<double> tangents(side);
			// From the middle outwards, so that both halves are the same bits.
			for (uint32_t column = side / 2; column < side; ++column) {
				const double angle = ((column + 0.5) / side - 0.5) * (0.5 * std::numbers::pi);
				tangents[column] = TangentOf(angle);
				tangents[side - 1 - column] = -tangents[column];
			}
			return tangents;
		}

		// The face a way goes out through. Where it goes through an edge, the first of them.
		[[maybe_unused]] uint32_t FaceOf(const PlanetPlace &way) {
			const double x = std::abs(way[0]), y = std::abs(way[1]), z = std::abs(way[2]);
			const uint32_t axis = x >= y && x >= z ? 0u : y >= z ? 1u : 2u;
			return axis * 2 + (way[axis] < 0.0 ? 1u : 0u);
		}

		// How far a cell reaches, in cells of the middle of a face, where they are widest. At this
		// radius the weights of a level row of cells add up alike wherever one stands between
		// them, so a slope has no ripple in it.
		constexpr double REACH = 1.761;

		// The ways of `PlanetCell::Fold`, by the axes of a face.
		constexpr size_t FOLDS = 32;
		struct FoldWay {
			double Right, Down;
		};
		[[maybe_unused]] const std::array<FoldWay, FOLDS> &FoldWays() {
			static const std::array<FoldWay, FOLDS> ways = [] {
				std::array<FoldWay, FOLDS> made{};
				for (size_t index = 0; index < FOLDS; ++index) {
					// Half a turn, by the tangent of half the angle.
					const double half = 0.5 * std::numbers::pi * double(index) / FOLDS;
					// Past an eighth of a turn by its rest to a quarter.
					const bool past = index > FOLDS / 2;
					const double tangent = TangentOf(past ? 0.5 * std::numbers::pi - half : half);
					const double under = 1.0 + tangent * tangent;
					made[index] = {
						(past ? tangent * tangent - 1.0 : 1.0 - tangent * tangent) / under,
						2.0 * tangent / under
					};
				}
				return made;
			}();
			return ways;
		}
	}
}
