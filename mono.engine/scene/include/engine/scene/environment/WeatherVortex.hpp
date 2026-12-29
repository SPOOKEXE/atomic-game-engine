#pragma once

// An analytic tornado inside a weather layer. The component holds authored controls; every value the
// vortex publishes is a pure function of them, a position and the layer's clock, so server, client
// and shader agree without replicating anything per tick.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct GpuParticleSpawnSample;
	struct WeatherClock;

	// Most vortices one weather layer publishes; later ones are ignored.
	inline constexpr size_t MAX_WEATHER_VORTICES = 4;
	// Most small whirls round the foot of one vortex.
	inline constexpr int32_t MAX_SUCTION_VORTICES = 6;

	// A tornado, as a child of the `WeatherCompute` whose wind, pressure and condensate it changes.
	struct WeatherVortex {
		// Whether the layer publishes this vortex.
		bool Enabled = true;
		// Turns anticlockwise seen from above.
		bool CounterClockwise = true;
		// Explicit padding, for the reason `Components.hpp` opens with.
		uint8_t Reserved[2] = {};
		// Strength from 0 to 1. Speeds follow its square root and the pressure drop follows it.
		float Energy = 0.72f;
		// Radius of the fastest wind, and the radius where the vortex has given half of the air back
		// to the layer.
		//@{
		float CoreRadiusMetres = 34.0f;
		float InfluenceRadiusMetres = 260.0f;
		//@}
		// Height of the column above its foot.
		float TopHeightMetres = 360.0f;
		// How sharply the influence ends: the power of radius over influence radius.
		float Tightness = 2.25f;
		// Peak speed of each part of the flow at full energy, in metres per second.
		//@{
		float TangentialMetresPerSecond = 92.0f;
		float InflowMetresPerSecond = 34.0f;
		float UpdraftMetresPerSecond = 58.0f;
		float DowndraftMetresPerSecond = 32.0f;
		float OutflowMetresPerSecond = 28.0f;
		float TurbulenceMetresPerSecond = 13.0f;
		//@}
		// Wind the column leans into near its top. The vertical part is ignored.
		core::Vector3 UpperWindMetresPerSecond{18.0f, 0.0f, -6.0f};
		// Pressure missing at the centre at full energy.
		float PressureDropHectopascals = 72.0f;
		// Moisture of the inflow from 0 to 1, which sets how much of the column condenses.
		float Humidity = 0.82f;
		// Share of the ground wind lost to friction, 0 to 1.
		float GroundFriction = 0.28f;
		// Dust and wreckage carried near the ground, 0 to 1.
		float DebrisDensity = 0.65f;
		// Where the foot stood at `OriginSeconds` of the layer's clock, and how it moves since.
		//@{
		core::Vector3 OriginMetres;
		core::Vector3 TranslationMetresPerSecond{4.0f, 0.0f, 1.5f};
		float OriginSeconds = 0.0f;
		//@}
		// Seconds from birth at `OriginSeconds` to dissipation, after which it starts again. Zero
		// keeps `Energy` steady.
		float LifecycleSeconds = 0.0f;
		// Height above the foot at which air condenses by itself. Below it the funnel comes down only
		// as far as the pressure drop takes it, so a growing storm lets a tip down out of the cloud.
		// Zero condenses the whole column at once.
		float CloudBaseMetres = 0.0f;
		// How much wider a funnel out of that cloud gets toward it: 1 is a trumpet, 0 a straight pipe.
		float FunnelFlare = 1.0f;
		// How high dust goes up round the foot before a third of it is left. Zero is a skirt, 6% of
		// `TopHeightMetres`.
		float DebrisHeightMetres = 0.0f;
		// Where the top of the column stands from above its foot. The vertical part is ignored.
		core::Vector3 LeanMetres;
		// How far the column snakes to the sides between its foot and its top, as a dying one does.
		float SwayMetres = 0.0f;
		// Small whirls that go round the foot, up to `MAX_SUCTION_VORTICES`, and the share of the
		// pressure drop each has to itself, 0 to 1. They come and go.
		//@{
		int32_t SuctionVortices = 0;
		float SuctionStrength = 0.6f;
		//@}
		// Compares authored controls.
		bool operator==(const WeatherVortex &) const = default;
	};

	// Every part of a vortex that does not depend on the sampled position, at one moment.
	struct VortexField {
		// Foot of the column now.
		core::Vector3 CentreMetres;
		// Energy after the lifecycle.
		float Energy = 0.0f;
		float CoreRadius = 1.0f;
		float InfluenceRadius = 1.0f;
		float TopHeight = 1.0f;
		float Tightness = 1.0f;
		// Peak speeds at this energy.
		//@{
		float Tangential = 0.0f;
		float Inflow = 0.0f;
		float Updraft = 0.0f;
		float Downdraft = 0.0f;
		float Outflow = 0.0f;
		//@}
		float Turbulence = 0.0f;
		// Pressure missing at the centre in hPa.
		float PressureDeficit = 0.0f;
		float GroundFriction = 0.0f;
		float DebrisDensity = 0.0f;
		float DebrisHeight = 1.0f;
		// 1 for anticlockwise seen from above, -1 for clockwise.
		float Rotation = 1.0f;
		// Horizontal upper wind at this energy, and its direction, or zero without one.
		//@{
		core::Vector3 UpperWind;
		core::Vector3 UpperDirection;
		//@}
		core::Vector3 Translation;
		// Condensation per share of the peak updraft, moisture of the wall cloud, and the share of
		// flow speed that draws the streamlines.
		//@{
		float Condensation = 0.0f;
		float WallMoisture = 0.0f;
		float StreamlineScale = 0.0f;
		//@}
		// Height of the cloud base above the foot, or zero, and how thick a funnel out of it is.
		//@{
		float CloudBase = 0.0f;
		float FunnelMoisture = 0.0f;
		// The power of core radii by which the pressure rises outward.
		float FunnelPower = 2.0f;
		//@}
		// Horizontal way from above the foot to the top, and how far the column snakes.
		//@{
		core::Vector3 Lean;
		float Sway = 0.0f;
		//@}
		// How many small whirls there are, and the share of the pressure drop each adds.
		//@{
		float SuctionVortices = 0.0f;
		float SuctionStrength = 0.0f;
		//@}
		// Angles of the moving terms in 0..2pi, reduced in double so long sessions stay smooth.
		std::array<float, 12> Phases{};
	};

	// What a vortex does to the air at one position.
	struct VortexSample {
		// Whole velocity there, the column's own travel and lean included.
		core::Vector3 WindMetresPerSecond;
		// Pressure missing in hPa.
		float PressureDeficitHectopascals = 0.0f;
		// Cloud from 0 to 1: the funnel and the wall cloud round its base.
		float Condensation = 0.0f;
		// Airborne dust and wreckage from 0 to 1.
		float Debris = 0.0f;
		// How destructive the flow is, 0 to 1.
		float DamagePotential = 0.0f;
		// Share of the air that belongs to the vortex rather than the layer, 0 to 1.
		float Influence = 0.0f;
	};

	// The controls inside their usable ranges. Values that are not finite become the default.
	[[nodiscard]] WeatherVortex ClampedWeatherVortex(const WeatherVortex &vortex);
	// Share of full energy `seconds` into a lifecycle: grows to a mature plateau, then ropes out.
	[[nodiscard]] float VortexLifecycle(double seconds, float lifecycleSeconds);
	// Resolves the controls at `seconds` of the layer's clock.
	[[nodiscard]] VortexField PrepareVortex(const WeatherVortex &vortex, double seconds);
	// Where the middle of the column is at a height above its foot, from above the foot. Horizontal.
	[[nodiscard]] core::Vector3 VortexCentreline(const VortexField &field, float aboveMetres);
	// Samples a prepared vortex anywhere; far away everything tends to zero but the travel and lean,
	// which `Influence` weighs out.
	[[nodiscard]] VortexSample SampleVortex(const VortexField &field, core::Vector3 positionMetres);

	// Elapsed seconds of a layer's clock, the part of the current tick included.
	[[nodiscard]] double WeatherSeconds(const WeatherClock &clock);
	// Elapsed seconds at a tick of that clock, clamped into its current anchor.
	[[nodiscard]] double WeatherSecondsAt(const WeatherClock &clock, uint64_t tick);
	// The weather layer a field source names: the layer itself, or the layer a vortex belongs to.
	[[nodiscard]] ecs::Entity WeatherLayerOf(const ecs::Store &store, ecs::Entity source);
	// One vortex at its layer's presented time, or nothing when it is disabled or has no layer.
	[[nodiscard]] std::optional<VortexField> VortexFieldOf(const ecs::Store &store, ecs::Entity vortex);
	// Prepares the layer's enabled vortices at `seconds` in child order and returns how many.
	size_t CollectVortices(
		const ecs::Store &store, ecs::Entity layer, double seconds, std::span<VortexField> output
	);
	// Where particles of a vortex start, relative to its foot: cloud through the column, rain round it
	// and debris at its base, as the three groups of a `GpuParticleField`. Velocities are relative to
	// the air.
	[[nodiscard]] std::vector<GpuParticleSpawnSample>
	VortexParticleSamples(const VortexField &field, uint32_t seed);
}
