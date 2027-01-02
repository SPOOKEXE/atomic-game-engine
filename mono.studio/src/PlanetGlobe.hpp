#pragma once

// A round body as a small globe drawn on the CPU: what the Planet panel shows of a map before
// and after it is baked. It asks for no window, no device and no world.
//
// @tier L12 · client

#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetBiomes.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace studio {
	enum class GlobeLayer : uint8_t { Height, Plates, Climate, Biomes, Flow };
	inline constexpr std::array<GlobeLayer, 5> GLOBE_LAYERS{
		GlobeLayer::Height, GlobeLayer::Plates, GlobeLayer::Climate, GlobeLayer::Biomes, GlobeLayer::Flow
	};
	const char *Describe(GlobeLayer layer);

	// What is known of one square of the globe.
	struct GlobeCell {
		static constexpr uint8_t NONE = 255;
		// Metres over the zero height, and mean degrees Celsius.
		float Height = 0.0f, Temperature = 0.0f;
		// How the land leans, for the light: 127 is as steep as is shown.
		std::array<int8_t, 3> Lean{};
		// Of 255, as in `PlanetCell`.
		uint8_t Moisture = 0;
		// The one with the largest share, or `NONE` under water.
		uint8_t Biome = NONE;
		uint8_t Plate = NONE;
		// As `PlanetMap::FlowOf` reads it, the largest in the square.
		uint8_t Flow = 0;
		bool Sea = false, Lake = false;
	};

	struct PlanetGlobe {
		// Squares along each of the six faces, which lie as a map's do.
		uint32_t Side = 0;
		std::vector<GlobeCell> Cells;
		float Radius = 0.0f, SeaLevel = 0.0f, Lowest = 0.0f, Highest = 0.0f;
		// What a ball of noise or a map from a file cannot tell.
		//@{
		bool HasPlates = false;
		bool HasFlow = false;
		//@}
		// Of the surface, and of the land.
		//@{
		float LandShare = 0.0f;
		std::array<float, engine::scene::PLANET_BIOMES> BiomeShares{};
		//@}

		bool Shows(GlobeLayer layer) const {
			return layer == GlobeLayer::Plates ? HasPlates : layer != GlobeLayer::Flow || HasFlow;
		}
		const GlobeCell &At(const engine::scene::PlanetPlace &way) const;
	};

	inline constexpr uint32_t GLOBE_SIDE = 512;

	// Looks at a body from all sides, with all workers.
	//
	// @param layers What its bake was made with, or empty.
	// @param stop   Ends it soon when set. May be null.
	// @return Null when it was stopped.
	std::shared_ptr<const PlanetGlobe> MakeGlobe(
		const engine::scene::PlanetGround &ground,
		const engine::scene::PlanetBakeLayers &layers = {},
		uint32_t side = GLOBE_SIDE,
		const std::atomic<bool> *stop = nullptr
	);

	// From where a globe is seen.
	struct GlobeView {
		// Radians, the first from +Z towards +X and the second up.
		float Orbit = 0.0f, Tip = 0.0f;
		// 1 shows all of the ball.
		float Near = 1.0f;
	};

	// Draws it into `pixels`, red, green, blue and alpha, `side` rows of `side`. What is beside
	// the ball is clear.
	//
	// @param fine Four looks a pixel, for a globe that is not being turned.
	void DrawGlobe(
		const PlanetGlobe &globe,
		const GlobeView &view,
		GlobeLayer layer,
		uint32_t side,
		bool fine,
		std::span<std::byte> pixels
	);

	// The place under a point of that picture, each from 0 to 1, or none beside the ball.
	std::optional<engine::scene::PlanetPlace> GlobePlaceAt(const GlobeView &view, float x, float y);
	// "41.2 N 13.0 E  812 m  14 C  Meadow".
	std::string DescribePlace(const PlanetGlobe &globe, const engine::scene::PlanetPlace &way);

	// Colours, red in the lowest byte: a biome by its place in the table, and any square in a layer
	// before light falls on it.
	//@{
	uint32_t BiomeColour(size_t biome);
	uint32_t CellColour(const PlanetGlobe &globe, const GlobeCell &cell, GlobeLayer layer);
	//@}
}
