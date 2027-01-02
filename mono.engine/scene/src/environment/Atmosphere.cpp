#include "LightingProviders.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/WallClock.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace engine::scene {

	namespace {
		// The `Lighting` service, or a null entity.
		//
		// By class and never by name, which is this module's fixture rule: a
		// script renaming `Lighting` must not make the sky disappear.
		ecs::Entity LightingService(const ecs::Store &store) {
			return ServiceOf(store, ecs::Classes::Find(core::Name("Lighting")));
		}

		// Brings authored values into the range the header states.
		//
		// **Clamped on read rather than refused on write**, which is `LightingOf`'s
		// rule for `FogStart` and `FogEnd`: these arrive from a save file and a
		// wire as often as from a property setter, and a density above one is a
		// shader reading past the end of a lookup rather than a slightly thick
		// day.
		Atmosphere Clamped(Atmosphere air) {
			air.Density = std::clamp(air.Density, 0.0f, 1.0f);
			air.Offset = std::clamp(air.Offset, -1.0f, 1.0f);
			air.Glare = std::clamp(air.Glare, 0.0f, 10.0f);
			air.Haze = std::clamp(air.Haze, 0.0f, 10.0f);
			return air;
		}

		Clouds Clamped(Clouds sky) {
			sky.Cover = std::clamp(sky.Cover, 0.0f, 1.0f);
			sky.Density = std::clamp(sky.Density, 0.0f, 1.0f);
			sky.WindSpeed = std::max(sky.WindSpeed, 0.0f);
			if (sky.WindDirection.MagnitudeSquared() <= 0.0f) {
				sky.WindDirection = core::Vector2::XAxis;
			}
			return sky;
		}

		CloudCompute Clamped(CloudCompute cloud) {
			cloud.CellSize = std::max(cloud.CellSize, 0.001f);
			cloud.Detail = std::clamp(cloud.Detail, 0.0f, 1.0f);
			cloud.Height = std::clamp(cloud.Height, 0.0f, 1.0f);
			cloud.Thickness = std::clamp(cloud.Thickness, 0.001f, 1.0f);
			cloud.Steps = std::clamp(cloud.Steps, 1u, 64u);
			cloud.Scattering = std::clamp(cloud.Scattering, 0.0f, 1.0f);
			return cloud;
		}

		AtmosphereProcedural Clamped(AtmosphereProcedural air) {
			air.PlanetRadius = std::max(air.PlanetRadius, 1.0f);
			air.Height = std::max(air.Height, 1.0f);
			air.Rayleigh = std::max(air.Rayleigh, 0.0f);
			air.Mie = std::max(air.Mie, 0.0f);
			air.Samples = std::clamp(air.Samples, 1u, 64u);
			return air;
		}

		void PutShadows(const CloudShadows &shadows, WeatherCompute &weather) {
			weather.ShadowsEnabled = shadows.Enabled;
			weather.ShadowStrength = shadows.Strength;
			weather.ShadowDistanceMetres = shadows.DistanceMetres;
			weather.ShadowResolution = shadows.Resolution;
			weather.ShadowCascades = shadows.Cascades;
			weather.ShadowUpdateSeconds = shadows.UpdateSeconds;
		}
	}

	const char *Describe(SkyboxComputeShader shader) {
		switch (shader) {
		case SkyboxComputeShader::Gradient:
			return "Gradient";
		case SkyboxComputeShader::Sunset:
			return "Sunset";
		case SkyboxComputeShader::Night:
			return "Night";
		case SkyboxComputeShader::Nebula:
			return "Nebula";
		case SkyboxComputeShader::Voxel:
			return "Voxel";
		}
		return "Gradient";
	}

	const char *Describe(CloudComputeShader shader) {
		switch (shader) {
		case CloudComputeShader::Cumulus:
			return "Cumulus";
		case CloudComputeShader::Stratus:
			return "Stratus";
		case CloudComputeShader::Storm:
			return "Storm";
		case CloudComputeShader::Voxel:
			return "Voxel";
		}
		return "Cumulus";
	}

	const char *Describe(AtmosphereProceduralShader shader) {
		switch (shader) {
		case AtmosphereProceduralShader::Earth:
			return "Earth";
		case AtmosphereProceduralShader::Thin:
			return "Thin";
		case AtmosphereProceduralShader::Mars:
			return "Mars";
		case AtmosphereProceduralShader::Alien:
			return "Alien";
		}
		return "Earth";
	}

	SkyboxComputeShader SkyboxComputeShaderFromName(const core::Name &name) {
		for (size_t index = 0; index < SKYBOX_COMPUTE_SHADER_COUNT; index++) {
			const auto shader = static_cast<SkyboxComputeShader>(index);
			if (name == core::Name(Describe(shader))) {
				return shader;
			}
		}
		return SkyboxComputeShader::Gradient;
	}

	CloudComputeShader CloudComputeShaderFromName(const core::Name &name) {
		for (size_t index = 0; index < CLOUD_COMPUTE_SHADER_COUNT; index++) {
			const auto shader = static_cast<CloudComputeShader>(index);
			if (name == core::Name(Describe(shader))) {
				return shader;
			}
		}
		return CloudComputeShader::Cumulus;
	}

	AtmosphereProceduralShader AtmosphereProceduralShaderFromName(const core::Name &name) {
		for (size_t index = 0; index < ATMOSPHERE_PROCEDURAL_SHADER_COUNT; index++) {
			const auto shader = static_cast<AtmosphereProceduralShader>(index);
			if (name == core::Name(Describe(shader))) {
				return shader;
			}
		}
		return AtmosphereProceduralShader::Earth;
	}

	core::Vector3 BreezeOf(const Clouds &clouds) {
		const float length = std::hypot(clouds.WindDirection.X, clouds.WindDirection.Y);
		if (!(length > 1e-4f)) return {};
		const float speed = 0.5f * clouds.WindSpeed / length;
		return {clouds.WindDirection.X * speed, 0.0f, clouds.WindDirection.Y * speed};
	}

	namespace {
		// Seconds of the authority's clock since its tick zero: the weather of a planet follows from the
		// time alone, and has to be the same on every client.
		double AuthoritySeconds(const ecs::Store &store) {
			const double elapsed = store.Time().Elapsed;
			const auto *server = store.Resource<world::ServerClock>();
			const auto *replica = store.Resource<world::Replica>();
			if (server == nullptr || replica == nullptr || !replica->Active) return elapsed;
			const auto *heard = store.Resource<world::AuthorityTick>();
			return heard != nullptr && heard->UnixOffset != 0.0
					   ? heard->UnixOffset + elapsed - server->UnixAtTickZero
					   : elapsed;
		}
	}

	Environment EnvironmentOf(const ecs::Store &store) {
		Environment environment;
		environment.CloudTime = store.Time().Elapsed;
		environment.Air.Density = 0.0f;
		environment.CloudLayer.Enabled = false;
		environment.AirCompute.Enabled = false;
		environment.Weather.Enabled = false;
		environment.Planets = LocalPlanetsOf(store);
		environment.Wind = GlobalWindOf(store);
		if (environment.Planets.Any()) environment.CloudTime = AuthoritySeconds(store);

		const ecs::Entity lighting = LightingService(store);
		if (lighting == ecs::NULL_ENTITY) {
			return environment;
		}

		// A `WeatherCompute` that another cloud draws through `CloudSource` is
		// not a drawing provider itself; that cloud draws its field instead.
		//
		// Parts, models and rigs under Lighting are storage and are not
		// entered; see `EachLightingProvider`.
		std::vector<ecs::Entity> drawnWeather;
		EachLightingProvider(store, lighting, [&](ecs::Entity descendant) {
			const CloudSource *link = store.Get<CloudSource>(descendant);
			if (link != nullptr && link->Source != descendant && store.Alive(link->Source) &&
				store.Get<WeatherCompute>(link->Source) != nullptr)
				drawnWeather.push_back(link->Source);
		});
		const auto drawnElsewhere = [&](ecs::Entity candidate) {
			return std::find(drawnWeather.begin(), drawnWeather.end(), candidate) != drawnWeather.end();
		};

		// One tree walk resolves all three independent categories. The first row
		// carrying a category wins even when disabled, so turning a provider off
		// cannot expose a lower sibling unexpectedly.
		EachLightingProvider(store, lighting, [&](ecs::Entity descendant) {
			if (environment.Skybox == SkyboxSource::None) {
				if (const SkyboxTextures *textures = store.Get<SkyboxTextures>(descendant)) {
					environment.Textures = *textures;
					environment.Skybox = SkyboxSource::Textures;
				} else if (const SkyboxCompute *compute = store.Get<SkyboxCompute>(descendant)) {
					environment.SkyCompute = *compute;
					environment.Skybox = SkyboxSource::Compute;
				}
			}

			if (!environment.HasAtmosphere) {
				if (const Atmosphere *air = store.Get<Atmosphere>(descendant)) {
					environment.Air = Clamped(*air);
					environment.HasAtmosphere = true;
					if (const AtmosphereProcedural *compute = store.Get<AtmosphereProcedural>(descendant)) {
						environment.HasAtmosphereCompute = true;
						environment.AirCompute = Clamped(*compute);
					}
				}
			}

			if (!environment.HasClouds) {
				const Clouds *clouds = store.Get<Clouds>(descendant);
				if (clouds != nullptr &&
					!(store.Get<WeatherCompute>(descendant) && drawnElsewhere(descendant))) {
					environment.CloudLayer = Clamped(*clouds);
					environment.HasClouds = true;
					environment.CloudProvider = descendant;
					environment.CloudInstance = descendant;
					environment.CloudEffect = ContentEffectOf(store, descendant);
					environment.CloudShader = ContentShaderOf(store, descendant);
					if (const CloudCompute *compute = store.Get<CloudCompute>(descendant))
						environment.CloudVolume = Clamped(*compute);
					// The weather drawn: this cloud's own, or the one it names.
					// `CloudProvider` is the weather's identity, which is what its
					// events, samples and checkpoints are keyed by.
					ecs::Entity weatherSource = ecs::NULL_ENTITY;
					if (store.Get<WeatherCompute>(descendant) != nullptr) {
						weatherSource = descendant;
					} else if (const CloudSource *link = store.Get<CloudSource>(descendant);
							   link != nullptr && store.Alive(link->Source) &&
							   store.Get<WeatherCompute>(link->Source) != nullptr) {
						weatherSource = link->Source;
					}
					// Every field but the shadow settings belongs to weather, and stays
					// disabled without one.
					if (weatherSource != ecs::NULL_ENTITY) {
						const WeatherCompute *weather = store.Get<WeatherCompute>(weatherSource);
						environment.CloudProvider = weatherSource;
						environment.HasWeatherCompute = true;
						environment.HasWeatherClock = store.Has<WeatherClock>(weatherSource);
						const auto *controls =
							environment.HasWeatherClock ? WeatherControlsOf(store, weatherSource) : weather;
						environment.Weather = *controls;
						environment.Clock = WeatherClockOf(store, weatherSource);
						if (const auto *estimate = store.Get<WeatherClockEstimate>(weatherSource))
							environment.WeatherHistoryRevision = estimate->HistoryRevision;
					}
					// The drawing cloud's own shadow settings replace the weather's, or
					// the defaults.
					if (const CloudShadows *shadows = store.Get<CloudShadows>(descendant))
						PutShadows(*shadows, environment.Weather);
					environment.Weather = ClampedWeatherCompute(environment.Weather);
					if (const CloudRain *rain = store.Get<CloudRain>(descendant))
						environment.Rain = Clamped(*rain);
				}
			}
		});
		return environment;
	}

	CloudShadows Clamped(CloudShadows shadows) {
		// The bounds of the weather they end up in, see `ClampedWeatherCompute`.
		const CloudShadows defaults;
		const auto within = [](float value, float least, float most, float otherwise) {
			return std::isfinite(value) ? std::clamp(value, least, most) : otherwise;
		};
		shadows.Strength = within(shadows.Strength, 0.0f, 1.0f, defaults.Strength);
		shadows.DistanceMetres = within(shadows.DistanceMetres, 0.0f, 1048576.0f, defaults.DistanceMetres);
		shadows.UpdateSeconds = within(shadows.UpdateSeconds, 0.01f, 30.0f, defaults.UpdateSeconds);
		shadows.Resolution = std::clamp(shadows.Resolution, 32u, 2048u);
		shadows.Cascades = std::clamp(shadows.Cascades, 1u, 4u);
		return shadows;
	}

	CloudRain Clamped(CloudRain rain) {
		rain.Strength = std::isfinite(rain.Strength) ? std::clamp(rain.Strength, 0.0f, MAX_CLOUD_RAIN)
													 : CloudRain{}.Strength;
		return rain;
	}

	bool FoldCloudShadows(ecs::Store &store, ecs::Entity shadows) {
		const CloudShadows *settings = store.Get<CloudShadows>(shadows);
		const ecs::Entity cloud = store.ParentOf(shadows);
		if (settings == nullptr || cloud == ecs::NULL_ENTITY || !store.Has<Clouds>(cloud)) return false;
		// A weather that draws itself has had these in its own row all along.
		if (const WeatherCompute *weather = store.Get<WeatherCompute>(cloud)) {
			WeatherCompute wanted = *weather;
			PutShadows(*settings, wanted);
			wanted = ClampedWeatherCompute(wanted);
			if (wanted == *weather) return true;
			// As its properties do, so that caches see a new definition.
			wanted.DefinitionRevision =
				weather->DefinitionRevision == UINT32_MAX ? 1 : weather->DefinitionRevision + 1;
			store.Set(cloud, wanted);
			return true;
		}
		const CloudShadows wanted = Clamped(*settings);
		if (const CloudShadows *held = store.Get<CloudShadows>(cloud); held == nullptr || *held != wanted)
			store.Set(cloud, wanted);
		return true;
	}

	void FoldCloudShadows(ecs::Store &store) {
		if (store.CountMatching<CloudShadows>() == 0) return;
		std::vector<ecs::Entity> retired;
		store.Each<const CloudShadows>([&](ecs::Entity entity, const CloudShadows &) {
			if (!store.Has<Clouds>(entity)) retired.push_back(entity);
		});
		for (const ecs::Entity entity : retired)
			(void)FoldCloudShadows(store, entity);
	}

	ecs::ClassId AtmosphereClass() {
		// Through the one tree registration, for `AttachmentClass`'s reason.
		EnsureClassTree();
		return ecs::Classes::Find(core::Name("Atmosphere"));
	}
}
