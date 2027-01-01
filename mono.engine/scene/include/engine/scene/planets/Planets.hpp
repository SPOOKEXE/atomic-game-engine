#pragma once

// Round bodies: which ones a world has, which way is up, and how hard they pull.
//
// Each `TerrainPlanet` under `Workspace.Terrain` is one body. Its ground is part of the
// world's one field (`TerrainVolume.hpp`), so digging, collision and rays work as on flat
// ground. A world without one is flat, with +Y up, and nothing here changes it.
//
// Places are metres from the world's zero in doubles, except where a name says `Local`:
// those are relative to the world's origin, as a `Transform` is.
//
// The plan is `docs/system-plans/PLAN-procedural-planets.md`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Instance.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The most round bodies of one world. More are left out, by the order of `PlanetsOf`.
	inline constexpr size_t MAXIMUM_PLANETS = 8;

	// Whether the land of a body can be known yet, as the authority of its world decided. Everybody
	// else follows that, so no two machines let a thing go on different ground.
	enum class PlanetLandState : uint8_t {
		// Its land is what its numbers and its map say. Whoever has not got that map waits for it.
		Known,
		// The authority waits for the map: the body has no ground at all.
		Awaited,
		// The map can never be read. The body is the ball of noise it is without one.
		Missing,
	};

	// One round body, a child of the Terrain.
	struct TerrainPlanet {
		// A baked map of its land, or empty for a ball of noise.
		core::Name Map = {};
		// What makes two planets of the same numbers different, in the bake and in all that
		// is finer than it.
		uint32_t Seed = 1;
		// Its middle, in metres from the world's zero. By default the world's zero lies on it.
		core::Vector3 Position{0.0f, -1'000'000.0f, 0.0f};
		// Metres from its middle to its zero height.
		float Radius = 1'000'000.0f;
		// Metres of its sea over its zero height. Only where it `HasSea`.
		float SeaLevel = 0.0f;
		// Metres per second squared at `Radius`. Falls with the square of the distance.
		float Gravity = 9.81f;
		// Metres that the highest land of a body without a map stands over its zero height.
		float Relief = 6'000.0f;
		// How thick the craters lie on a body without a map, 0 to 1. With any it is the ground of a moon:
		// dust, old lava in the lowest land of a large one, and a lump and no ball if it is small.
		float Craters = 0.0f;
		// Mean degrees Celsius at sea level.
		float Temperature = 15.0f;
		// What the bake makes the map from: the share of its surface that is land, for how many
		// million years its plates move, and how many there are.
		//@{
		float LandShare = 0.32f;
		float Age = 250.0f;
		uint32_t Plates = 28;
		//@}
		bool HasSea = true;
		bool HasAir = true;
		// Written by `StepPlanetWait` alone. What a world does is asked of `PlanetLandOf`.
		PlanetLandState LandState = PlanetLandState::Known;
		// Explicit padding.
		std::array<uint8_t, 1> Reserved{};

		bool operator==(const TerrainPlanet &) const = default;
	};

	// What its numbers may be.
	//@{
	inline constexpr std::array<float, 2> PLANET_PLACE{-130'000'000.0f, 130'000'000.0f};
	inline constexpr std::array<float, 2> PLANET_RADIUS{250.0f, 10'000'000.0f};
	inline constexpr std::array<float, 2> PLANET_SEA{-11'000.0f, 9'000.0f};
	inline constexpr std::array<float, 2> PLANET_GRAVITY{0.0f, 100.0f};
	inline constexpr std::array<float, 2> PLANET_RELIEF{0.0f, 20'000.0f};
	inline constexpr std::array<float, 2> PLANET_TEMPERATURE{-150.0f, 150.0f};
	inline constexpr std::array<float, 2> PLANET_AGE{0.0f, 500.0f};
	inline constexpr std::array<uint32_t, 2> PLANET_PLATES{2, 64};
	//@}
	// From this radius on a body with craters is a ball with plains of lava and rays of dust. A smaller
	// one is a lump.
	inline constexpr float PLANET_HEAVY = 20'000.0f;
	// The highest land and the deepest sea are at most this share of the radius away from it.
	inline constexpr float PLANET_RELIEF_SHARE = 0.2f;

	// A planet with every number in its range, those that are none being the default.
	TerrainPlanet SanitizedPlanet(TerrainPlanet planet);

	// Of all its numbers. Never zero.
	uint64_t PlanetSignature(const TerrainPlanet &planet);

	// Metres along x, y and z.
	using PlanetPlace = std::array<double, 3>;

	// The bodies of a world at one moment: small enough to copy into a job.
	struct PlanetSet {
		// One planet and where it is.
		struct Body {
			// From the world's zero, or from its origin in what `LocalPlanetsOf` gives.
			PlanetPlace Middle{};
			// Sanitized.
			TerrainPlanet Planet;
		};
		std::array<Body, MAXIMUM_PLANETS> Bodies{};
		size_t Count = 0;

		bool Any() const {
			return Count != 0;
		}
		std::span<const Body> All() const {
			return {Bodies.data(), Count};
		}
		// The body whose zero height is nearest to a place, or null in a flat world.
		const Body *Nearest(const PlanetPlace &place) const;
		// The way out of that body, of length one, and +Y in a flat world.
		core::Vector3 UpAt(const PlanetPlace &place) const;
		// Metres per second squared: the pull of all bodies together. Under the ground it falls
		// off to nothing at the middle. Without a body it is `flat`.
		core::Vector3 GravityAt(const PlanetPlace &place, const core::Vector3 &flat) const;
		// Metres over the zero height of the nearest body, or the place's Y in a flat world.
		double AltitudeAt(const PlanetPlace &place) const;
	};

	// The bodies of a world, sanitized and in an order every machine agrees on.
	//@{
	PlanetSet PlanetsOf(const ecs::Store &store);
	// With their middles relative to the world's origin, for whoever reads `Transform`s.
	PlanetSet LocalPlanetsOf(const ecs::Store &store);
	//@}

	// The way out of a body at a latitude and a longitude in degrees, of length one. North is +Y,
	// and longitude counts from +Z towards +X. Its last bits differ between machines.
	PlanetPlace PlanetWay(double latitude, double longitude);

	// The axis a wind turns about round a body, of length one: what the clouds drift by and what plants
	// lean from. A wind is told as on flat ground, over X and Z, and here X is east and Z is south where
	// the longitude is zero. At a place whose way out is `up` it blows along `axis` times `up`, and it
	// stands still at the two ends of the axis. No wind has the axis of one from the west.
	PlanetPlace PlanetWindAxis(double x, double z);

	// The component and the class. Called by the scene's own registration.
	//@{
	void RegisterTerrainPlanetComponent();
	void RegisterTerrainPlanetClass(ecs::ClassId instance);
	//@}
}
