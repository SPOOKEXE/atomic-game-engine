#include <engine/core/Profiling.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/weather/Consumers.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace engine::weather {
	namespace {
		constexpr uint32_t COLUMN_SAMPLES = 16;
		constexpr float FOG_HEIGHT_METRES = 64.0f;
		constexpr float SURFACE_COOLING_CELSIUS = 3.0f;
		constexpr float MELTING_DEGREE_METRES = 1000.0f;
		// Dry-air heat capacity over the latent heat of vaporization, kg/kg per degree cooled.
		constexpr float VAPOUR_PER_COOLED_DEGREE = 1005.0f / 2.5e6f;
		// Saturation deficit metres that evaporate 1-1/e of 5 mm/h rain; heavier rain loses less.
		constexpr float EVAPORATION_DEFICIT_METRES = 1300.0f;
		constexpr float HAIL_RETENTION_UPDRAFT_METRES_PER_SECOND = 8.0f;
		constexpr float PARTICLES_PER_MILLIMETRE = 4096.0f;
		constexpr uint32_t MAXIMUM_PARTICLES = 50000000;
		constexpr float MAXIMUM_BOUND_MILLIMETRES_PER_HOUR = 1000.0f;
		// How far above the authored rate a simulated shower is expected to peak.
		constexpr float SIMULATED_RATE_HEADROOM = 4.0f;

		std::optional<CellCoordinate> Coordinate(core::Vector3 position, float cellSize) {
			if (!std::isfinite(cellSize) || cellSize <= 0) return std::nullopt;
			CellCoordinate coordinate;
			const float axes[] = {position.X, position.Y, position.Z};
			int32_t *destinations[] = {&coordinate.X, &coordinate.Y, &coordinate.Z};
			for (uint32_t axis = 0; axis < 3; ++axis) {
				const double cell = std::floor(static_cast<double>(axes[axis]) / cellSize);
				if (!std::isfinite(cell) || cell < INT32_MIN || cell > INT32_MAX) return std::nullopt;
				*destinations[axis] = static_cast<int32_t>(cell);
			}
			return coordinate;
		}

		std::optional<PhysicalSample>
		Sample(const CompiledWeather &compiled, const WeatherTime &time, core::Vector3 position) {
			const auto coordinate = Coordinate(position, compiled.Profile.CellSizeMetres);
			if (!coordinate) return std::nullopt;
			return ToPhysical(Evaluate(compiled.Definition, time, *coordinate), compiled.Profile, position.Y);
		}

		float Strength(float strength) {
			return std::isfinite(strength) ? std::clamp(strength, 0.0f, 1.0f) : 0.0f;
		}
	}

	std::optional<float> SaturationMixingRatio(float temperatureCelsius, float pressureHectopascals) {
		if (!std::isfinite(temperatureCelsius) || temperatureCelsius < -100.0f ||
			temperatureCelsius > 60.0f || !std::isfinite(pressureHectopascals) || pressureHectopascals <= 0)
			return std::nullopt;
		// ECMWF Tetens water coefficients: T in K, e in Pa. This bounded curve is not a solver.
		const float temperatureKelvin = temperatureCelsius + 273.15f;
		const float vapourPressurePa =
			611.21f * std::exp(17.502f * (temperatureKelvin - 273.16f) / (temperatureKelvin - 32.19f));
		const float pressurePa = pressureHectopascals * 100.0f;
		if (vapourPressurePa >= pressurePa) return std::nullopt;
		return 0.622f * vapourPressurePa / (pressurePa - vapourPressurePa);
	}

	std::optional<float> WetBulbTemperature(
		float temperatureCelsius, float pressureHectopascals, float vapourKilogramsPerKilogram
	) {
		if (!SaturationMixingRatio(temperatureCelsius, pressureHectopascals) ||
			!std::isfinite(vapourKilogramsPerKilogram) || vapourKilogramsPerKilogram < 0)
			return std::nullopt;
		// Saturation falls and the vapour gained by cooling rises as the guess drops, so the
		// difference changes sign once. Twenty halvings of sixty degrees reach 0.0001 degrees.
		float dry = std::max(temperatureCelsius - 60.0f, -100.0f), wet = temperatureCelsius;
		for (uint32_t step = 0; step < 20; ++step) {
			const float middle = 0.5f * (dry + wet);
			const auto saturation = SaturationMixingRatio(middle, pressureHectopascals);
			const float vapour =
				vapourKilogramsPerKilogram + (temperatureCelsius - middle) * VAPOUR_PER_COOLED_DEGREE;
			if (saturation && *saturation > vapour)
				wet = middle;
			else
				dry = middle;
		}
		return wet;
	}

	float HailFallSpeed(float diameterMetres) {
		return std::isfinite(diameterMetres) && diameterMetres > 0.0f
				   ? HAIL_FALL_SPEED_PER_ROOT_METRE * std::sqrt(diameterMetres)
				   : 0.0f;
	}

	HailMelt MeltHail(float growth, float warmDegreeMetres) {
		if (!std::isfinite(growth) || growth <= 0 || !std::isfinite(warmDegreeMetres)) return {};
		// Four classes of equal mass: exponential-population diameters over their mass mean.
		constexpr std::array<float, 4> CLASS_DIAMETERS{0.48587f, 0.79329f, 1.10369f, 1.61715f};
		constexpr float SMALLEST_MEAN_METRES = 0.005f;
		constexpr float MEAN_RANGE_METRES = 0.045f;
		// Ventilated conduction to a melting sphere falling at `HailFallSpeed` gives
		// dD/dz = -(k/1.75) T D^-0.75, so D^1.75 falls linearly with the warm column.
		constexpr float MELT_EXPONENT = 1.75f;
		const float mean = SMALLEST_MEAN_METRES + MEAN_RANGE_METRES * std::min(growth, 1.0f);
		const float melted = HAIL_MELT_PER_DEGREE_METRE * std::max(0.0f, warmDegreeMetres);
		HailMelt result;
		for (const float ratio : CLASS_DIAMETERS) {
			const float aloft = mean * ratio;
			const float remaining = std::pow(aloft, MELT_EXPONENT) - melted;
			if (remaining <= 0) continue;
			const float ground = melted > 0 ? std::pow(remaining, 1.0f / MELT_EXPONENT) : aloft;
			const float share = ground / aloft;
			const float mass = share * share * share / CLASS_DIAMETERS.size();
			result.MassFraction += mass;
			result.DiameterMetres += mass * ground;
		}
		if (result.MassFraction > 0) result.DiameterMetres /= result.MassFraction;
		return result;
	}

	core::Vector3 VortexWind(
		core::Vector3 background, std::span<const scene::VortexField> vortices, core::Vector3 positionMetres
	) {
		core::Vector3 wind = background;
		for (const scene::VortexField &vortex : vortices) {
			const scene::VortexSample air = scene::SampleVortex(vortex, positionMetres);
			wind = wind + (air.WindMetresPerSecond - wind) * air.Influence;
		}
		return wind;
	}

	void ApplyVortices(
		ConsumerSample &sample, std::span<const scene::VortexField> vortices, core::Vector3 positionMetres
	) {
		// Gas constant over specific heat of dry air.
		constexpr float ADIABATIC_EXPONENT = 0.2857f;
		constexpr float FREEZING_KELVIN = 273.15f;
		PhysicalSample &air = sample.Air;
		for (const scene::VortexField &vortex : vortices) {
			const scene::VortexSample inside = scene::SampleVortex(vortex, positionMetres);
			air.WindMetresPerSecond =
				air.WindMetresPerSecond +
				(inside.WindMetresPerSecond - air.WindMetresPerSecond) * inside.Influence;
			const float pressure =
				std::max(air.PressureHectopascals - inside.PressureDeficitHectopascals, 1.0f);
			if (pressure < air.PressureHectopascals) {
				const float expansion = std::pow(pressure / air.PressureHectopascals, ADIABATIC_EXPONENT);
				air.TemperatureCelsius =
					(air.TemperatureCelsius + FREEZING_KELVIN) * expansion - FREEZING_KELVIN;
				air.PressureHectopascals = pressure;
			}
			air.CondensateKilogramsPerCubicMetre = std::max(
				air.CondensateKilogramsPerCubicMetre,
				inside.Condensation * VORTEX_CONDENSATE_KILOGRAMS_PER_CUBIC_METRE
			);
			sample.Debris = std::max(sample.Debris, inside.Debris);
			sample.DamagePotential = std::max(sample.DamagePotential, inside.DamagePotential);
		}
	}

	std::optional<ConsumerSample> SampleConsumers(
		const CompiledWeather &compiled,
		const WeatherTime &time,
		const scene::WeatherCompute &controls,
		core::Vector3 positionMetres,
		float groundHeightMetres
	) {
		ENGINE_PROFILE_CAT("weather consumers", core::ProfileCategory::Weather);
		if (!scene::ValidWeatherCompute(controls) || !std::isfinite(groundHeightMetres) ||
			time.Revision != compiled.Definition.Revision)
			return std::nullopt;
		const auto air = Sample(compiled, time, positionMetres);
		if (!air) return std::nullopt;
		ConsumerSample result;
		result.Air = *air;
		if (!controls.Enabled) return result;
		const auto coordinate = Coordinate(positionMetres, compiled.Profile.CellSizeMetres);
		if (!coordinate) return std::nullopt;
		result.Precipitation.SpawnSeed = Hash(
			compiled.Definition.Seed ^ Hash(compiled.Definition.LayerKey) ^
			Hash(static_cast<uint32_t>(coordinate->X)) ^ Hash(static_cast<uint32_t>(coordinate->Z)) ^
			Hash(static_cast<uint32_t>(time.Tick)) ^ Hash(static_cast<uint32_t>(time.Tick >> 32u))
		);
		const float top = controls.BaseHeightMetres + controls.ThicknessMetres;
		const float sourceHeight = controls.BaseHeightMetres + controls.ThicknessMetres * 0.75f;
		const auto source = Sample(compiled, time, {positionMetres.X, sourceHeight, positionMetres.Z});
		if (!source) return std::nullopt;
		const float columnLength = std::max(0.0f, sourceHeight - positionMetres.Y);
		float warmDegreeMetres = 0.0f;
		float dryMetres = 0.0f;
		float maximumIce = source->IceFraction;
		float maximumUpdraft = std::max(0.0f, source->WindMetresPerSecond.Y);
		std::array<float, COLUMN_SAMPLES> altitudes;
		std::array<CellCoordinate, COLUMN_SAMPLES> columnCoordinates;
		std::array<EncodedCell, COLUMN_SAMPLES> columnCells;
		for (uint32_t index = 0; index < COLUMN_SAMPLES; ++index) {
			const float fraction = (static_cast<float>(index) + 0.5f) / COLUMN_SAMPLES;
			const float altitude = positionMetres.Y + columnLength * fraction;
			const double cellY = std::floor(static_cast<double>(altitude) / compiled.Profile.CellSizeMetres);
			if (!std::isfinite(cellY) || cellY < INT32_MIN || cellY > INT32_MAX) return std::nullopt;
			altitudes[index] = altitude;
			columnCoordinates[index] = {coordinate->X, static_cast<int32_t>(cellY), coordinate->Z};
		}
		if (!EvaluateBatch(compiled.Definition, time, columnCoordinates, columnCells)) return std::nullopt;
		for (uint32_t index = 0; index < COLUMN_SAMPLES; ++index) {
			const auto column = ToPhysical(columnCells[index], compiled.Profile, altitudes[index]);
			if (!column) return std::nullopt;
			warmDegreeMetres += std::max(0.0f, column->TemperatureCelsius) * columnLength / COLUMN_SAMPLES;
			maximumIce = std::max(maximumIce, column->IceFraction);
			maximumUpdraft = std::max(maximumUpdraft, column->WindMetresPerSecond.Y);
			if (controls.RainEvaporation > 0 && column->TemperatureCelsius > 0) {
				const auto saturation =
					SaturationMixingRatio(column->TemperatureCelsius, column->PressureHectopascals);
				if (saturation && *saturation > 0)
					dryMetres += std::max(0.0f, 1.0f - column->VapourKilogramsPerKilogram / *saturation) *
								 columnLength / COLUMN_SAMPLES;
			}
		}
		const float frozenSource =
			std::max(source->IceFraction, std::clamp(-source->TemperatureCelsius / 5.0f, 0.0f, 1.0f));
		const float melting = 1.0f - std::exp(-warmDegreeMetres / MELTING_DEGREE_METRES);
		result.Precipitation.MeltingFraction = melting;
		const float updraft =
			std::clamp(maximumUpdraft / HAIL_RETENTION_UPDRAFT_METRES_PER_SECOND, 0.0f, 1.0f);
		result.ChargeSeparation = controls.StormIntensity * maximumIce * updraft;
		const float hailAloft = controls.HailIntensity * maximumIce * updraft;
		const HailMelt hail = MeltHail(hailAloft, warmDegreeMetres);
		result.HailGrowth = hailAloft * hail.MassFraction;
		const float rate =
			positionMetres.Y >= top || positionMetres.Y < groundHeightMetres
				? 0.0f
				: controls.PrecipitationRate *
					  static_cast<float>(
						  PrecipitationCode(compiled.Definition, time, coordinate->X, coordinate->Z)
					  ) /
					  255.0f;
		const float hailFraction = std::min(hailAloft, frozenSource);
		result.Precipitation.HailMillimetresPerHour = rate * hailFraction * hail.MassFraction;
		result.Precipitation.SnowMillimetresPerHour = rate * (frozenSource - hailFraction) * (1.0f - melting);
		if (result.Precipitation.HailMillimetresPerHour > 0)
			result.Precipitation.HailDiameterMetres = hail.DiameterMetres;
		result.Precipitation.LiquidMillimetresPerHour = std::max(
			0.0f,
			rate - result.Precipitation.HailMillimetresPerHour - result.Precipitation.SnowMillimetresPerHour
		);
		if (controls.RainEvaporation > 0 && result.Precipitation.LiquidMillimetresPerHour > 0) {
			const float liquid = result.Precipitation.LiquidMillimetresPerHour;
			result.Precipitation.EvaporatedFraction =
				1.0f - std::exp(
						   -controls.RainEvaporation * dryMetres / EVAPORATION_DEFICIT_METRES *
						   std::pow(5.0f / liquid, 0.4f)
					   );
			result.Precipitation.LiquidMillimetresPerHour =
				liquid * (1.0f - result.Precipitation.EvaporatedFraction);
			// Steady rain brings the air it falls through toward its wet bulb, moistening it by
			// exactly the latent heat it took.
			const auto wetBulb = WetBulbTemperature(
				air->TemperatureCelsius, air->PressureHectopascals, air->VapourKilogramsPerKilogram
			);
			if (wetBulb) {
				const float cooling = (air->TemperatureCelsius - *wetBulb) * controls.RainEvaporation *
									  (1.0f - std::exp(-liquid / 5.0f));
				result.Air.TemperatureCelsius -= cooling;
				result.Air.VapourKilogramsPerKilogram += cooling * VAPOUR_PER_COOLED_DEGREE;
			}
		}
		const float heightAboveGround = positionMetres.Y - groundHeightMetres;
		if (heightAboveGround < 0 || heightAboveGround > FOG_HEIGHT_METRES) return result;
		const float suspension = 1.0f - heightAboveGround / FOG_HEIGHT_METRES;
		const float surfaceTemperature = result.Air.TemperatureCelsius - SURFACE_COOLING_CELSIUS * suspension;
		const auto saturation = SaturationMixingRatio(surfaceTemperature, air->PressureHectopascals);
		if (!saturation) return result;
		// Constant dry-air density, kg/m^3: excess mixing ratio becomes suspended condensate.
		const float excess = std::max(0.0f, result.Air.VapourKilogramsPerKilogram - *saturation);
		result.FogExtinctionPerMetre =
			ExtinctionPerMetre(excess * 1.225f) * controls.FogStrength * suspension;
		return result;
	}

	scene::Atmosphere ApplyAtmosphereResponse(
		const scene::Atmosphere &authored, const ConsumerSample &sample, const AtmosphereResponse &response
	) {
		scene::Atmosphere result = authored;
		const float moisture = std::clamp(sample.Air.VapourKilogramsPerKilogram / 0.03f, 0.0f, 1.0f);
		if (response.DensityPrecedence == ResponsePrecedence::Weather)
			result.Density =
				std::clamp(authored.Density + moisture * Strength(response.DensityStrength), 0.0f, 1.0f);
		if (response.HazePrecedence == ResponsePrecedence::Weather)
			result.Haze = std::clamp(
				authored.Haze + sample.ChargeSeparation * Strength(response.HazeStrength) * 10.0f, 0.0f, 10.0f
			);
		if (response.GlarePrecedence == ResponsePrecedence::Weather)
			result.Glare =
				authored.Glare * (1.0f - sample.ChargeSeparation * Strength(response.GlareSuppression));
		return result;
	}

	PrecipitationSample VisiblePrecipitation(
		const PrecipitationSample &sample, bool occluded, float distanceMetres, float maximumDistanceMetres
	) {
		PrecipitationSample result = sample;
		const float visibility = occluded || !std::isfinite(distanceMetres) || distanceMetres < 0 ||
										 !std::isfinite(maximumDistanceMetres) || maximumDistanceMetres <= 0
									 ? 0.0f
									 : std::clamp(1.0f - distanceMetres / maximumDistanceMetres, 0.0f, 1.0f);
		result.LiquidMillimetresPerHour *= visibility;
		result.SnowMillimetresPerHour *= visibility;
		result.HailMillimetresPerHour *= visibility;
		if (result.HailMillimetresPerHour <= 0) result.HailDiameterMetres = 0;
		return result;
	}
	core::Vector3 RainDirection(const ConsumerSample &sample) {
		const auto &wind = sample.Air.WindMetresPerSecond;
		const core::Vector3 fall{
			std::isfinite(wind.X) ? wind.X : 0.0f,
			-TERMINAL_METRES_PER_SECOND[0],
			std::isfinite(wind.Z) ? wind.Z : 0.0f
		};
		return fall / fall.Magnitude();
	}

	PrecipitationEmission
	PrecipitationEmissionOf(const scene::WeatherCompute &controls, float scale, float heightMetres) {
		const scene::WeatherSounding sounding = scene::SoundingOf(controls);
		const core::Vector3 wind = sounding.Count != 0
									   ? scene::SampleSounding(sounding, heightMetres).WindMetresPerSecond
									   : controls.WindMetresPerSecond;
		const float headroom = controls.Mode == scene::WeatherMode::Stateful ? SIMULATED_RATE_HEADROOM : 1.0f;
		PrecipitationEmission emission;
		if (std::isfinite(scale) && scale > 0)
			emission.BoundMillimetresPerHour =
				std::min(controls.PrecipitationRate * headroom * scale, MAXIMUM_BOUND_MILLIMETRES_PER_HOUR);
		emission.Hail = controls.HailIntensity > 0;
		emission.WindMetresPerSecond = {wind.X, 0, wind.Z};
		return emission;
	}

	float PopulationMillimetresPerHour(const PrecipitationEmission &emission, uint32_t maximumParticles) {
		return std::min(
			emission.BoundMillimetresPerHour,
			static_cast<float>(std::min(maximumParticles, MAXIMUM_PARTICLES)) / PARTICLES_PER_MILLIMETRE
		);
	}

	std::optional<scene::GpuParticleField> BuildPrecipitationParticles(
		const PrecipitationEmission &emission,
		core::Vector3 halfExtentMetres,
		uint32_t maximumParticles,
		const scene::GpuParticleField *authored
	) {
		if (maximumParticles > 0 && maximumParticles < 1048576) return std::nullopt;
		if (!std::isfinite(emission.BoundMillimetresPerHour) || emission.BoundMillimetresPerHour < 0 ||
			emission.BoundMillimetresPerHour > MAXIMUM_BOUND_MILLIMETRES_PER_HOUR)
			return std::nullopt;
		// Authored values equal to the component defaults count as unset and keep the weather's own.
		const scene::GpuParticleField defaults;
		scene::GpuParticleField field;
		field.HalfExtent = halfExtentMetres;
		field.Seed = emission.SpawnSeed;
		field.VelocityResponse = 0;
		uint8_t layerMask = scene::GPU_PARTICLE_ALL_LAYERS;
		if (authored != nullptr) {
			if (authored->HalfExtent != defaults.HalfExtent) field.HalfExtent = authored->HalfExtent;
			if (authored->Seed != defaults.Seed) field.Seed = Hash(emission.SpawnSeed ^ authored->Seed);
			if (authored->VelocityResponse != defaults.VelocityResponse)
				field.VelocityResponse = authored->VelocityResponse;
			layerMask = authored->Layers & scene::GPU_PARTICLE_ALL_LAYERS;
		}
		if (!emission.Hail)
			layerMask =
				static_cast<uint8_t>(layerMask & ~static_cast<uint8_t>(scene::GpuParticleLayer::Third));
		const core::Vector3 extent = field.HalfExtent;
		field.Layers = 0;
		const float rate = PopulationMillimetresPerHour(emission, maximumParticles);
		field.Enabled = rate > 0;
		// The field uses its existing population presets; opacity expresses sub-preset precipitation.
		const auto requested = static_cast<uint32_t>(std::ceil(rate * PARTICLES_PER_MILLIMETRE));
		uint32_t presetRequest = std::max(1u, requested);
		field.RequestedCount = scene::NormalizeGpuParticleCount(presetRequest);
		while (maximumParticles > 0 && field.RequestedCount > maximumParticles) {
			presetRequest /= 2;
			field.RequestedCount = scene::NormalizeGpuParticleCount(presetRequest);
		}
		const float populationScale =
			field.RequestedCount == 0
				? 0.0f
				: std::min(1.0f, static_cast<float>(requested) / static_cast<float>(field.RequestedCount));
		field.Styles[0] = {{0.6f, 0.75f, 1.0f}, 0.35f, 0.025f, {}};
		field.Styles[1] = {{1, 1, 1}, 0.65f, 0.09f, {}};
		// Drawn size of a 25 mm stone, larger than life to stay visible.
		field.Styles[2] = {{0.9f, 0.95f, 1}, 0.8f, 0.045f, {}};
		if (authored != nullptr) field.Styles = authored->Styles;
		for (auto &style : field.Styles)
			style.Alpha *= populationScale;
		if (!scene::ValidGpuParticleField(field)) return std::nullopt;
		if (!field.Enabled) return field;
		const auto wanted = [&](uint32_t layer) { return layer < 3 && (layerMask & (1u << layer)) != 0; };
		if (authored != nullptr && !authored->SpawnSamples.empty()) {
			field.SpawnSamples.reserve(authored->SpawnSamples.size());
			for (const auto &spawn : authored->SpawnSamples)
				if (wanted(spawn.Layer)) field.SpawnSamples.push_back(spawn);
			std::ranges::stable_sort(field.SpawnSamples, {}, &scene::GpuParticleSpawnSample::Layer);
		} else {
			constexpr uint32_t LAYER_SAMPLES = 96;
			field.SpawnSamples.reserve(LAYER_SAMPLES * TERMINAL_METRES_PER_SECOND.size());
			for (uint32_t layer = 0; layer < TERMINAL_METRES_PER_SECOND.size(); ++layer) {
				if (!wanted(layer)) continue;
				const float speed = TERMINAL_METRES_PER_SECOND[layer];
				const float lifetime = std::clamp(2 * extent.Y / speed, 0.01f, 3600.0f);
				for (uint32_t index = 0; index < LAYER_SAMPLES; ++index) {
					const uint32_t seed = Hash(field.Seed ^ Hash(index));
					const auto unit = [](uint32_t random) {
						return static_cast<float>(random & 65535u) / 65535.0f;
					};
					const core::Vector3 position{
						(unit(Hash(seed ^ 0x58524149u)) * 2 - 1) * extent.X,
						(unit(Hash(seed ^ 0x59524149u)) * 2 - 1) * extent.Y,
						(unit(Hash(seed ^ 0x5a524149u)) * 2 - 1) * extent.Z
					};
					field.SpawnSamples.push_back({position, lifetime, {0, -speed, 0}, layer});
				}
			}
		}
		for (const auto &spawn : field.SpawnSamples)
			field.Layers |= static_cast<uint8_t>(1u << spawn.Layer);
		if (field.SpawnSamples.empty()) {
			field.Enabled = false;
			return field;
		}
		if (!scene::ValidGpuParticleField(field)) return std::nullopt;
		return field;
	}

}
