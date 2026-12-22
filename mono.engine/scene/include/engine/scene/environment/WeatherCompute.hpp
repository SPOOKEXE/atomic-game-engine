#pragma once

// Authored weather semantics. Device formats and resident cell storage belong to render.
// The WeatherCompute scene class derives CloudCompute; ECS stores these controls separately.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstdint>
#include <string>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Bounds layer text before interning a name received from a file or peer.
	inline constexpr uint32_t MAX_WEATHER_LAYER_NAME_BYTES = 128;
	// Canonical provider path bound, shared with copied weather stream identities.
	inline constexpr uint32_t MAX_WEATHER_STREAM_LAYER_BYTES = 256;

	// Whether the layer is directly reconstructed or restored from solver checkpoints.
	enum class WeatherMode : uint8_t {
		// Reconstructs canonical samples directly at any accepted tick.
		Procedural,
		// Evolves complete solver state restored from a compatible checkpoint. Accepted
		// structural physics, seed and layer-purpose edits start a new physical epoch
		// at the current accepted weather phase. Wind, visual-only and provider-path
		// edits preserve the evolved cells.
		Stateful,
	};
	// Horizontal canonical-domain boundaries, independent of rendering quality.
	enum class WeatherBoundary : uint8_t { Periodic, Closed, Open };
	// Escape opens the top to projected air, moisture and heat exchange; the ground remains closed.
	enum class WeatherTopBoundary : uint8_t { Closed, Escape };
	// Where clouds are presented. Bounded draws the authored extent. Horizon draws a
	// procedural layer's cloud band out to a viewing distance around the viewer, with
	// no edge at the extent; a stateful layer is always drawn bounded, because its
	// evolved cells exist only inside the simulated extent. Presentation only: the
	// canonical field, CPU samples and checkpoints are the same in both.
	enum class WeatherDomain : uint8_t { Bounded, Horizon };

	// Number of authored atmosphere levels a weather layer carries.
	inline constexpr uint32_t MAX_WEATHER_LEVELS = 4;

	// One authored level of the atmosphere. Altitudes are world heights in metres.
	struct WeatherLevel {
		float AltitudeMetres = 0.0f;
		float TemperatureCelsius = 15.0f;
		float VapourMixingRatio = 0.01f;
		core::Vector3 WindMetresPerSecond{};
		// Compares semantic values without depending on object padding.
		bool operator==(const WeatherLevel &) const = default;
	};

	// World-unit weather controls carried alongside the inherited `CloudCompute` look.
	struct WeatherCompute {
		// Canonical lattice geometry in metres. Extent is centred on the layer origin.
		//@{
		float CellSizeMetres = 64.0f;
		float BaseHeightMetres = 1000.0f;
		float ThicknessMetres = 1600.0f;
		core::Vector3 ExtentMetres{16384.0f, 4096.0f, 16384.0f};
		//@}
		// Seed and algorithm revision describe a field independently of camera quality.
		//@{
		uint32_t Seed = 1;
		uint32_t AlgorithmVersion = 1;
		uint32_t DefinitionRevision = 1;
		WeatherMode Mode = WeatherMode::Procedural;
		//@}
		// Water and thermodynamic reference scales, in kg/m^3, kg/kg, Celsius and hPa.
		//@{
		float Coverage = 0.5f;
		float CondensateScale = 0.003f;
		float VapourMixingRatio = 0.012f;
		float VapourScale = 0.03f;
		float BaseTemperatureCelsius = 15.0f;
		float BasePressureHectopascals = 1013.25f;
		float TemperatureLapseCelsiusPerKilometre = 6.5f;
		float TemperatureVariationCelsius = 8.0f;
		float PressureVariationHectopascals = 12.0f;
		//@}
		// Velocity and scale controls in metres/second and canonical cells.
		//@{
		core::Vector3 WindMetresPerSecond{6.0f, 0.0f, 0.0f};
		float TurbulenceMetresPerSecond = 3.0f;
		float ShearMetresPerSecond = 4.0f;
		float LiftMetresPerSecond = 2.0f;
		uint32_t FeatureCells = 32;
		float FrontContrast = 0.3f;
		float GrowthRate = 0.25f;
		//@}
		// Accepted timeline rate. Maintenance cadence never changes the simulation rate.
		//@{
		uint32_t TickRate = 20;
		float TimeScale = 1.0f;
		bool Paused = false;
		float MaintenanceSeconds = 5.0f;
		//@}
		// Rendering quality and separately bounded cloud shadows.
		//@{
		uint32_t MaximumResidentBricks = 512;
		uint32_t MaximumLod = 4;
		float LodError = 0.04f;
		bool ShadowsEnabled = true;
		float ShadowStrength = 0.7f;
		float ShadowDistanceMetres = 8192.0f;
		uint32_t ShadowResolution = 256;
		uint32_t ShadowCascades = 1;
		float ShadowUpdateSeconds = 0.2f;
		//@}
		// Optional consumers share the canonical moisture and temperature field.
		//@{
		// Response strength in 0..1. Zero preserves each authored atmosphere property.
		//@{
		float AtmosphereDensityStrength = 0.0f;
		float AtmosphereHazeStrength = 0.0f;
		float AtmosphereGlareSuppression = 0.0f;
		//@}
		// How much the cloud overhead dims ambient light, 0..1. Zero keeps the authored ambient.
		float AmbientDimming = 1.0f;
		// Normalized coupling from canonical weather to the fog consumer.
		float FogStrength = 0.0f;
		// Water-equivalent precipitation in millimetres/hour, bounded to 0..1000.
		float PrecipitationRate = 0.0f;
		// Frozen condensate fraction, bounded to 0..1.
		float IceFraction = 0.0f;
		// Normalized storm forcing, bounded to 0..1.
		float StormIntensity = 0.0f;
		// Normalized growth, up to one impact/second at full cold retention.
		float HailIntensity = 0.0f;
		// Maximum discharges/second at full charge, bounded to 0..10.
		float LightningRate = 0.0f;
		// Stable nonempty layer purpose, stored as text and bounded to 128 bytes.
		core::Name LayerName{"default"};
		// Horizontal topology and vertical exchange policy for the physical domain.
		//@{
		WeatherBoundary BoundaryX = WeatherBoundary::Periodic;
		WeatherBoundary BoundaryZ = WeatherBoundary::Periodic;
		WeatherTopBoundary TopBoundary = WeatherTopBoundary::Closed;
		//@}
		// Increment revision to accept a new terrain snapshot for a stateful layer.
		uint32_t TerrainRevision = 1;
		// Lower-boundary vapour source and downward precipitation speed in SI units.
		//@{
		float GroundVapourFluxKilogramsPerSquareMetreSecond = 0;
		float RainFallSpeedMetresPerSecond = 10;
		//@}
		// Measured-style atmosphere profile. `SoundingLevels` of zero keeps the linear lapse
		// rate, the single vapour ratio and the uniform wind; otherwise the first that many
		// levels, in any order, replace them and interpolate linearly by altitude. Wind above
		// is then the storm motion that cloud, cells and fronts drift with.
		//@{
		uint32_t SoundingLevels = 0;
		std::array<WeatherLevel, MAX_WEATHER_LEVELS> Levels{{
			{0.0f, 26.0f, 0.014f, {-4.0f, 0.0f, 2.0f}},
			{1500.0f, 15.0f, 0.01f, {6.0f, 0.0f, 4.0f}},
			{6000.0f, -15.0f, 0.0015f, {16.0f, 0.0f, 2.0f}},
			{12000.0f, -56.0f, 0.0001f, {28.0f, 0.0f, 0.0f}},
		}};
		//@}
		// Convective storm cells: how strongly they form, how far apart, how long each lives
		// and the speed of a mature updraft. Zero strength has no cells.
		//@{
		float CellStrength = 0.0f;
		float CellSpacingMetres = 16000.0f;
		float CellLifetimeSeconds = 2400.0f;
		float CellUpdraftMetresPerSecond = 14.0f;
		//@}
		// Temperature deficit and depth of the outflow a procedural cell's rain spreads over
		// the ground. A stateful layer grows its own cold pools from `RainEvaporation`.
		//@{
		float ColdPoolCelsius = 0.0f;
		float ColdPoolDepthMetres = 1000.0f;
		//@}
		// A straight moving boundary between two air masses. The drop is how much colder the
		// air behind it is, negative for a warm front and zero for none. The heading is the
		// direction it moves, 0 toward +X and 90 toward +Z; the offset is how far along that
		// heading from the world origin it stands at weather phase zero.
		//@{
		float FrontDropCelsius = 0.0f;
		float FrontHeadingDegrees = 0.0f;
		float FrontOffsetMetres = 0.0f;
		float FrontSpeedMetresPerSecond = 10.0f;
		float FrontWidthMetres = 2000.0f;
		//@}
		// How freely falling rain evaporates into dry air and cools it, 0..1. Zero has none.
		float RainEvaporation = 0.0f;
		// Presentation domain and, for Horizon, how far from the viewer clouds are drawn.
		//@{
		WeatherDomain Domain = WeatherDomain::Bounded;
		float HorizonDistanceMetres = 16384.0f;
		//@}
		// Disables weather contribution while retaining the authored definition.
		bool Enabled = true;
		//@}
		// Compares semantic values without depending on object padding.
		bool operator==(const WeatherCompute &) const = default;
	};

	// Immutable canonical controls for unfinished weather ticks. Authored WeatherCompute
	// remains the next desired definition, so pending edits cannot rewrite the backlog.
	struct WeatherAcceptedDefinition {
		// The single accepted definition shared by clocks, queries and presentation.
		WeatherCompute Controls;
		// Accepted full provider path; empty permits initial/manual fixtures to resolve their current path.
		std::string Layer = {};
	};

	// Accepted controls when present, otherwise authored controls, or null without a provider.
	// The borrowed pointer follows Store component lifetime and must not survive a mutation.
	[[nodiscard]] const WeatherCompute *WeatherControlsOf(const ecs::Store &store, ecs::Entity provider);

	// The authored levels in use, sorted by altitude and at least one metre apart.
	struct WeatherSounding {
		std::array<WeatherLevel, MAX_WEATHER_LEVELS> Levels{};
		uint32_t Count = 0;
	};
	[[nodiscard]] WeatherSounding SoundingOf(const WeatherCompute &weather);
	// The sounding interpolated linearly at an altitude; the end levels extend beyond it.
	// Requires a nonempty sounding.
	[[nodiscard]] WeatherLevel SampleSounding(const WeatherSounding &sounding, float altitudeMetres);

	// Stable mode name used in authored files and reflection.
	const char *Describe(WeatherMode mode);
	// Stable authored name for a horizontal boundary policy.
	const char *Describe(WeatherBoundary boundary);
	// Stable authored name for the vertical top-boundary policy.
	const char *Describe(WeatherTopBoundary boundary);
	// Stable authored name for a presentation domain.
	const char *Describe(WeatherDomain domain);
	// Parses a known presentation domain without changing output on failure.
	[[nodiscard]] bool WeatherDomainFromName(core::Name name, WeatherDomain &domain);
	// Whether a layer is presented as an unbounded horizon band: Horizon on a procedural layer.
	[[nodiscard]] bool PresentsHorizon(const WeatherCompute &weather);
	// Parses a known horizontal policy without changing output on failure.
	[[nodiscard]] bool WeatherBoundaryFromName(core::Name name, WeatherBoundary &boundary);
	// Parses a known top-boundary policy without changing output on failure.
	[[nodiscard]] bool WeatherTopBoundaryFromName(core::Name name, WeatherTopBoundary &boundary);
	// Refuses unknown names without changing the destination mode.
	[[nodiscard]] bool WeatherModeFromName(core::Name name, WeatherMode &mode);
	// Refuses nonfinite, unsupported or out-of-range controls at serialized boundaries.
	[[nodiscard]] bool ValidWeatherCompute(const WeatherCompute &weather);
	// Sanitizes raw ECS writes for presentation without mutating authored storage.
	WeatherCompute ClampedWeatherCompute(WeatherCompute weather);
}
