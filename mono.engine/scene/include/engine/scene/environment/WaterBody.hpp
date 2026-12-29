#pragma once

// Authored water: the `WaterBody`, `WaterPoint`, `WaterSource` and `Buoyancy`
// instances, and the `WaterTile` rows the authority sends a simulated body in.
//
// A `WaterBody` stands at its position: X and Z are the middle of the surface
// and Y is the surface at rest when `Level` is zero. A `Box` stands at the middle of
// its water instead, as a part does. Its waves are a sum of
// moving waves that `engine::water` evaluates for physics and `engine-water.glsl`
// evaluates for the picture. Only the definition is here. Nothing in this header
// computes water, and no row holds a device value.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// What the surface covers.
	enum class WaterShape : uint8_t {
		// Everywhere. `Size` X and Z are the box `ShoreWaves` looks for a shore in, and
		// nothing else reads them.
		Ocean,
		// `Size` X by Z, turned with the body.
		Rectangle,
		// The ellipse inside that rectangle.
		Ellipse,
		// A channel through the `WaterPoint` children, in child order.
		River,
		// Whatever is let into a box of `Size`, stepped as shallow water over the
		// ground there. `WaterCells` has its settings.
		Simulated,
		// Every river and pond of the smooth ground, as `SmoothTerrain::RiverCatchment`
		// makes them. The ground says where they are and how high they stand, so
		// `Size`, `Level` and the body's own place are not read.
		Terrain,
		// A box of `Size` with a top, sides and a bottom, open to the air all round. The body
		// stands in the middle of it, not at its surface, and only its turn about Y counts.
		Box,
	};

	// Where the waves come from.
	enum class WaterWaveModel : uint8_t {
		// A flat surface.
		Calm,
		// One authored swell of `Height` and `Length`, spread over a few waves.
		Swell,
		// A JONSWAP wind sea sampled at fixed wavelengths up to `Length`, sized
		// by the weather's wind over the body, or `WindSpeed` without weather.
		WindSea,
	};

	// Waves one body may sum. The shader's array has this many.
	inline constexpr int32_t MAX_WATER_WAVES = 16;
	// `WaterPoint` children one river reads.
	inline constexpr int32_t MAX_WATER_POINTS = 128;

	// The change of `WaterBody::Displaced` worth writing, and so worth sending.
	inline constexpr float WATER_DISPLACED_STEP = 0.005f;

	// A body of water: where it is, how deep, and how it pushes.
	//
	// @since v0.28
	struct WaterBody {
		// Metres across (X, Z) and from the surface at rest down to the bed (Y).
		core::Vector3 Size{64.0f, 8.0f, 64.0f};
		// Current in metres per second, in world axes. A river adds it to the
		// flow along its channel.
		core::Vector3 Flow;
		// Metres the surface stands above the body's position. Rain, inflow and
		// overflow move it when `WaterBalance::Dynamic` is set.
		float Level = 0.0f;
		// Metres the bodies floating in it raise it by. The water step writes it
		// when it has moved by `WATER_DISPLACED_STEP`, so a client agrees.
		float Displaced = 0.0f;
		// Kilograms per cubic metre: 1000 for fresh water, 1025 for the sea.
		float Density = 1000.0f;
		// Drag coefficient of a body moving through the water, against its
		// frontal area. A box is near 1.
		float FormDrag = 1.0f;
		// Share of a submerged body's relative speed lost per second to
		// friction and small waves, at any speed.
		float LinearDrag = 0.6f;
		// The same for its spin.
		float AngularDrag = 1.2f;
		// Metres over which waves fade out toward the edge of a `Rectangle` or
		// an `Ellipse`.
		float ShoreFade = 4.0f;
		WaterShape Shape = WaterShape::Rectangle;
		bool Enabled = true;
		// Whether the ground in an `Ocean`'s box of `Size` X by Z bends, slows and breaks
		// its waves, and they run up the shore.
		bool ShoreWaves = false;
		// Whether that box goes along with whoever looks instead of standing at the body, for a
		// coast longer than one box. Each machine has its own.
		bool ShoreFollowsViewer = false;
	};

	// The waves on a `WaterBody`.
	//
	// @since v0.28
	struct WaterWaves {
		// Metres from trough to crest of the highest third of the waves
		// (significant height). Read by `Swell`; `WindSea` works it out.
		float Height = 0.3f;
		// Metres between crests of the longest wave.
		float Length = 12.0f;
		// The way the waves travel, in degrees from +X toward +Z.
		float Direction = 30.0f;
		// Degrees either side of `Direction` a `Swell`'s waves fan out over. Much under
		// this the crests join into rows as straight as ribbed cloth.
		float Spread = 45.0f;
		// 0 is a rounded surface and 1 crests as sharp as water holds.
		float Steepness = 0.6f;
		// Metres per second at 10 m, for `WindSea` without weather.
		float WindSpeed = 6.0f;
		// Kilometres of open water the wind has blown over.
		float Fetch = 5.0f;
		// Multiplies the weather's wind before `WindSea` reads it.
		float WindInfluence = 1.0f;
		uint32_t Seed = 1;
		// Waves summed, 1 to `MAX_WATER_WAVES`. With 8 the few crests line up and a sea
		// seen from above looks like ribbed cloth.
		int32_t Count = 12;
		WaterWaveModel Model = WaterWaveModel::Swell;
		uint8_t Reserved[3] = {};
	};

	// What fills and empties a `WaterBody`.
	//
	// @since v0.28
	struct WaterBalance {
		// Land draining into the body, in square metres. Rain on it arrives too.
		float Catchment = 0.0f;
		// Cubic metres a second from springs, less what is drawn off.
		float Inflow = 0.0f;
		// Millimetres an hour lost to dry air at 20 °C.
		float Evaporation = 0.0f;
		// Levels, in metres over the body's position, the surface stays between.
		// Water above the first runs off at once.
		//@{
		float OverflowLevel = 1.0f;
		float LowestLevel = -4.0f;
		//@}
		// Whether any of this happens. Off, `Level` is only what is written.
		bool Dynamic = false;
		uint8_t Reserved[3] = {};
	};

	// What the authority's water step carries from tick to tick for one body.
	// Saved, so a replay goes on from the same place, and never sent: a client
	// reads `Level`.
	//
	// @since v0.28
	struct WaterLedger {
		// Metres of rain and inflow not yet worth a change of `Level`.
		double PendingMetres = 0.0;
	};

	// How a `Simulated` body is stepped. Its box is level with the world's axes,
	// `Size` X by Z about its position, and its floor is `Size` Y below that.
	//
	// @since v0.28
	struct WaterCells {
		// Metres along the side of a cell. A box more than 256 cells across gets
		// bigger ones, and a shore's more than 512.
		float CellSize = 0.5f;
		// Metres above the position the ground is looked for from. What stands
		// higher, a bridge or a roof, is not ground.
		float Headroom = 8.0f;
		// Manning's number of the ground: 0.012 smooth concrete, 0.03 a stream,
		// 0.1 a wood.
		float Roughness = 0.03f;
		// Share of the water's speed lost a second to eddies.
		float Calming = 0.1f;
		// Millimetres an hour the wet ground drinks.
		float Soak = 0.0f;
		// Multiplies the weather's rain on the box.
		float RainScale = 1.0f;
		// Whether water runs off at the sides of the box; else they are walls.
		bool OpenEdges = true;
		// Whether it starts full up to `WaterBody::Level`.
		bool Filled = false;
		uint8_t Reserved[2] = {};
	};

	// A spring or a drain. It feeds the simulated body it stands in, or else the
	// `Dynamic` level of the body it stands over.
	//
	// @since v0.28
	struct WaterSource {
		// Cubic metres a second; below zero it drains.
		float Rate = 0.5f;
		// Metres it is spread over.
		float Radius = 1.0f;
		bool Enabled = true;
		uint8_t Reserved[3] = {};
	};

	// Cells along one side of a tile, and the metres one step of its depth is.
	//@{
	inline constexpr int32_t WATER_TILE_CELLS = 16;
	inline constexpr float WATER_TILE_STEP = 0.005f;
	//@}

	// The depth of water in a square of a simulated body's cells, as the authority
	// last sent it. Under an `Ocean` with `ShoreWaves` it is the height of the ground
	// over the floor of the box instead. The water step makes these as children of the
	// body and nothing else should.
	//
	// @since v0.28
	struct WaterTile {
		// Which square, counted in tiles from the box's low corner.
		//@{
		uint8_t TileX = 0;
		uint8_t TileZ = 0;
		//@}
		// In steps of `WATER_TILE_STEP`, row after row along Z.
		uint16_t Depth[WATER_TILE_CELLS * WATER_TILE_CELLS] = {};
	};

	// On an `Ocean` with `ShoreWaves` whose ground has been found: a number of every
	// height in its tiles. A replica that has not got them all gets another number, and
	// waits. The water step writes it and nothing else should.
	//
	// @since v0.28
	struct WaterShore {
		uint64_t Ground = 0;
	};

	// How a `WaterBody` looks.
	//
	// @since v0.28
	struct WaterAppearance {
		// Light scattered back out of deep water.
		core::Color3 Colour{0.02f, 0.11f, 0.13f};
		// Share of red, green and blue lost per metre of water crossed.
		core::Color3 Absorption{0.45f, 0.09f, 0.06f};
		core::Color3 FoamColour{0.92f, 0.95f, 0.96f};
		// How much of the scattered colour a metre of water adds, 0 to 1.
		float Turbidity = 0.12f;
		// Foam at shores, crests, rapids and round moving bodies, 0 to 2.
		float Foam = 1.0f;
		// Metres of water over the bed that still foam at the shore.
		float ShoreFoamDepth = 0.35f;
		// How far the bed shifts with the surface normal, 0 to 1.
		float Refraction = 0.5f;
		// Width of the sun's glitter, 0 mirror to 1 matt.
		float Roughness = 0.08f;
		// Strength of the ripples too small to be waves, 0 to 2.
		float Ripples = 1.0f;
		// Metres above the water line the shore stays wet.
		float WetShore = 0.25f;
		// Drops and mist where the water falls or its waves strike rock, 0 to 2. Each machine
		// that draws makes them for itself.
		float Spray = 1.0f;
		// How much of the sun and the sky the sand mirrors that waves have wetted, until it
		// dries, 0 dull to 2.
		float ShoreShine = 1.0f;
		// Seconds until ground is dry that waves have wetted.
		float ShoreDryTime = 55.0f;
		// The net of light the waves focus on what lies under them, 0 none to 2.
		float Caustics = 1.0f;
	};

	// The pattern of the light a `WaterBody` focuses on what lies under it. How strong it is
	// stands in `WaterAppearance::Caustics`.
	//
	// @since v0.28
	struct WaterCaustics {
		// A picture that repeats, of the light the waves make: white is most. Invalid is the
		// engine's own net.
		core::Name Map;
		// Metres one copy of the picture covers.
		float Size = 4.0f;
		// Metres a second the picture moves the way the waves of a `Swell` run.
		float Speed = 0.15f;
		// How far bright lines under the crests of the body's own waves take the pattern's
		// place, 0 to 1.
		float Lines = 0.0f;
	};

	// One point a `River` runs through, a child of the body. Its position is the
	// middle of the surface there, before the body's `Level` is added.
	//
	// @since v0.28
	struct WaterPoint {
		float Width = 8.0f;
		float Depth = 2.0f;
		// Metres per second along the channel, toward the next point.
		float Speed = 1.0f;
	};

	// Under a part: how that part answers water. A part without one floats by
	// its mass and shape.
	//
	// @since v0.28
	struct Buoyancy {
		// Multiplies the volume of water the part pushes aside. A hollow hull
		// drawn as one part is about 1; a sealed float standing for a larger
		// boat is more.
		float VolumeScale = 1.0f;
		// Multiplies the water's drag on the part.
		float DragScale = 1.0f;
		// Off, the water passes through the part.
		bool Enabled = true;
		uint8_t Reserved[3] = {};
	};

	// Class ids, registering the tree on first call.
	//@{
	ecs::ClassId WaterBodyClass();
	ecs::ClassId WaterPointClass();
	ecs::ClassId WaterSourceClass();
	ecs::ClassId WaterTileClass();
	ecs::ClassId BuoyancyClass();
	ecs::ClassId WaterVolumeClass();
	//@}

	// Registers the components above but `WaterCaustics`, in this order. Append-only.
	void RegisterWaterComponents();

	// Registers `WaterCaustics`, which came after components of other files.
	void RegisterWaterCaustics();

	// Registers `WaterBody`, `WaterPoint` and `WaterSource` under `pvInstance`, and
	// `WaterTile` and `Buoyancy` under `instance`.
	void RegisterWaterClasses(ecs::ClassId pvInstance, ecs::ClassId instance);

	// Registers `WaterVolume`, a `WaterBody` that begins as a small still `Box`. After the
	// classes of other files, to keep their ids.
	void RegisterWaterVolumeClass();
}
