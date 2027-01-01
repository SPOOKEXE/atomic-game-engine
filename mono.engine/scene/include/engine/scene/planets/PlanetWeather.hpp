#pragma once

// The weather round a planet at one place, without a graphics card: what clouds stand over it, and
// what they drop.
//
// A server and a script ask here, and the clouds that are drawn are painted from the same numbers:
// `planet-cloud-cover.comp` is `CoverAt`, `planet-cloud-noise.comp` is the noise and `PlanetCloudRain`
// in `planet-cloud-field.glsl` is the rest of `At`. A change to one is a change to the other, and
// `engine.render.planetclouds` holds them side by side.
//
// All follows from the planet, its cloud and `Environment::CloudTime`, which is the server's clock, with
// the same bits on every machine.
//
// @tier L7 · shared

#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace engine::scene {
	inline constexpr size_t PLANET_STORMS = 28;
	// Texels along a side of the picture of the weather, and seconds from one to the next.
	inline constexpr uint32_t PLANET_CLOUD_SIDE = 512;
	inline constexpr double PLANET_CLOUD_STEP = 8.0;
	// Texels along a side of the picture of what clouds ask of the land.
	inline constexpr uint32_t PLANET_CLOUD_CLIMATE_SIDE = 128;
	// What the wettest cloud drops at a `CloudRain::Strength` of one, in millimetres of water an hour.
	inline constexpr float PLANET_RAIN_MILLIMETRES_PER_HOUR = 60.0f;
	// Degrees Celsius: all of it is snow below the first, and rain above the second.
	inline constexpr std::array<float, 2> PLANET_SNOW_CELSIUS{0.0f, 2.5f};
	// How much of what would rain comes down as snow, for cold air holds little.
	inline constexpr float PLANET_SNOW_SHARE = 0.2f;

	// Metres over the zero height where the air of a planet ends, zero for one without air.
	double PlanetAirTop(const Environment &environment, const TerrainPlanet &planet);

	// Where the clouds of a planet lie, in metres over its zero height.
	struct PlanetCloudHeights {
		// What the usual heights and widths shrink by where the air is low.
		double Scale = 1.0;
		double Base = 0.0;
		// How thick fair weather clouds are, and the highest top.
		double Thick = 0.0, Top = 0.0;
	};
	PlanetCloudHeights PlanetCloudHeightsOf(const Environment &environment, const TerrainPlanet &planet);

	// Metres of a tile of each size of noise. None is a whole multiple of another.
	std::array<double, 4> PlanetCloudTiles(const Environment &environment, const PlanetCloudHeights &heights);

	// The wind that carries the weather round the body: the axis it turns about, and by how much in a
	// second. Along X is east, and along Y south where the longitude is zero.
	struct PlanetWind {
		PlanetPlace Axis{0.0, 1.0, 0.0};
		double Rate = 0.0;
	};
	PlanetWind PlanetWindOf(const Environment &environment, const TerrainPlanet &planet);

	// Three columns that turn a way of the frame the wind carries to the planet's.
	using PlanetTurn = std::array<PlanetPlace, 3>;
	PlanetTurn PlanetTurned(const PlanetWind &wind, double seconds);

	// What the weather of a whole planet is painted from: `Pass` in `planet-cloud-cover.comp`.
	struct PlanetCloudCover {
		PlanetTurn Back{};
		// How far the weather has changed, in lumps of its largest noise.
		PlanetPlace Change{};
		// A number of 24 bits.
		uint32_t Salt = 0;
		// The share of the sky that is asked for, and how much taller than fair weather all stands.
		float Asked = 0.5f, Taller = 0.0f;
		// One storm that turns round its middle.
		struct Storm {
			// The middle in the weather's frame.
			PlanetPlace At{};
			// Its width as an angle, how strong it is, which way it winds and how open its eye is.
			double Wide = 0.0, Strength = 0.0, Winds = 1.0, Eye = 0.0;
		};
		std::array<Storm, PLANET_STORMS> Storms{};
	};
	PlanetCloudCover
	PlanetCloudCoverOf(const Environment &environment, const TerrainPlanet &planet, double seconds);

	// A texel of the climate as clouds want it: how wet it is, how much the land lifts the wind and
	// whether it is sea, each 0 to 255.
	struct PlanetCloudClimate {
		uint8_t Moisture = 128, Lift = 0, Sea = 0, Whole = 255;
	};
	// @param way Through the middle of a texel of a picture of `PLANET_CLOUD_CLIMATE_SIDE`.
	// @threadsafe
	PlanetCloudClimate PlanetCloudClimateAt(const PlanetGround &ground, const PlanetPlace &way);

	// The weather over one place.
	struct PlanetWeatherAt {
		// The share of the sky that is clouded some kilometres round it, and how tall those stand.
		float Cover = 0.0f, Tall = 0.0f;
		// How much of a cloud stands over the place itself, 0 to 1.
		float Cloud = 0.0f;
		// What reaches the place, in millimetres of water an hour.
		//@{
		float RainMillimetresPerHour = 0.0f;
		float SnowMillimetresPerHour = 0.0f;
		//@}

		float MillimetresPerHour() const {
			return RainMillimetresPerHour + SnowMillimetresPerHour;
		}
		bool operator==(const PlanetWeatherAt &) const = default;
	};

	// Whether the clouds of a world go round its planets.
	bool HasPlanetClouds(const Environment &environment);

	// The weather of one planet at one moment. A place takes some microseconds, and what lies near it is
	// kept, so that many places side by side take less.
	class PlanetWeather {
	  public:
		// @param land Of `planet`, or null for one that is alike everywhere.
		// @return Nothing without air or without clouds that go round planets.
		static std::optional<PlanetWeather>
		Of(const Environment &environment,
		   const TerrainPlanet &planet,
		   std::shared_ptr<const PlanetGround> land);

		// @param way      From the middle to the place, of length one.
		// @param altitude Metres over the zero height. Nothing falls over the clouds.
		// @threadsafe
		PlanetWeatherAt At(const PlanetPlace &way, double altitude) const;

	  private:
		struct Texel {
			// The last is the root of what it may drop.
			float Share = 0.0f, Tall = 0.0f, Rain = 0.0f;
		};
		// A texel of the picture that is drawn, by its place in it. Past an edge it is one of the next face.
		Texel CoverAt(uint32_t face, int32_t column, int32_t row) const;

		std::shared_ptr<const PlanetGround> Land;
		// arch-waiver ecs-copy: of one moment, as the rest here that was worked out from it. A later row
		// makes another weather.
		TerrainPlanet Planet;
		PlanetCloudHeights Heights;
		std::array<double, 4> Tiles{};
		PlanetCloudCover Cover;
		// The frame of the wind now, where `Cover` has that of the picture's moment.
		PlanetTurn Turned{};
		double Strength = 0.0;
		// Of all that the picture is painted from.
		uint64_t Key = 0;
	};
}
