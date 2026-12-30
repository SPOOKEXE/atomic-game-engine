// See `engine/scene/planets/PlanetFaces.hpp`. One of the files `CMakeLists.txt` compiles without
// fusing products.

#include "PlanetGrid.hpp"

#include <engine/scene/planets/PlanetFaces.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	using namespace detail;

	static_assert(PLANET_FACES == PlanetMap::FACES);

	PlanetFacePlace PlanetFaceAt(const PlanetPlace &way) {
		const uint32_t face = FaceOf(way);
		const FaceAxes &axes = FACE_AXES[face];
		const double out = Dot(axes.Out, way);
		if (!(out > 0.0)) return {};
		const auto place = [&](const std::array<int32_t, 3> &axis) {
			return std::clamp(AngleOf(Dot(axis, way) / out) * (2.0 / std::numbers::pi) + 0.5, 0.0, 1.0);
		};
		return {face, place(axes.Right), place(axes.Down)};
	}

	namespace {
		double TangentAt(double place) {
			return TangentOf((place - 0.5) * (0.5 * std::numbers::pi));
		}
	}

	PlanetPlace PlanetWayAt(const PlanetFacePlace &place) {
		const FaceAxes &axes = FACE_AXES[place.Face % PLANET_FACES];
		const double right = TangentAt(place.Across), down = TangentAt(place.Down);
		PlanetPlace way;
		for (size_t axis = 0; axis < 3; ++axis)
			way[axis] = axes.Out[axis] + axes.Right[axis] * right + axes.Down[axis] * down;
		return Unit(way);
	}

	double PlanetAreaAt(const PlanetFacePlace &place) {
		const double right = TangentAt(place.Across), down = TangentAt(place.Down);
		const double under = 1.0 + right * right + down * down;
		return (1.0 + right * right) * (1.0 + down * down) / (under * std::sqrt(under));
	}

	PlanetFaceAxes PlanetFaceAxesOf(uint32_t face) {
		const FaceAxes &axes = FACE_AXES[face % PLANET_FACES];
		return {axes.Right, axes.Down};
	}
}
