#pragma once

// Shared headless weather queries. These use the reference field, never GPU readback.
// Precipitation rates are water-equivalent mm/hour; fog is a separate near-ground medium.
// @tier L8 · shared

#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/weather/Weather.hpp>

#include <array>
#include <optional>
#include <span>

namespace engine::scene {
	struct Atmosphere;
	struct GpuParticleField;
	struct GpuParticleStyle;
}

namespace engine::weather {
	// Copied emission inputs shared by gameplay and cosmetic particle adapters.
	struct PrecipitationSample {
		// Water-equivalent rates. Liquid plus snow plus hail equals the authored rate scaled to
		// the column by `PrecipitationCode`, less what evaporated.
		//@{
		float LiquidMillimetresPerHour = 0.0f;
		float SnowMillimetresPerHour = 0.0f;
		float HailMillimetresPerHour = 0.0f;
		//@}
		// Fraction of source snow melted while falling through the warm column.
		float MeltingFraction = 0.0f;
		// Mass-mean diameter of the hail that reaches the query, or zero without hail.
		float HailDiameterMetres = 0.0f;
		// Share of the falling rain that evaporated above the query.
		float EvaporatedFraction = 0.0f;
		// Canonical seed excludes cameras, GPU slots and visual particle counts.
		uint32_t SpawnSeed = 0;
	};

	// One physical sample and its explicitly simplified consumer responses.
	struct ConsumerSample {
		// Thermodynamic sample at the query's world altitude.
		PhysicalSample Air;
		// Integrated column precipitation, independent of visual condensate density.
		PrecipitationSample Precipitation;
		// Terrain-relative fog extinction in inverse metres; molecular scattering is separate.
		float FogExtinctionPerMetre = 0.0f;
		// Bounded storm/ice/updraft proxy, not an electrical circuit simulation.
		float ChargeSeparation = 0.0f;
		// Bounded cold updraft retention that grows hail, less the mass melted on the way down.
		float HailGrowth = 0.0f;
		// Dust and wreckage a tornado carries here, and how destructive its wind is, both 0 to 1.
		//@{
		float Debris = 0.0f;
		float DamagePotential = 0.0f;
		//@}
	};

	// Hail mass left after falling through a warm column.
	struct HailMelt {
		// Surviving share of the hail mass that left the cloud.
		float MassFraction = 0.0f;
		// Mass-mean diameter of the surviving stones, or zero when all melted.
		float DiameterMetres = 0.0f;
	};

	// Terminal fall speed of rain, snow and hail in metres per second, in that
	// order. The precipitation particles fall at them and the rain map is drawn
	// along the first. Hail of a known diameter uses `HailFallSpeed` instead.
	inline constexpr std::array<float, 3> TERMINAL_METRES_PER_SECOND{9.0f, 1.5f, 18.0f};

	// Hail fall speed over the square root of the diameter, and the rate at which a ventilated stone's
	// diameter to the power 1.75 shrinks per metre of fall and degree above freezing.
	//@{
	inline constexpr float HAIL_FALL_SPEED_PER_ROOT_METRE = 114.5f;
	inline constexpr float HAIL_MELT_PER_DEGREE_METRE = 3.74e-9f;
	//@}

	// Explicit precedence per atmosphere property. Other authored appearance is preserved.
	enum class ResponsePrecedence : uint8_t {
		// Preserve the inherited authored control exactly.
		Authored,
		// Apply the explicit weather response to the authored control.
		Weather
	};

	// Pure response curves. Zero strengths preserve every inherited authored control.
	struct AtmosphereResponse {
		// Density, haze and glare have independent precedence.
		//@{
		ResponsePrecedence DensityPrecedence = ResponsePrecedence::Authored;
		ResponsePrecedence HazePrecedence = ResponsePrecedence::Authored;
		ResponsePrecedence GlarePrecedence = ResponsePrecedence::Authored;
		//@}
		// Bounded linear response coefficients for moisture, storm and glare attenuation.
		//@{
		float DensityStrength = 0.0f;
		float HazeStrength = 0.0f;
		float GlareSuppression = 0.0f;
		//@}
	};

