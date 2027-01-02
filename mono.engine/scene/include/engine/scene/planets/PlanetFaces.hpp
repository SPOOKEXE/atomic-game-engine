#pragma once

// The ball cut into six faces of a cube, for whoever names squares of its ground.
//
// These are the faces of `PlanetMap`: each step along one is as wide an angle as the next. A
// step is widest in the middle of a face, and `AreaAt` tells how much less ground a square
// covers elsewhere, at least 0.707 of it. All of it gives the same bits on every machine.
//
// @tier L7 · shared

#include <engine/scene/planets/Planets.hpp>

#include <array>
#include <cstdint>

namespace engine::scene {
	inline constexpr uint32_t PLANET_FACES = 6;

	// A place on a face: how far along its columns and its rows, each from 0 to 1.
	struct PlanetFacePlace {
		uint32_t Face = 0;
		double Across = 0.5, Down = 0.5;
	};

	// @param way Of length one.
	// @threadsafe
	PlanetFacePlace PlanetFaceAt(const PlanetPlace &way);
	// The way to a place on a face, of length one.
	// @threadsafe
	PlanetPlace PlanetWayAt(const PlanetFacePlace &place);
	// The same in two steps, for whoever has many places in rows: the first is most of the work, and
	// one of it serves a whole column or row.
	//
	// @param place `Across` or `Down` of a place.
	// @threadsafe
	//@{
	double PlanetTangentAt(double place);
	PlanetPlace PlanetWayBetween(uint32_t face, double across, double down);
	//@}
	// The ground a small square covers there, as a share of what one in the middle of a face does.
	// @threadsafe
	double PlanetAreaAt(const PlanetFacePlace &place);

	// The ways its columns and its rows go in the middle of a face.
	struct PlanetFaceAxes {
		std::array<int32_t, 3> Right{}, Down{};
	};
	PlanetFaceAxes PlanetFaceAxesOf(uint32_t face);
}
