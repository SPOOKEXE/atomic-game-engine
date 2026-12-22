#include "environment/WeatherComputeRegistration.hpp"

#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <string_view>
#include <type_traits>
#include <utility>

namespace engine::scene {

	namespace {
		float Bounded(float value, float minimum, float maximum, float fallback) {
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		}

		bool Finite(const WeatherCompute &weather) {
			const std::array scalars{
				weather.AtmosphereDensityStrength,
				weather.AtmosphereHazeStrength,
				weather.AtmosphereGlareSuppression,
				weather.AmbientDimming,

				weather.CellSizeMetres,
				weather.BaseHeightMetres,
				weather.ThicknessMetres,
				weather.HorizonDistanceMetres,
				weather.ExtentMetres.X,
				weather.ExtentMetres.Y,
				weather.ExtentMetres.Z,
				weather.Coverage,
				weather.CondensateScale,
				weather.VapourMixingRatio,
				weather.VapourScale,
				weather.BaseTemperatureCelsius,
				weather.BasePressureHectopascals,
				weather.TemperatureLapseCelsiusPerKilometre,
				weather.TemperatureVariationCelsius,
				weather.PressureVariationHectopascals,
				weather.WindMetresPerSecond.X,
				weather.WindMetresPerSecond.Y,
				weather.WindMetresPerSecond.Z,
				weather.TurbulenceMetresPerSecond,
				weather.ShearMetresPerSecond,
				weather.LiftMetresPerSecond,
				weather.FrontContrast,
				weather.GrowthRate,
				weather.TimeScale,
				weather.MaintenanceSeconds,
				weather.LodError,
				weather.ShadowStrength,
				weather.ShadowDistanceMetres,
				weather.ShadowUpdateSeconds,
				weather.FogStrength,
				weather.PrecipitationRate,
				weather.IceFraction,
				weather.StormIntensity,
				weather.HailIntensity,
				weather.LightningRate,
				weather.GroundVapourFluxKilogramsPerSquareMetreSecond,
				weather.RainFallSpeedMetresPerSecond,
				weather.CellStrength,
				weather.CellSpacingMetres,
				weather.CellLifetimeSeconds,
				weather.CellUpdraftMetresPerSecond,
				weather.ColdPoolCelsius,
				weather.ColdPoolDepthMetres,
				weather.FrontDropCelsius,
				weather.FrontHeadingDegrees,
				weather.FrontOffsetMetres,
				weather.FrontSpeedMetresPerSecond,
				weather.FrontWidthMetres,
				weather.RainEvaporation
			};
			const bool levels =
				std::all_of(weather.Levels.begin(), weather.Levels.end(), [](const auto &level) {
					const auto &wind = level.WindMetresPerSecond;
					return std::isfinite(level.AltitudeMetres) && std::isfinite(level.TemperatureCelsius) &&
						   std::isfinite(level.VapourMixingRatio) && std::isfinite(wind.X) &&
						   std::isfinite(wind.Y) && std::isfinite(wind.Z);
				});
			if (!levels) return false;
			return std::all_of(scalars.begin(), scalars.end(), [](float scalar) {
				return std::isfinite(scalar);
			});
		}

		core::Name WeatherModeEnum() {
			return core::Name("WeatherMode");
		}

		// The control a member pointer names: one of the layer's own, or one of level `Level`.
		template <auto Member, size_t Level, class Weather> auto &Control(Weather &weather) {
			if constexpr (requires { weather.*Member; })
				return weather.*Member;
			else
				return weather.Levels[Level].*Member;
		}

		template <auto Member, size_t Level = 0>
		ecs::PropertyDescriptor WeatherProperty(std::string_view name) {
			using Value =
				std::remove_cvref_t<decltype(Control<Member, Level>(std::declval<WeatherCompute &>()))>;
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			if constexpr (std::is_same_v<Value, float>) {
				property.Type = ecs::PropertyType::Float;
			} else if constexpr (std::is_same_v<Value, uint32_t>) {
				property.Type = ecs::PropertyType::Int32;
			} else if constexpr (std::is_same_v<Value, bool>) {
				property.Type = ecs::PropertyType::Bool;
			} else if constexpr (std::is_same_v<Value, core::Name>) {
				property.Type = ecs::PropertyType::Name;
			} else {
				static_assert(std::is_same_v<Value, core::Vector3>);
				property.Type = ecs::PropertyType::Vector3;
			}
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<WeatherCompute>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *output) {
				const auto *weather = store.Get<WeatherCompute>(instance);
				if (weather == nullptr) return false;
				*static_cast<Value *>(output) = Control<Member, Level>(*weather);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *input) {
				const auto *weather = store.Get<WeatherCompute>(instance);
				if (weather == nullptr) return false;
				if constexpr (std::is_same_v<Value, uint32_t>) {
					if constexpr (Member != &WeatherCompute::Seed) {
						if (*static_cast<const int32_t *>(input) < 0) return false;
					}
				}
				if constexpr (std::is_same_v<Value, core::Name>) {
					const auto name = *static_cast<const core::Name *>(input);
					if (!name.IsValid() || name.Text().size() > MAX_WEATHER_LAYER_NAME_BYTES) return false;
				}
				WeatherCompute candidate = *weather;
				Control<Member, Level>(candidate) = *static_cast<const Value *>(input);
				if (!Finite(candidate)) return false;
				candidate = ClampedWeatherCompute(candidate);
				if (!ValidWeatherCompute(candidate)) return false;
				if (candidate == *weather) return true;
				// Revision zero is reserved. Equality-based caches see wrap as a new definition.
				candidate.DefinitionRevision =
					weather->DefinitionRevision == UINT32_MAX ? 1 : weather->DefinitionRevision + 1;
				store.Set(instance, candidate);
				return true;
			};
			return property;
		}

