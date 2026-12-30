#pragma once

// Pictures of a planet's map drawn on the CPU, to judge a bake by and not for a player.
//
// @tier tool

#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace planetbake {
	// Red, green, blue and alpha, the top row first.
	struct Picture {
		uint32_t Width = 0, Height = 0;
		std::vector<std::byte> Pixels;
	};

	// What a globe shows.
	enum class Layer : uint8_t { Land, Plates, Age, Uplift, Moisture, Flow };
	inline constexpr std::array<Layer, 6> LAYERS{
		Layer::Land, Layer::Plates, Layer::Age, Layer::Uplift, Layer::Moisture, Layer::Flow
	};
	const char *Describe(Layer layer);

	// The eight views of the plan: the middle of the picture is the place under the eye.
	struct View {
		std::string_view Name;
		// Degrees.
		double Latitude, Longitude;
	};
	inline constexpr std::array<View, 8> VIEWS{{
		{"N", 90.0, 0.0},
		{"S", -90.0, 0.0},
		{"E", 0.0, 90.0},
		{"W", 0.0, -90.0},
		{"NE", 45.0, 0.0},
		{"SE", -45.0, 0.0},
		{"NW", 45.0, 180.0},
		{"SW", -45.0, 180.0},
	}};

	// The way out at a latitude and a longitude, the longitude counted from +Z towards +X.
	engine::scene::PlanetPlace WayAt(double latitude, double longitude);

	// The ball from 2.5 radii up, the sun a little beside the eye.
	//
	// @param ground With a map, whose cells are what is drawn: nothing finer would show.
	// @param layers What the bake was made with, for the layers that are not of the map.
	Picture DrawGlobe(
		const engine::scene::PlanetGround &ground,
		const engine::scene::PlanetBakeLayers &layers,
		const View &view,
		Layer layer,
		uint32_t side
	);

	// How high the land lies and what covers it, belt by belt, in a few lines.
	std::string Outline(const engine::scene::PlanetMap &map);

	// How a place is looked at from the air.
	struct Flight {
		// Degrees; `Heading` from north to east, `Pitch` below level.
		double Latitude = 0.0, Longitude = 0.0, Heading = 0.0, Pitch = 20.0;
		// Metres over the ground or the sea, whichever is higher there.
		double Up = 100.0;
		double FieldOfView = 60.0;
		// Degrees that the sun stands over the horizon, on the left hand.
		double Sun = 28.0;
	};
	// Places of a map worth a look, each from near the ground and from some way up: its highest
	// summit, its steepest coast, a level one, its deepest lake, a desert and its largest river.
	struct Stop {
		std::string Name;
		Flight From;
	};
	std::vector<Stop> Tour(const engine::scene::PlanetMap &map);

	// The ground as it is walked on, with all that is finer than the map.
	Picture DrawFlight(
		const engine::scene::PlanetGround &ground, const Flight &flight, uint32_t width, uint32_t height
	);
}
