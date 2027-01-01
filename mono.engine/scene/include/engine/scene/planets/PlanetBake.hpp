#pragma once

// Makes the map of a round body: plates that drift, meet and part for some hundred million
// years, the climate their land gives, the valleys its rain cuts, and the rivers and lakes
// that are left.
//
// It is work for a tool, a server or Studio, with all workers, and never for a tick. The
// same numbers give the same map with one worker and with many.
//
// The plates are after Cortial, Peytavie, Galin and Guerin, "Procedural Tectonic Planets"
// (2019). They are worked out on a ball of Earth's size, whatever the planet's own is.
//
// @tier L7 · shared

#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace engine::scene {
	// What a bake does, in this order.
	enum class PlanetBakeStep : uint8_t {
		Plates,
		Shape,
		Climate,
		Rain,
		Water,
	};
	inline constexpr size_t PLANET_BAKE_STEPS = 5;
	// How many places the plates are worked out at. Another number gives another planet of the same
	// seed, so it does not follow the side of the map.
	inline constexpr uint32_t PLANET_BAKE_PLACES = 100'000;
	// "plates", "shape" and so on.
	const char *Describe(PlanetBakeStep step);

	// What a bake was made with on its way, by cell of its map, for a picture to look at.
	struct PlanetBakeLayers {
		std::vector<uint8_t> Plate;
		// Million years since the crust was made, for the sea's, or since it was last folded.
		std::vector<float> Age;
		// Metres that the plates alone gave.
		std::vector<float> Uplift;
	};

	// What a bake took and what came out of it.
	struct PlanetBakeReport {
		std::array<double, PLANET_BAKE_STEPS> Seconds{};
		// Of the area.
		double LandShare = 0.0;
		size_t Lakes = 0;
		// How many of them have no way out.
		size_t SaltLakes = 0;
		// Metres over the zero height.
		double Highest = 0.0, Lowest = 0.0;
		// Filled when `PlanetBakeOptions::KeepLayers`.
		PlanetBakeLayers Layers;
	};

	// How fine a bake is, and how its caller follows and stops it.
	struct PlanetBakeOptions {
		// Cells along a face of the map. A quick look takes 256 or 512.
		uint32_t Side = 2048;
		// Instead of `PLANET_BAKE_PLACES`, or zero. Fewer are faster.
		uint32_t Samples = 0;
		bool KeepLayers = false;
		// Set by another thread to end the bake soon. May be null.
		const std::atomic<bool> *Stop = nullptr;
		// Told on the calling thread which step runs, and 0 to 1 how much of it is done.
		std::function<void(PlanetBakeStep step, float share)> Progress;
	};

	// @param planet Its seed, size, sea, temperature, share of land, age and plates.
	// @param report Filled when it is not null.
	// @return Null when it was stopped.
	std::shared_ptr<const PlanetMap> BakePlanet(
		const TerrainPlanet &planet, const PlanetBakeOptions &options = {}, PlanetBakeReport *report = nullptr
	);
}