		ecs::PropertyDescriptor ModeProperty() {
			auto property = WeatherProperty<&WeatherCompute::Enabled>("Mode");
			property.Type = ecs::PropertyType::Enum;
			property.EnumName = WeatherModeEnum();
			property.Size = sizeof(core::Name);
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *output) {
				const auto *weather = store.Get<WeatherCompute>(instance);
				if (weather == nullptr) return false;
				*static_cast<core::Name *>(output) = core::Name(Describe(weather->Mode));
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *input) {
				const auto *weather = store.Get<WeatherCompute>(instance);
				if (weather == nullptr) return false;
				WeatherMode mode;
				if (!WeatherModeFromName(*static_cast<const core::Name *>(input), mode)) return false;
				if (mode == weather->Mode) return true;
				auto candidate = *weather;
				candidate.Mode = mode;
				if (!ValidWeatherCompute(candidate)) return false;
				candidate.DefinitionRevision =
					weather->DefinitionRevision == UINT32_MAX ? 1 : weather->DefinitionRevision + 1;
				store.Set(instance, candidate);
				return true;
			};
			return property;
		}

		template <auto Member>
		ecs::PropertyDescriptor BoundaryProperty(std::string_view name, std::string_view enumName) {
			using Value = std::remove_cvref_t<decltype(WeatherCompute{}.*Member)>;
			auto property = WeatherProperty<&WeatherCompute::Enabled>(name);
			property.Type = ecs::PropertyType::Enum;
			property.EnumName = core::Name(enumName);
			property.Size = sizeof(core::Name);
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *output) {
				const auto *weather = store.Get<WeatherCompute>(instance);
				if (!weather) return false;
				*static_cast<core::Name *>(output) = core::Name(Describe(weather->*Member));
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *input) {
				const auto *weather = store.Get<WeatherCompute>(instance);
				if (!weather) return false;
				Value value;
				if constexpr (std::is_same_v<Value, WeatherBoundary>) {
					if (!WeatherBoundaryFromName(*static_cast<const core::Name *>(input), value))
						return false;
				} else if constexpr (std::is_same_v<Value, WeatherDomain>) {
					if (!WeatherDomainFromName(*static_cast<const core::Name *>(input), value)) return false;
				} else {
					if (!WeatherTopBoundaryFromName(*static_cast<const core::Name *>(input), value))
						return false;
				}
				if (weather->*Member == value) return true;
				auto candidate = *weather;
				candidate.*Member = value;
				if (!ValidWeatherCompute(candidate)) return false;
				candidate.DefinitionRevision =
					weather->DefinitionRevision == UINT32_MAX ? 1 : weather->DefinitionRevision + 1;
				store.Set(instance, candidate);
				return true;
			};
			return property;
		}
	}

	const WeatherCompute *WeatherControlsOf(const ecs::Store &store, ecs::Entity provider) {
		if (const auto *accepted = store.Get<WeatherAcceptedDefinition>(provider)) return &accepted->Controls;
		return store.Get<WeatherCompute>(provider);
	}

	WeatherSounding SoundingOf(const WeatherCompute &weather) {
		WeatherSounding sounding;
		sounding.Count = std::min(weather.SoundingLevels, MAX_WEATHER_LEVELS);
		sounding.Levels = weather.Levels;
		const auto end = sounding.Levels.begin() + sounding.Count;
		std::stable_sort(
			sounding.Levels.begin(), end, [](const WeatherLevel &first, const WeatherLevel &second) {
				return first.AltitudeMetres < second.AltitudeMetres;
			}
		);
		for (uint32_t index = 1; index < sounding.Count; ++index)
			sounding.Levels[index].AltitudeMetres = std::max(
				sounding.Levels[index].AltitudeMetres, sounding.Levels[index - 1].AltitudeMetres + 1.0f
			);
		return sounding;
	}

	WeatherLevel SampleSounding(const WeatherSounding &sounding, float altitudeMetres) {
		uint32_t upper = 0;
		while (upper < sounding.Count && sounding.Levels[upper].AltitudeMetres <= altitudeMetres)
			++upper;
		WeatherLevel level = sounding.Levels[upper == 0 ? 0 : upper - 1];
		if (upper > 0 && upper < sounding.Count) {
			const WeatherLevel &next = sounding.Levels[upper];
			const float fraction =
				(altitudeMetres - level.AltitudeMetres) / (next.AltitudeMetres - level.AltitudeMetres);
			level.TemperatureCelsius = std::lerp(level.TemperatureCelsius, next.TemperatureCelsius, fraction);
			level.VapourMixingRatio = std::lerp(level.VapourMixingRatio, next.VapourMixingRatio, fraction);
			level.WindMetresPerSecond =
				level.WindMetresPerSecond + (next.WindMetresPerSecond - level.WindMetresPerSecond) * fraction;
		}
		level.AltitudeMetres = altitudeMetres;
		return level;
	}

	const char *Describe(WeatherMode mode) {
		switch (mode) {
		case WeatherMode::Procedural:
			return "Procedural";
		case WeatherMode::Stateful:
			return "Stateful";
		}
		return "Procedural";
	}

	bool WeatherModeFromName(core::Name name, WeatherMode &mode) {
		if (name == core::Name("Procedural")) {
			mode = WeatherMode::Procedural;
			return true;
		}
		if (name == core::Name("Stateful")) {
			mode = WeatherMode::Stateful;
			return true;
		}
		return false;
	}
	const char *Describe(WeatherBoundary boundary) {
		switch (boundary) {
		case WeatherBoundary::Periodic:
			return "Periodic";
		case WeatherBoundary::Closed:
			return "Closed";
		case WeatherBoundary::Open:
			return "Open";
		}
		return "Closed";
	}
	const char *Describe(WeatherTopBoundary boundary) {
		return boundary == WeatherTopBoundary::Escape ? "Escape" : "Closed";
	}
	bool WeatherBoundaryFromName(core::Name name, WeatherBoundary &boundary) {
		for (auto value : {WeatherBoundary::Periodic, WeatherBoundary::Closed, WeatherBoundary::Open})
			if (name == core::Name(Describe(value))) {
				boundary = value;
				return true;
			}
		return false;
	}
	const char *Describe(WeatherDomain domain) {
		return domain == WeatherDomain::Horizon ? "Horizon" : "Bounded";
	}
	bool WeatherDomainFromName(core::Name name, WeatherDomain &domain) {
		for (auto value : {WeatherDomain::Bounded, WeatherDomain::Horizon})
			if (name == core::Name(Describe(value))) {
				domain = value;
				return true;
			}
		return false;
	}
	bool PresentsHorizon(const WeatherCompute &weather) {
		return weather.Domain == WeatherDomain::Horizon && weather.Mode == WeatherMode::Procedural;
	}
	bool WeatherTopBoundaryFromName(core::Name name, WeatherTopBoundary &boundary) {
		for (auto value : {WeatherTopBoundary::Closed, WeatherTopBoundary::Escape})
			if (name == core::Name(Describe(value))) {
				boundary = value;
				return true;
			}
		return false;
	}

	WeatherCompute ClampedWeatherCompute(WeatherCompute weather) {
		const WeatherCompute defaults;
		weather.CellSizeMetres = Bounded(weather.CellSizeMetres, 1.0f, 4096.0f, defaults.CellSizeMetres);
		weather.BaseHeightMetres =
			Bounded(weather.BaseHeightMetres, -16384.0f, 65536.0f, defaults.BaseHeightMetres);
		weather.ThicknessMetres = Bounded(weather.ThicknessMetres, 1.0f, 65536.0f, defaults.ThicknessMetres);
		weather.Coverage = Bounded(weather.Coverage, 0.0f, 1.0f, defaults.Coverage);
		weather.CondensateScale = Bounded(weather.CondensateScale, 1e-06f, 1.0f, defaults.CondensateScale);
		weather.VapourMixingRatio =
			Bounded(weather.VapourMixingRatio, 0.0f, 0.1f, defaults.VapourMixingRatio);
		weather.VapourScale = Bounded(weather.VapourScale, 1e-06f, 0.1f, defaults.VapourScale);
		weather.BaseTemperatureCelsius =
			Bounded(weather.BaseTemperatureCelsius, -100.0f, 100.0f, defaults.BaseTemperatureCelsius);
		weather.BasePressureHectopascals =
			Bounded(weather.BasePressureHectopascals, 1.0f, 1200.0f, defaults.BasePressureHectopascals);
		weather.TemperatureLapseCelsiusPerKilometre = Bounded(
			weather.TemperatureLapseCelsiusPerKilometre,
			-20.0f,
			20.0f,
			defaults.TemperatureLapseCelsiusPerKilometre
		);
		weather.TemperatureVariationCelsius =
			Bounded(weather.TemperatureVariationCelsius, 0.0f, 32.0f, defaults.TemperatureVariationCelsius);
		weather.PressureVariationHectopascals = Bounded(
			weather.PressureVariationHectopascals, 0.0f, 32.0f, defaults.PressureVariationHectopascals
		);
		weather.TurbulenceMetresPerSecond =
			Bounded(weather.TurbulenceMetresPerSecond, 0.0f, 16.0f, defaults.TurbulenceMetresPerSecond);
		weather.ShearMetresPerSecond =
			Bounded(weather.ShearMetresPerSecond, -32.0f, 32.0f, defaults.ShearMetresPerSecond);
		weather.LiftMetresPerSecond =
			Bounded(weather.LiftMetresPerSecond, -16.0f, 16.0f, defaults.LiftMetresPerSecond);
		weather.FrontContrast = Bounded(weather.FrontContrast, 0.0f, 1.0f, defaults.FrontContrast);
		weather.GrowthRate = Bounded(weather.GrowthRate, 0.0f, 1.0f, defaults.GrowthRate);
		weather.TimeScale = Bounded(weather.TimeScale, 0.0f, 16.0f, defaults.TimeScale);
		weather.MaintenanceSeconds =
			Bounded(weather.MaintenanceSeconds, 0.05f, 30.0f, defaults.MaintenanceSeconds);
		weather.LodError = Bounded(weather.LodError, 0.0001f, 1.0f, defaults.LodError);
		weather.ShadowStrength = Bounded(weather.ShadowStrength, 0.0f, 1.0f, defaults.ShadowStrength);
		weather.ShadowDistanceMetres =
			Bounded(weather.ShadowDistanceMetres, 0.0f, 1048576.0f, defaults.ShadowDistanceMetres);
		weather.ShadowUpdateSeconds =
			Bounded(weather.ShadowUpdateSeconds, 0.01f, 30.0f, defaults.ShadowUpdateSeconds);
		weather.AtmosphereDensityStrength =
			Bounded(weather.AtmosphereDensityStrength, 0.0f, 1.0f, defaults.AtmosphereDensityStrength);
		weather.AtmosphereHazeStrength =
			Bounded(weather.AtmosphereHazeStrength, 0.0f, 1.0f, defaults.AtmosphereHazeStrength);
		weather.AtmosphereGlareSuppression =
			Bounded(weather.AtmosphereGlareSuppression, 0.0f, 1.0f, defaults.AtmosphereGlareSuppression);
		weather.AmbientDimming = Bounded(weather.AmbientDimming, 0.0f, 1.0f, defaults.AmbientDimming);
		weather.FogStrength = Bounded(weather.FogStrength, 0.0f, 1.0f, defaults.FogStrength);
		weather.PrecipitationRate =
			Bounded(weather.PrecipitationRate, 0.0f, 1000.0f, defaults.PrecipitationRate);
		weather.IceFraction = Bounded(weather.IceFraction, 0.0f, 1.0f, defaults.IceFraction);
		weather.StormIntensity = Bounded(weather.StormIntensity, 0.0f, 1.0f, defaults.StormIntensity);
		weather.HailIntensity = Bounded(weather.HailIntensity, 0.0f, 1.0f, defaults.HailIntensity);
		weather.LightningRate = Bounded(weather.LightningRate, 0.0f, 10.0f, defaults.LightningRate);
		weather.ExtentMetres.X = Bounded(weather.ExtentMetres.X, 1.0f, 1048576.0f, defaults.ExtentMetres.X);
		weather.ExtentMetres.Y = Bounded(weather.ExtentMetres.Y, 1.0f, 1048576.0f, defaults.ExtentMetres.Y);
		weather.ExtentMetres.Z = Bounded(weather.ExtentMetres.Z, 1.0f, 1048576.0f, defaults.ExtentMetres.Z);
		weather.WindMetresPerSecond.X =
			Bounded(weather.WindMetresPerSecond.X, -64.0f, 64.0f, defaults.WindMetresPerSecond.X);
		weather.WindMetresPerSecond.Y =
			Bounded(weather.WindMetresPerSecond.Y, -16.0f, 16.0f, defaults.WindMetresPerSecond.Y);
		weather.WindMetresPerSecond.Z =
			Bounded(weather.WindMetresPerSecond.Z, -64.0f, 64.0f, defaults.WindMetresPerSecond.Z);
		weather.VapourMixingRatio = std::min(weather.VapourMixingRatio, weather.VapourScale);
		weather.FeatureCells = std::bit_floor(std::clamp(weather.FeatureCells, 1u, 1024u));
		weather.TickRate = std::clamp(weather.TickRate, 1u, 120u);
		weather.MaximumResidentBricks = std::clamp(weather.MaximumResidentBricks, 1u, 65536u);
		weather.MaximumLod = std::clamp(weather.MaximumLod, 0u, 8u);
		weather.ShadowCascades = std::clamp(weather.ShadowCascades, 1u, 4u);
		weather.ShadowResolution = std::bit_floor(std::clamp(weather.ShadowResolution, 32u, 2048u));
		weather.DefinitionRevision = std::max(weather.DefinitionRevision, 1u);
		weather.TerrainRevision = std::max(weather.TerrainRevision, 1u);
		if (weather.BoundaryX != WeatherBoundary::Periodic && weather.BoundaryX != WeatherBoundary::Closed &&
			weather.BoundaryX != WeatherBoundary::Open)
			weather.BoundaryX = defaults.BoundaryX;
		if (weather.BoundaryZ != WeatherBoundary::Periodic && weather.BoundaryZ != WeatherBoundary::Closed &&
			weather.BoundaryZ != WeatherBoundary::Open)
			weather.BoundaryZ = defaults.BoundaryZ;
		if (weather.TopBoundary != WeatherTopBoundary::Closed &&
			weather.TopBoundary != WeatherTopBoundary::Escape)
			weather.TopBoundary = defaults.TopBoundary;
		if (weather.Domain != WeatherDomain::Bounded && weather.Domain != WeatherDomain::Horizon)
			weather.Domain = defaults.Domain;
		weather.HorizonDistanceMetres =
			Bounded(weather.HorizonDistanceMetres, 256.0f, 262144.0f, defaults.HorizonDistanceMetres);
		weather.GroundVapourFluxKilogramsPerSquareMetreSecond = Bounded(
			weather.GroundVapourFluxKilogramsPerSquareMetreSecond,
			0,
			1,
			defaults.GroundVapourFluxKilogramsPerSquareMetreSecond
		);
		weather.RainFallSpeedMetresPerSecond =
			Bounded(weather.RainFallSpeedMetresPerSecond, 0, 64, defaults.RainFallSpeedMetresPerSecond);
		weather.CellStrength = Bounded(weather.CellStrength, 0.0f, 1.0f, defaults.CellStrength);
		weather.CellSpacingMetres =
			Bounded(weather.CellSpacingMetres, 16.0f, 1048576.0f, defaults.CellSpacingMetres);
		weather.CellLifetimeSeconds =
			Bounded(weather.CellLifetimeSeconds, 60.0f, 86400.0f, defaults.CellLifetimeSeconds);
		weather.CellUpdraftMetresPerSecond =
			Bounded(weather.CellUpdraftMetresPerSecond, 0.0f, 64.0f, defaults.CellUpdraftMetresPerSecond);
		weather.ColdPoolCelsius = Bounded(weather.ColdPoolCelsius, 0.0f, 30.0f, defaults.ColdPoolCelsius);
		weather.ColdPoolDepthMetres =
			Bounded(weather.ColdPoolDepthMetres, 1.0f, 16384.0f, defaults.ColdPoolDepthMetres);
		weather.FrontDropCelsius =
			Bounded(weather.FrontDropCelsius, -30.0f, 30.0f, defaults.FrontDropCelsius);
		weather.FrontHeadingDegrees =
			Bounded(weather.FrontHeadingDegrees, -360.0f, 360.0f, defaults.FrontHeadingDegrees);
		weather.FrontOffsetMetres =
			Bounded(weather.FrontOffsetMetres, -1048576.0f, 1048576.0f, defaults.FrontOffsetMetres);
		weather.FrontSpeedMetresPerSecond =
			Bounded(weather.FrontSpeedMetresPerSecond, 0.0f, 64.0f, defaults.FrontSpeedMetresPerSecond);
		weather.FrontWidthMetres =
			Bounded(weather.FrontWidthMetres, 1.0f, 262144.0f, defaults.FrontWidthMetres);
		weather.RainEvaporation = Bounded(weather.RainEvaporation, 0.0f, 1.0f, defaults.RainEvaporation);
		weather.SoundingLevels = std::min(weather.SoundingLevels, MAX_WEATHER_LEVELS);
		for (uint32_t index = 0; index < MAX_WEATHER_LEVELS; ++index) {
			WeatherLevel &level = weather.Levels[index];
			const WeatherLevel &fallback = defaults.Levels[index];
			level.AltitudeMetres =
				Bounded(level.AltitudeMetres, -16384.0f, 65536.0f, fallback.AltitudeMetres);
			level.TemperatureCelsius =
				Bounded(level.TemperatureCelsius, -100.0f, 60.0f, fallback.TemperatureCelsius);
			level.VapourMixingRatio = std::min(
				Bounded(level.VapourMixingRatio, 0.0f, 0.1f, fallback.VapourMixingRatio), weather.VapourScale
			);
			level.WindMetresPerSecond.X =
				Bounded(level.WindMetresPerSecond.X, -64.0f, 64.0f, fallback.WindMetresPerSecond.X);
			level.WindMetresPerSecond.Y =
				Bounded(level.WindMetresPerSecond.Y, -16.0f, 16.0f, fallback.WindMetresPerSecond.Y);
			level.WindMetresPerSecond.Z =
				Bounded(level.WindMetresPerSecond.Z, -64.0f, 64.0f, fallback.WindMetresPerSecond.Z);
		}
		if (!weather.LayerName.IsValid() || weather.LayerName.Text().size() > MAX_WEATHER_LAYER_NAME_BYTES)
			weather.LayerName = defaults.LayerName;
		return weather;
	}

	bool ValidWeatherCompute(const WeatherCompute &weather) {
		return Finite(weather) && weather.AlgorithmVersion == 1 &&
			   (weather.BoundaryX == WeatherBoundary::Periodic ||
				weather.BoundaryX == WeatherBoundary::Closed || weather.BoundaryX == WeatherBoundary::Open) &&
			   (weather.BoundaryZ == WeatherBoundary::Periodic ||
				weather.BoundaryZ == WeatherBoundary::Closed || weather.BoundaryZ == WeatherBoundary::Open) &&
			   (weather.TopBoundary == WeatherTopBoundary::Closed ||
				weather.TopBoundary == WeatherTopBoundary::Escape) &&
			   (weather.Mode == WeatherMode::Procedural || weather.Mode == WeatherMode::Stateful) &&
			   (weather.Domain == WeatherDomain::Bounded || weather.Domain == WeatherDomain::Horizon) &&
			   ClampedWeatherCompute(weather) == weather;
	}

	void RegisterWeatherComputeProperties(ecs::ClassId owner) {
		ecs::EnumTable::Register(
			WeatherModeEnum().Text(), std::array<std::string_view, 2>{"Procedural", "Stateful"}
		);
		ecs::EnumTable::Register(
			"WeatherBoundary", std::array<std::string_view, 3>{"Periodic", "Closed", "Open"}
		);
		ecs::EnumTable::Register("WeatherTopBoundary", std::array<std::string_view, 2>{"Closed", "Escape"});
		ecs::EnumTable::Register("WeatherDomain", std::array<std::string_view, 2>{"Bounded", "Horizon"});
		ecs::Classes::Computed(owner, BoundaryProperty<&WeatherCompute::Domain>("Domain", "WeatherDomain"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::HorizonDistanceMetres>("HorizonDistanceMetres")
		);
		ecs::Classes::Computed(
			owner, BoundaryProperty<&WeatherCompute::BoundaryX>("BoundaryX", "WeatherBoundary")
		);
		ecs::Classes::Computed(
			owner, BoundaryProperty<&WeatherCompute::BoundaryZ>("BoundaryZ", "WeatherBoundary")
		);
		ecs::Classes::Computed(
			owner, BoundaryProperty<&WeatherCompute::TopBoundary>("TopBoundary", "WeatherTopBoundary")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::TerrainRevision>("TerrainRevision"));
		ecs::Classes::Computed(
			owner,
			WeatherProperty<&WeatherCompute::GroundVapourFluxKilogramsPerSquareMetreSecond>(
				"GroundVapourFluxKilogramsPerSquareMetreSecond"
			)
		);
		ecs::Classes::Computed(
			owner,
			WeatherProperty<&WeatherCompute::RainFallSpeedMetresPerSecond>("RainFallSpeedMetresPerSecond")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::SoundingLevels>("SoundingLevels"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::AltitudeMetres, 0>("Level1AltitudeMetres")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::TemperatureCelsius, 0>("Level1TemperatureCelsius")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::VapourMixingRatio, 0>("Level1VapourMixingRatio")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::WindMetresPerSecond, 0>("Level1WindMetresPerSecond")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::AltitudeMetres, 1>("Level2AltitudeMetres")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::TemperatureCelsius, 1>("Level2TemperatureCelsius")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::VapourMixingRatio, 1>("Level2VapourMixingRatio")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::WindMetresPerSecond, 1>("Level2WindMetresPerSecond")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::AltitudeMetres, 2>("Level3AltitudeMetres")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::TemperatureCelsius, 2>("Level3TemperatureCelsius")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::VapourMixingRatio, 2>("Level3VapourMixingRatio")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::WindMetresPerSecond, 2>("Level3WindMetresPerSecond")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::AltitudeMetres, 3>("Level4AltitudeMetres")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::TemperatureCelsius, 3>("Level4TemperatureCelsius")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::VapourMixingRatio, 3>("Level4VapourMixingRatio")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherLevel::WindMetresPerSecond, 3>("Level4WindMetresPerSecond")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::CellStrength>("CellStrength"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::CellSpacingMetres>("CellSpacingMetres")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::CellLifetimeSeconds>("CellLifetimeSeconds")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::CellUpdraftMetresPerSecond>("CellUpdraftMetresPerSecond")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::ColdPoolCelsius>("ColdPoolCelsius"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::ColdPoolDepthMetres>("ColdPoolDepthMetres")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::FrontDropCelsius>("FrontDropCelsius"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::FrontHeadingDegrees>("FrontHeadingDegrees")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::FrontOffsetMetres>("FrontOffsetMetres")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::FrontSpeedMetresPerSecond>("FrontSpeedMetresPerSecond")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::FrontWidthMetres>("FrontWidthMetres"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::RainEvaporation>("RainEvaporation"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::CellSizeMetres>("CellSizeMetres"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::BaseHeightMetres>("BaseHeightMetres"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::ThicknessMetres>("ThicknessMetres"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::ExtentMetres>("ExtentMetres"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::Seed>("Seed"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::Coverage>("Coverage"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::CondensateScale>("CondensateScale"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::VapourMixingRatio>("VapourMixingRatio")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::VapourScale>("VapourScale"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::BaseTemperatureCelsius>("BaseTemperatureCelsius")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::BasePressureHectopascals>("BasePressureHectopascals")
		);
		ecs::Classes::Computed(
			owner,
			WeatherProperty<&WeatherCompute::TemperatureLapseCelsiusPerKilometre>(
				"TemperatureLapseCelsiusPerKilometre"
			)
		);
		ecs::Classes::Computed(
			owner,
			WeatherProperty<&WeatherCompute::TemperatureVariationCelsius>("TemperatureVariationCelsius")
		);
		ecs::Classes::Computed(
			owner,
			WeatherProperty<&WeatherCompute::PressureVariationHectopascals>("PressureVariationHectopascals")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::TurbulenceMetresPerSecond>("TurbulenceMetresPerSecond")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::ShearMetresPerSecond>("ShearMetresPerSecond")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::LiftMetresPerSecond>("LiftMetresPerSecond")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::FrontContrast>("FrontContrast"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::GrowthRate>("GrowthRate"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::TimeScale>("TimeScale"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::MaintenanceSeconds>("MaintenanceSeconds")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::LodError>("LodError"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::ShadowStrength>("ShadowStrength"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::ShadowDistanceMetres>("ShadowDistanceMetres")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::ShadowUpdateSeconds>("ShadowUpdateSeconds")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::AtmosphereDensityStrength>("AtmosphereDensityStrength")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::AtmosphereHazeStrength>("AtmosphereHazeStrength")
		);
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::AtmosphereGlareSuppression>("AtmosphereGlareSuppression")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::AmbientDimming>("AmbientDimming"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::FogStrength>("FogStrength"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::PrecipitationRate>("PrecipitationRate")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::IceFraction>("IceFraction"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::StormIntensity>("StormIntensity"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::HailIntensity>("HailIntensity"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::LightningRate>("LightningRate"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::WindMetresPerSecond>("WindMetresPerSecond")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::FeatureCells>("FeatureCells"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::TickRate>("TickRate"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::Paused>("Paused"));
		ecs::Classes::Computed(
			owner, WeatherProperty<&WeatherCompute::MaximumResidentBricks>("MaximumResidentBricks")
		);
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::MaximumLod>("MaximumLod"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::ShadowsEnabled>("ShadowsEnabled"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::ShadowResolution>("ShadowResolution"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::ShadowCascades>("ShadowCascades"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::Enabled>("WeatherEnabled"));
		ecs::Classes::Computed(owner, WeatherProperty<&WeatherCompute::LayerName>("LayerName"));
		ecs::Classes::Computed(owner, ModeProperty());
		auto algorithmVersion = WeatherProperty<&WeatherCompute::AlgorithmVersion>("AlgorithmVersion");
		algorithmVersion.Set = nullptr;
		algorithmVersion.Writable = false;
		algorithmVersion.Writes = &ecs::ComponentSet::Intern({});
		ecs::Classes::Computed(owner, algorithmVersion);
		auto definitionRevision = WeatherProperty<&WeatherCompute::DefinitionRevision>("DefinitionRevision");
		definitionRevision.Set = nullptr;
		definitionRevision.Writable = false;
		definitionRevision.Writes = &ecs::ComponentSet::Intern({});
		ecs::Classes::Computed(owner, definitionRevision);

		constexpr ecs::PropertyDoc WEATHER_PROPERTY_DOCS[] = {
			{"Domain",
			 "Bounded draws the authored extent; Horizon draws a procedural layer out to "
			 "HorizonDistanceMetres around the viewer."},
			{"HorizonDistanceMetres", "How far from the viewer a Horizon layer draws clouds, in metres."},
			{"BoundaryX",
			 "What the X edges of the simulated domain do: Periodic wraps, Closed is a wall, Open lets "
			 "air through."},
			{"BoundaryZ",
			 "What the Z edges of the simulated domain do: Periodic wraps, Closed is a wall, Open lets "
			 "air through."},
			{"TopBoundary",
			 "Closed seals the top of the layer; Escape lets air, moisture and heat leave through it."},
			{"TerrainRevision", "Raise it to make a stateful layer accept a new terrain snapshot."},
			{"GroundVapourFluxKilogramsPerSquareMetreSecond",
			 "Water vapour the ground adds, in kilograms per square metre per second, 0 to 1."},
			{"RainFallSpeedMetresPerSecond", "Speed rain falls through the layer, in metres per second."},
			{"CellSizeMetres", "Edge length of one simulation cell, in metres."},
			{"BaseHeightMetres", "Altitude of the cloud layer's base, in metres."},
			{"ThicknessMetres", "Height of the cloud layer, in metres."},
			{"ExtentMetres", "Size of the simulated domain, centred on the layer origin, in metres."},
			{"Seed", "Seed of the weather field; the same seed gives the same weather."},
			{"Coverage", "Share of the sky covered by cloud, 0 to 1."},
			{"CondensateScale",
			 "Condensate concentration at full cloud, in kilograms per cubic metre; sets the encoding "
			 "range."},
			{"VapourMixingRatio",
			 "Background water vapour, in kilograms per kilogram of air, at most VapourScale."},
			{"VapourScale",
			 "Largest vapour mixing ratio represented, in kilograms per kilogram; sets the encoding "
			 "range."},
			{"BaseTemperatureCelsius", "Air temperature at altitude zero, in degrees Celsius."},
			{"BasePressureHectopascals", "Air pressure at altitude zero, in hectopascals."},
			{"TemperatureLapseCelsiusPerKilometre",
			 "Temperature drop per kilometre of altitude, in degrees."},
			{"TemperatureVariationCelsius",
			 "Largest temperature swing from the reference, in degrees Celsius."},
			{"PressureVariationHectopascals", "Largest pressure swing from the reference, in hectopascals."},
			{"TurbulenceMetresPerSecond", "Strength of random wind disturbance, in metres per second."},
			{"ShearMetresPerSecond",
			 "Horizontal wind change across the layer's height, in metres per second."},
			{"LiftMetresPerSecond", "Vertical air speed driven by condensate, in metres per second."},
			{"FrontContrast", "How strongly moving pressure fronts organise the clouds, 0 to 1."},
			{"GrowthRate", "How fast clouds grow and decay, 0 to 1."},
			{"TimeScale", "Speed of the weather clock, 0 to 16; 1 is real time."},
			{"MaintenanceSeconds", "Seconds between the renderer's brick residency maintenance passes."},
			{"LodError",
			 "Largest optical error the renderer accepts when picking a coarser level of detail."},
			{"ShadowStrength", "How dark cloud shadows are, 0 to 1."},
			{"ShadowDistanceMetres", "How far from the camera cloud shadows reach, in metres."},
			{"ShadowUpdateSeconds", "Seconds between cloud shadow map updates."},
			{"AtmosphereDensityStrength",
			 "How much the weather changes the Atmosphere's density, 0 keeps the authored value."},
			{"AtmosphereHazeStrength",
			 "How much the weather changes the Atmosphere's haze, 0 keeps the authored value."},
			{"AtmosphereGlareSuppression",
			 "How much storm charge dims the Atmosphere's glare, 0 keeps the authored value."},
			{"AmbientDimming",
			 "How much the cloud overhead dims ambient light, 0 to 1; 0 keeps the authored ambient."},
			{"FogStrength", "How much the weather drives fog, 0 to 1."},
			{"PrecipitationRate", "Rain or snow rate, in millimetres of water per hour, 0 to 1000."},
			{"IceFraction", "Share of condensate that is frozen, 0 to 1."},
			{"StormIntensity", "Storm forcing, 0 to 1."},
			{"HailIntensity", "Hail growth, 0 to 1; full is up to one impact per second."},
			{"LightningRate", "Most lightning discharges per second at full charge, 0 to 10."},
			{"WindMetresPerSecond",
			 "Prevailing wind, in metres per second; with a sounding, the storm motion."},
			{"SoundingLevels",
			 "How many of the four atmosphere levels are in use, 0 to 4; 0 keeps the linear lapse rate and "
			 "uniform wind."},
			{"Level1AltitudeMetres", "World height of the first sounding level, in metres."},
			{"Level1TemperatureCelsius", "Air temperature at the first sounding level, in degrees Celsius."},
			{"Level1VapourMixingRatio",
			 "Water vapour at the first sounding level, in kilograms per kilogram of dry air."},
			{"Level1WindMetresPerSecond", "Wind at the first sounding level, in metres per second."},
			{"Level2AltitudeMetres", "World height of the second sounding level, in metres."},
			{"Level2TemperatureCelsius", "Air temperature at the second sounding level, in degrees Celsius."},
			{"Level2VapourMixingRatio",
			 "Water vapour at the second sounding level, in kilograms per kilogram of dry air."},
			{"Level2WindMetresPerSecond", "Wind at the second sounding level, in metres per second."},
			{"Level3AltitudeMetres", "World height of the third sounding level, in metres."},
			{"Level3TemperatureCelsius", "Air temperature at the third sounding level, in degrees Celsius."},
			{"Level3VapourMixingRatio",
			 "Water vapour at the third sounding level, in kilograms per kilogram of dry air."},
			{"Level3WindMetresPerSecond", "Wind at the third sounding level, in metres per second."},
			{"Level4AltitudeMetres", "World height of the fourth sounding level, in metres."},
			{"Level4TemperatureCelsius", "Air temperature at the fourth sounding level, in degrees Celsius."},
			{"Level4VapourMixingRatio",
			 "Water vapour at the fourth sounding level, in kilograms per kilogram of dry air."},
			{"Level4WindMetresPerSecond", "Wind at the fourth sounding level, in metres per second."},
			{"CellStrength", "How strongly storm cells form, 0 to 1; 0 has none."},
			{"CellSpacingMetres", "Distance between neighbouring storm cells, in metres."},
			{"CellLifetimeSeconds", "How long one storm cell lives from first cloud to decay, in seconds."},
			{"CellUpdraftMetresPerSecond", "Speed of a mature storm cell's updraft, in metres per second."},
			{"ColdPoolCelsius",
			 "How much colder the rain-cooled outflow under a procedural storm cell is, in degrees; 0 has "
			 "none."},
			{"ColdPoolDepthMetres", "Depth of the rain-cooled outflow above world height zero, in metres."},
			{"FrontDropCelsius",
			 "How much colder the air behind the moving front is, in degrees; negative for a warm front, 0 "
			 "for none."},
			{"FrontHeadingDegrees", "Direction the front moves, 0 toward +X and 90 toward +Z."},
			{"FrontOffsetMetres",
			 "Where the front stands along its heading from the world origin at weather phase zero."},
			{"FrontSpeedMetresPerSecond", "How fast the front moves along its heading."},
			{"FrontWidthMetres", "Width of the front's transition, in metres."},
			{"RainEvaporation",
			 "How freely falling rain evaporates into dry air and cools it, 0 to 1; 0 has none."},
			{"FeatureCells", "Width of cloud features in cells, a power of two from 1 to 1024."},
			{"TickRate", "Weather clock ticks per second, 1 to 120."},
			{"Paused", "Stop the weather clock while keeping its state."},
			{"MaximumResidentBricks", "Most cloud bricks the renderer keeps on the GPU at once."},
			{"MaximumLod", "Coarsest level of detail the renderer may use, 0 to 8."},
			{"ShadowsEnabled", "Whether the clouds cast shadows."},
			{"ShadowResolution",
			 "Texels per side of each cloud shadow cascade, a power of two from 32 to 2048."},
			{"ShadowCascades", "Number of cloud shadow cascades, 1 to 4."},
			{"WeatherEnabled", "Whether the weather contributes at all; off keeps the authored definition."},
			{"LayerName", "Stable name of the layer's purpose, at most 128 bytes."},
			{"Mode",
			 "Procedural rebuilds the weather at any tick; Stateful evolves solver state from "
			 "checkpoints."},
			{"AlgorithmVersion", "Version of the weather evaluation rules, read-only."},
			{"DefinitionRevision", "Counts accepted edits to these settings, read-only."},
		};
		ecs::Classes::Document(owner, WEATHER_PROPERTY_DOCS);
	}
}
