#pragma once

// Water on surfaces: the `SurfaceWetness` instance, the rain settings on
// `Workspace`, and the wetness model both the GPU kernels and the tests follow.
//
// A `SurfaceWetness` under a part asks the renderer for a UV-space state image
// over that part: film water, soaked water, drop density and a dry clock per
// texel, stepped every frame from the rain falling on it, splashes and wipes.
// What reaches the screen is the `Wet` and `RainDrops` material layers reading
// that image. A part on which nothing reads it wears `Wet` by itself. The fluid
// is water unless `Color`, `Gloss` and what they age to say otherwise. This
// header holds the authored rows, the script requests that queue against them
// and the reading the renderer hands back; the image itself never enters a save
// or the wire.
//
// The model functions here are the CPU reference of `wetness-update.comp` and
// `engine-wet.glsl`. A change to one is a change to the other.
//
// @tier L7 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The state image's side in texels per UDIM tile.
	//@{
	inline constexpr int32_t MIN_WETNESS_RESOLUTION = 64;
	inline constexpr int32_t MAX_WETNESS_RESOLUTION = 512;
	//@}
	// UDIM tiles along U one state image may span.
	inline constexpr int32_t MAX_WETNESS_TILES = 8;
	// Most drops `SetDrops` keeps; the rest of a longer list is dropped.
	inline constexpr size_t MAX_WETNESS_DROPS = 512;
	// Floats per drop in a `SetDrops` buffer: u, v, radius, velocity u, velocity v.
	inline constexpr size_t WETNESS_DROP_FLOATS = 5;
	// Splashes and wipes kept between two renderer frames; older ones are lost.
	inline constexpr size_t WETNESS_STROKE_CAPACITY = 32;
	// The side of the reading's grid, per UDIM tile.
	inline constexpr uint32_t WETNESS_READING_SIDE = 32;
	// The liquid rate `RainRate()` calls 1.
	inline constexpr float RAIN_REFERENCE_MILLIMETRES_PER_HOUR = 10.0f;
	// Film gained per second by a fully exposed surface at rain rate 1.
	//
	// Half a film a second puts a bare upward face past 0.9 wet in about five
	// seconds of 10 mm/h, which is what a bench in a shower looks like.
	inline constexpr float WETNESS_FILL_PER_SECOND = 0.5f;
	// Drop density approaches its target this fast while rain lands.
	inline constexpr float WETNESS_DROP_RISE_PER_SECOND = 0.5f;
	// `DryTime` and `SoakTime` are the time water takes to fall to e^-3 (5%).
	inline constexpr float WETNESS_TIME_CONSTANTS = 3.0f;

	// A `SurfaceWetness` instance: the authored wetness of its parent part.
	//
	// @since v0.26
	struct SurfaceWetness {
		// State texels per UDIM tile side, 64 to 512.
		int32_t Resolution = 256;
		// UDIM tiles along U the state covers, 1 to 8.
		int32_t Tiles = 1;
		// How much water darkens the surface, 0 to 1; negative derives it from roughness.
		float Porosity = -1.0f;
		// Film drunk into the soak per second, as fabric drinks drops into patches.
		float Absorb = 0.0f;
		// Contact angle, 0 to 1: patent leather beads, skin and cotton spread.
		float Bead = 0.5f;
		// Seconds a full film takes to dry to 5%.
		float DryTime = 120.0f;
		// Seconds soaked water takes to dry to 5%.
		float SoakTime = 600.0f;
		// Whether the renderer keeps and steps a state image for the part.
		bool Enabled = true;
		// Explicit padding, for the reason `Components.hpp` opens with.
		uint8_t Reserved[3] = {};
		// The fluid when it has just arrived: the share of the surface's colour that shows
		// through a full film, and how smooth that film is, 0 matt to 1. The defaults are water.
		//@{
		core::Color3 Color{1.0f, 1.0f, 1.0f};
		float Gloss = 1.0f;
		//@}
		// The same once it is `AgeTime` old.
		//@{
		core::Color3 AgedColor{1.0f, 1.0f, 1.0f};
		float AgedGloss = 1.0f;
		//@}
		// Seconds from the one to the other since it last arrived, 0 for a fluid that never ages.
		float AgeTime = 0.0f;
	};

	// What a fluid of some age looks like.
	struct WetnessFluid {
		core::Color3 Color{1.0f, 1.0f, 1.0f};
		float Gloss = 1.0f;
	};

	// The longest `AgeTime`. The clock of a state image stops soon after it.
	inline constexpr float MAX_WETNESS_AGE_SECONDS = 3600.0f;

	// The fluid of `wetness` where it last arrived `clock` seconds ago, the CPU twin of
	// `SurfaceFluidAt` in `engine-wet.glsl`.
	[[nodiscard]] WetnessFluid WetnessFluidAt(const SurfaceWetness &wetness, float clock);

	// What a stroke does to the water under it.
	enum class WetnessStrokeKind : uint8_t {
		// Adds film and drops.
		Splash,
		// Removes film and drops; soaked water stays.
		Wipe,
	};

	// One `Splash` or `Wipe` call, in world space.
	struct WetnessStroke {
		core::Vector3 Point;
		float Radius = 0.0f;
		// Film added at the centre, for a splash.
		float Amount = 0.0f;
		// Counts strokes on this instance, so a renderer applies each once.
		uint32_t Serial = 0;
		WetnessStrokeKind Kind = WetnessStrokeKind::Splash;
		uint8_t Reserved[3] = {};
	};

	// The latest strokes on one `SurfaceWetness`, a ring the renderer reads by
	// serial. Runtime state: never saved and never sent.
	struct SurfaceWetnessStrokes {
		std::array<WetnessStroke, WETNESS_STROKE_CAPACITY> Recent{};
		// The serial the next stroke gets; zero means none yet.
		uint32_t Next = 1;
	};

	// One drop a script simulates, drawn as the `RainDrops` layer draws its own.
	struct WetnessDrop {
		// Where it sits in the part's UVs, UDIM tile included.
		core::Vector2 UV;
		// Radius in UV units.
		float Radius = 0.0f;
		// How it moves, in UV units per second; a moving drop leaves a streak.
		core::Vector2 Velocity;
	};

	// The drop list `SetDrops` gave. Runtime state: never saved and never sent.
	struct SurfaceWetnessDrops {
		std::vector<WetnessDrop> Drops;
		// Moves on every `SetDrops`.
		uint64_t Revision = 0;
	};

	// The state as the renderer last read it back, a frame or more late.
	// Runtime state: never saved and never sent.
	struct SurfaceWetnessReading {
		// Means over the covered texels.
		//@{
		float MeanFilm = 0.0f;
		float MeanSoak = 0.0f;
		float MeanDrops = 0.0f;
		//@}
		// Grid columns: `WETNESS_READING_SIDE` per tile.
		uint32_t Columns = 0;
		// Film, soak, drops and covered share of each grid cell, row by row
		// from V = 0.
		std::vector<std::array<float, 4>> Cells;
		// Counts readings landed, zero before the first.
		uint64_t Readings = 0;
	};

	// `Workspace` rain settings, a resource.
	struct RainSettings {
		// Side of the camera-centred box the rain exposure map covers, metres.
		float ExposureExtentMetres = 64.0f;
	};

	// One texel of the state image.
	struct WetnessState {
		// Water standing on the surface, 0 to 1.
		float Film = 0.0f;
		// Water drunk into the surface, 0 to 1.
		float Soak = 0.0f;
		// Density of drops standing on it, 0 to 1.
		float Drops = 0.0f;
		// Seconds since water last arrived.
		float Clock = 0.0f;
	};

	// What one texel sees over one step.
	struct WetnessInputs {
		// How much of the rain reaches it, 0 to 1 (`RainExposure`).
		float Exposure = 0.0f;
		// Liquid rate over `RAIN_REFERENCE_MILLIMETRES_PER_HOUR`.
		float Rate = 0.0f;
		float Absorb = 0.0f;
		float Bead = 0.5f;
		float DryTime = 120.0f;
		float SoakTime = 600.0f;
	};

	// One step of the film, soak and drop equations, exact for inputs held
	// constant over `seconds`:
	//
	//     dW/dt = In E r (1 - W) - W / tau_dry - Absorb W
	//     dS/dt = Absorb W - S / tau_soak
	//
	// `In` is `WETNESS_FILL_PER_SECOND` scaled down by `Bead` (a beading surface
	// keeps drops rather than a film); tau is a time over
	// `WETNESS_TIME_CONSTANTS`. Each step holds `Absorb` at `Absorb (1 - S)`
	// for the soak it starts with, so a full soak drinks no more and the film
	// over it builds. Drops follow `E r` while rain lands and evaporate on
	// `DryTime` once it stops.
	[[nodiscard]] WetnessState StepWetness(WetnessState state, const WetnessInputs &inputs, float seconds);

	// The film and soak `seconds` after `start` in closed form, with the
	// absorb rate held at `Absorb` throughout: what `StepWetness` follows
	// while the soak is near empty.
	[[nodiscard]] WetnessState WetnessAfter(WetnessState start, const WetnessInputs &inputs, float seconds);

	// The share of a stroke at `distance` from its centre, 1 inside half its
	// radius and 0 past it.
	[[nodiscard]] float StrokeWeight(float distance, float radius);

	// Applies one stroke to a texel `distance` from the stroke's centre.
	[[nodiscard]] WetnessState ApplyStroke(WetnessState state, const WetnessStroke &stroke, float distance);

	// The surface values `ApplyWetness` changes, as in `SurfaceOutput`.
	struct WetSurface {
		core::Color3 Albedo{1.0f, 1.0f, 1.0f};
		float Roughness = 0.5f;
		float Metalness = 0.0f;
		// Scale on the dielectric F0 of 0.04.
		float Specular = 1.0f;
		float Alpha = 1.0f;
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
	};

	// The film above which water stands as a smooth coat over the surface.
	inline constexpr float WET_FILM_THRESHOLD = 0.6f;

	// Lagarde's porosity response to water, the CPU twin of `ApplyWetness` in
	// `engine-wet.glsl`: porous dielectrics darken and gain gloss as the film
	// grows, metal and a non-porous surface keep their colour, a film past
	// `WET_FILM_THRESHOLD` flattens the normal toward `geometric` and turns
	// smooth, and soaked water makes a sheer surface more see-through.
	// A negative `porosity` derives it from roughness. `fluid` tints the surface and says how
	// smooth its film is.
	[[nodiscard]] WetSurface ApplyWetness(
		WetSurface surface,
		float wet,
		float soaked,
		float porosity,
		core::Vector3 geometric,
		const WetnessFluid &fluid = {}
	);

	// The porosity a surface without one is given, from its roughness.
	[[nodiscard]] float PorosityFromRoughness(float roughness);

	// Weights of the four ripple layers at a rain rate (1 = 10 mm/h); each
	// switches on over a quarter of the intensity.
	[[nodiscard]] std::array<float, 4> RippleWeights(float rate);

	// Standing water on ground from the flood level, a 0..1 height (1 high)
	// and a puddle mask (0 floods first): Lagarde's accumulation.
	[[nodiscard]] float PuddleWater(float flood, float height, float puddleMask);

	// The share of drops that run on a face whose normal makes `slopeSine` with
	// the vertical (the projected gravity over gravity), for a `Bead`; zero
	// below the threshold `RunningDropThreshold` gives.
	[[nodiscard]] float RunningDropShare(float slopeSine, float bead);

	// The projected-gravity share past which drops run, for a `Bead`.
	[[nodiscard]] float RunningDropThreshold(float bead);

	// Packs `drops` as `SetDrops` reads them: five little-endian floats each.
	[[nodiscard]] std::vector<std::byte> PackWetnessDrops(std::span<const WetnessDrop> drops);

	// Reads a `SetDrops` buffer, keeping at most `MAX_WETNESS_DROPS` finite
	// drops with a positive radius. False when the length is not a whole
	// number of drops.
	bool ReadWetnessDrops(std::span<const std::byte> bytes, std::vector<WetnessDrop> &out);

	// Queues a stroke on a `SurfaceWetness`. False when the entity is not one.
	bool AddWetnessStroke(ecs::Store &store, ecs::Entity wetness, const WetnessStroke &stroke);

	// Replaces a `SurfaceWetness`'s drop list. False when the entity is not one.
	bool SetWetnessDrops(ecs::Store &store, ecs::Entity wetness, std::vector<WetnessDrop> drops);

	// The reading's grid sampled bilinearly at a UV, UDIM tile included, as
	// film, soak, drops and covered share. Zero before the first reading.
	[[nodiscard]] std::array<float, 4>
	SampleWetnessReading(const SurfaceWetnessReading &reading, core::Vector2 uv);

	// The `SurfaceWetness` class id.
	ecs::ClassId SurfaceWetnessClass();

	// Registers the components above, in this order. Append-only.
	void RegisterSurfaceWetnessComponents();

	// Registers `SurfaceWetness` under `instance`.
	void RegisterSurfaceWetnessClasses(ecs::ClassId instance);

	// Declares `Workspace.RainExposureExtent` over the `RainSettings` resource.
	void RegisterRainWorkspaceProperties(ecs::ClassId workspace);
}