	// Tetens water saturation, epsilon*e/(p-e), kg vapour/kg dry air. Refuses invalid pressure.
	[[nodiscard]] std::optional<float>
	SaturationMixingRatio(float temperatureCelsius, float pressureHectopascals);
	// Temperature air reaches by evaporating water into itself until saturated, in Celsius. Never
	// above the air temperature; refuses what `SaturationMixingRatio` refuses.
	[[nodiscard]] std::optional<float> WetBulbTemperature(
		float temperatureCelsius, float pressureHectopascals, float vapourKilogramsPerKilogram
	);
	// Terminal speed of a hailstone in metres per second, proportional to the root of its diameter.
	[[nodiscard]] float HailFallSpeed(float diameterMetres);
	// Melts hail grown at `growth` in 0..1 through `warmDegreeMetres`, the column integral of
	// temperature above freezing. Growth sets the mean diameter aloft, 5 mm to 50 mm, and an
	// exponential size distribution surrounds it, so pea hail melts out where large stones land.
	[[nodiscard]] HailMelt MeltHail(float growth, float warmDegreeMetres);
	// Direct-seek query with 16 fixed column samples and caller-supplied terrain surface altitude.
	[[nodiscard]] std::optional<ConsumerSample> SampleConsumers(
		const CompiledWeather &compiled,
		const WeatherTime &time,
		const scene::WeatherCompute &controls,
		core::Vector3 positionMetres,
		float groundHeightMetres = 0.0f
	);
	// Condensate of a fully condensed funnel.
	inline constexpr float VORTEX_CONDENSATE_KILOGRAMS_PER_CUBIC_METRE = 0.003f;
	// Puts the layer's tornadoes into a sample: their wind takes over where their influence does,
	// pressure falls by their deficit, the air cools as it expands into it, and their cloud adds to
	// the condensate.
	void ApplyVortices(
		ConsumerSample &sample, std::span<const scene::VortexField> vortices, core::Vector3 positionMetres
	);
	// Wind at a position, given the wind of the air round the tornadoes.
	[[nodiscard]] core::Vector3 VortexWind(
		core::Vector3 background, std::span<const scene::VortexField> vortices, core::Vector3 positionMetres
	);
	// Applies only weather-selected response properties to a copied authored atmosphere.
	[[nodiscard]] scene::Atmosphere ApplyAtmosphereResponse(
		const scene::Atmosphere &authored, const ConsumerSample &sample, const AtmosphereResponse &response
	);
	// Cosmetic visibility multiplier. Occlusion never alters the authoritative sample rate.
	[[nodiscard]] PrecipitationSample VisiblePrecipitation(
		const PrecipitationSample &sample, bool occluded, float distanceMetres, float maximumDistanceMetres
	);
	// The unit direction rain falls along at a sample: down at its terminal
	// speed, carried by the horizontal wind.
	[[nodiscard]] core::Vector3 RainDirection(const ConsumerSample &sample);
	// What one weather may drop near a camera, whatever it drops at any one place.
	struct PrecipitationEmission {
		// Heaviest rate in mm/h the population is sized for.
		float BoundMillimetresPerHour = 0;
		// Whether hail can form at all.
		bool Hail = false;
		// Identity of the generated spawn samples.
		uint32_t SpawnSeed = 1;
		// Horizontal wind authored at the emission's height. The wind that blows there at any moment
		// varies round it.
		core::Vector3 WindMetresPerSecond{};
	};
	// Bounds a weather's precipitation from its authored controls alone, with its rates multiplied by
	// `scale`. A simulated storm may rain harder than authored, so its bound leaves room for that.
	[[nodiscard]] PrecipitationEmission
	PrecipitationEmissionOf(const scene::WeatherCompute &controls, float scale, float heightMetres);
	// Rate in mm/h that a population of at most `maximumParticles` stands for under `emission`:
	// the bound, or less where the population is capped first.
	[[nodiscard]] float
	PopulationMillimetresPerHour(const PrecipitationEmission &emission, uint32_t maximumParticles);
	// How many particles draw that rate. The population is a preset at or above it.
	[[nodiscard]] uint32_t
	PopulationParticles(const PrecipitationEmission &emission, uint32_t maximumParticles);
	// Pure adapter to the existing generic GPU field. Groups are liquid, snow and hail.
	// Ninety-six spawn samples for each phase that may fall, sorted by group, say where a particle of
	// that phase starts; occlusion is applied by the caller and the local rates by the renderer.
	// Sample velocities are relative to the air.
	// `authored`, when given, is the field a `GpuParticleSource` links to this
	// weather. Its styles replace the built-in look, its `Layers` mask the three
	// groups and non-empty `SpawnSamples` replace the generated ones. `Seed`,
	// `HalfExtent` and `VelocityResponse` apply when they differ from the
	// component defaults; at the default the weather keeps its own spawn seed,
	// `halfExtentMetres` and no following.
	[[nodiscard]] std::optional<scene::GpuParticleField> BuildPrecipitationParticles(
		const PrecipitationEmission &emission,
		core::Vector3 halfExtentMetres,
		uint32_t maximumParticles = 1048576,
		const scene::GpuParticleField *authored = nullptr
	);

}
