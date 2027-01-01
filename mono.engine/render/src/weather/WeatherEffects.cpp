#include "weather/WeatherFallback.hpp"
#include "weather/WeatherLook.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/weather/WeatherEffects.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWeather.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>

namespace engine::render {
	namespace {
		constexpr float PRECIPITATION_RADIUS_METRES = 64.0f;
		constexpr float PRECIPITATION_HEIGHT_METRES = 48.0f;
		constexpr float CAMERA_TILE_METRES = 16.0f;
		constexpr double LIGHTNING_SECONDS = 0.3;
		constexpr float FOG_HEIGHT_METRES = 40.0f;
		constexpr float GEOMETRY_RAY_METRES = 8192.0f;
		constexpr double SKY_SHADE_SECONDS = 1.0;

		bool Finite(core::Vector3 value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		constexpr uint64_t NO_GEOMETRY = 1469598103934665603ull;

		void FoldGeometry(uint64_t &signature, const scene::DrawInstance &instance) {
			const auto add = [&](float value) {
				signature = (signature ^ std::bit_cast<uint32_t>(value)) * 1099511628211ull;
			};
			const auto turn = instance.Frame.Rotation();
			add(instance.Frame.Position.X);
			add(instance.Frame.Position.Y);
			add(instance.Frame.Position.Z);
			add(turn.x);
			add(turn.y);
			add(turn.z);
			add(turn.w);
			add(instance.HalfExtent.X);
			add(instance.HalfExtent.Y);
			add(instance.HalfExtent.Z);
		}

		uint64_t GeometrySignature(std::span<const scene::DrawInstance> geometry) {
			uint64_t signature = NO_GEOMETRY;
			for (const auto &instance : geometry)
				if (instance.Transparency < 0.5f) FoldGeometry(signature, instance);
			return signature;
		}

		// What may keep the rain off a box: all that stands over, under or in it.
		struct NearbyRows {
			std::array<const scene::DrawInstance *, 256> Rows{};
			size_t Count = 0;
			// Whether there were more than are kept.
			bool Overflow = false;
		};

		NearbyRows RowsNear(const View &view, const core::CFrame &frame, float reach) {
			NearbyRows near;
			for (const auto &instance : view.Instances) {
				if (instance.Transparency >= 0.5f) continue;
				const float radius = instance.HalfExtent.Magnitude();
				const core::Vector3 off = frame.PointToObjectSpace(instance.Frame.Position);
				if (std::abs(off.X) > radius + reach || std::abs(off.Z) > radius + reach) continue;
				if (near.Count == near.Rows.size()) {
					near.Overflow = true;
					break;
				}
				near.Rows[near.Count++] = &instance;
			}
			return near;
		}

		std::optional<float> WeatherBoundHit(
			const scene::DrawInstance &instance,
			core::Vector3 originMetres,
			core::Vector3 velocityMetresPerSecond,
			float maximumSeconds
		) {
			if (instance.Transparency >= 0.5f || !Finite(instance.HalfExtent) || instance.HalfExtent.X <= 0 ||
				instance.HalfExtent.Y <= 0 || instance.HalfExtent.Z <= 0)
				return std::nullopt;
			const auto point = instance.Frame.PointToObjectSpace(originMetres);
			const auto velocity = instance.Frame.VectorToObjectSpace(velocityMetresPerSecond);
			const std::array<float, 3> offsets{point.X, point.Y, point.Z};
			const std::array<float, 3> speeds{velocity.X, velocity.Y, velocity.Z};
			const std::array<float, 3> half{
				instance.HalfExtent.X, instance.HalfExtent.Y, instance.HalfExtent.Z
			};
			float enter = 0, leave = maximumSeconds;
			bool intersects = true;
			for (size_t axis = 0; axis < 3; ++axis) {
				if (std::abs(speeds[axis]) < 0.000001f) {
					if (std::abs(offsets[axis]) > half[axis]) intersects = false;
					continue;
				}
				float first = (-half[axis] - offsets[axis]) / speeds[axis];
				float second = (half[axis] - offsets[axis]) / speeds[axis];
				if (first > second) std::swap(first, second);
				enter = std::max(enter, first);
				leave = std::min(leave, second);
				if (leave < enter) intersects = false;
			}
			return intersects && enter <= leave ? std::optional<float>(enter) : std::nullopt;
		}

		std::optional<float> NearbyWeatherHit(
			std::span<const scene::DrawInstance *const> geometry,
			core::Vector3 origin,
			core::Vector3 velocity,
			float maximumSeconds
		) {
			std::optional<float> nearest;
			for (const auto *instance : geometry) {
				if (const auto hit =
						WeatherBoundHit(*instance, origin, velocity, nearest.value_or(maximumSeconds)))
					nearest = hit;
			}
			return nearest;
		}

		void AppendLightning(
			const weather::StormEvent &event,
			const scene::WeatherClock &clock,
			core::Vector3 eye,
			effects::RibbonBuffer &ribbons,
			std::vector<SceneLight> &lights
		) {
			if (event.Kind != weather::StormEventKind::Lightning || event.Id.Epoch != clock.Epoch ||
				clock.TickRate == 0)
				return;
			const auto age = weather::WeatherEventAgeSeconds(
				event, clock.ElapsedSeconds, clock.ElapsedFractionQ32, clock.Fraction / clock.TickRate
			);
			// A copied Q32 timestamp can fall one quantum below the lifetime boundary.
			if (!age || *age + 1.0 / 4294967296.0 >= LIGHTNING_SECONDS) return;
			std::array<weather::LightningSegment, weather::MAX_LIGHTNING_SEGMENTS> segments{};
			const size_t count = weather::BuildLightningSegments(event, segments);
			const float fade = 1.0f - float(*age / LIGHTNING_SECONDS);
			const uint32_t colour = 0x00FFF3E5u | (uint32_t(std::lround(fade * 255.0f)) << 24u);
			for (size_t index = 0; index < count; ++index) {
				const auto &segment = segments[index];
				const auto midpoint = (segment.StartMetres + segment.EndMetres) * 0.5f;
				const auto tangent = segment.EndMetres - segment.StartMetres;
				auto side = tangent.Cross(eye - midpoint);
				const float length = side.Magnitude();
				side = length > 0.0001f ? side / length : core::Vector3{1, 0, 0};
				side = side * (segment.Branch ? 0.15f : 0.4f);
				const auto first = static_cast<uint32_t>(ribbons.Vertices.size());
				ribbons.Vertices.push_back({segment.StartMetres - side, {0, 0}, colour});
				ribbons.Vertices.push_back({segment.StartMetres + side, {0, 1}, colour});
				ribbons.Vertices.push_back({segment.EndMetres - side, {1, 0}, colour});
				ribbons.Vertices.push_back({segment.EndMetres + side, {1, 1}, colour});
				effects::RibbonRun run;
				run.First = first;
				run.Count = 4;
				run.Additive = true;
				run.FaceCamera = true;
				ribbons.Runs.push_back(run);
			}
			if (count != 0 && lights.size() < MAX_SCENE_LIGHTS) {
				SceneLight flash;
				flash.Position = event.EndMetres + core::Vector3{0, 8, 0};
				flash.Range = 512;
				flash.Colour = {15 * fade, 16 * fade, 18 * fade};
				lights.push_back(flash);
			}
		}

		// Advances `shade` to this frame and returns the share of sky light left at `eye`.
		float UpdateSkyShade(
			ecs::Store &store, const scene::Environment &environment, core::Vector3 eye, SkyShade &shade
		) {
			const auto &controls = environment.Weather;
			if (!VisibleWeatherMedium(environment) || !(controls.AmbientDimming > 0)) {
				shade = {};
				return 1.0f;
			}
			const auto look = WeatherLookOf(environment, controls);
			// The eye in the field's own heights: a drawn layer can be moved and stretched.
			const core::Vector3 viewer{eye.X, look.Canonical(eye.Y), eye.Z};
			const auto &clock = environment.Clock;
			const auto time = store.Time();
			const bool sameLayer = shade.Active && shade.World == store.Identity() &&
								   shade.Provider == environment.CloudProvider && shade.Epoch == clock.Epoch;
			const bool sameField =
				sameLayer && shade.Tick == clock.Tick && shade.Definition == controls.DefinitionRevision;
			const bool jumped =
				!sameLayer || time.Elapsed < shade.Seconds ||
				(shade.Cloud && (eye - shade.EyeMetres).Magnitude() > shade.Cloud->SpacingMetres);
			if (!sameField || !shade.Cloud || !shade.Cloud->Covers(viewer)) {
				shade.Cloud = weather::QueryOverheadCloud(store, environment.CloudProvider, viewer);
				core::Metrics::Count("weather.effects.overhead_samples", 1);
			}
			const float scale = environment.CloudLayer.Density *
								std::clamp(environment.CloudLayer.Cover, 0.0f, 1.0f) / look.Vertical.x;
			const float target =
				shade.Cloud ? weather::SkyLightBelow(*shade.Cloud, viewer, scale, controls.AmbientDimming)
							: 1.0f;
			// A world that is not being shown live has no frame time and eases by its ticks.
			const double step = time.FrameDelta > 0 ? double(time.FrameDelta) : time.Elapsed - shade.Seconds;
			const float left = target - shade.Share;
			// No time passing means a still image, which shows the weather it is asked for.
			if (jumped || !(step > 0) || std::abs(left) < 0.001f)
				shade.Share = target;
			else
				shade.Share += left * static_cast<float>(1.0 - std::exp(-step / SKY_SHADE_SECONDS));
			shade.Active = true;
			shade.World = store.Identity();
			shade.Provider = environment.CloudProvider;
			shade.Epoch = clock.Epoch;
			shade.Tick = clock.Tick;
			shade.Definition = controls.DefinitionRevision;
			shade.EyeMetres = eye;
			shade.Seconds = time.Elapsed;
			return shade.Share;
		}

		// The particles of an emission in a box, and the paths left to them by the geometry.
		std::optional<GpuParticleFieldView> PrecipitationPacket(
			const View &view,
			const weather::PrecipitationEmission &emission,
			const core::CFrame &frame,
			uint32_t maximumParticles,
			float scale,
			const scene::GpuParticleField *authored,
			uint64_t &signature
		) {
			const core::Vector3 centre = frame.Position;
			const core::Vector3 above = frame.VectorToWorldSpace({0, 1, 0});
			auto field = weather::BuildPrecipitationParticles(
				emission,
				{PRECIPITATION_RADIUS_METRES, PRECIPITATION_HEIGHT_METRES, PRECIPITATION_RADIUS_METRES},
				maximumParticles,
				authored
			);
			if (!field || !field->Enabled) return std::nullopt;
			// One broad pass bounds the spawn-sample trajectory queries. Capacity
			// exhaustion suppresses cosmetic drops rather than assuming no roof.
			const NearbyRows near = RowsNear(view, frame, std::max(field->HalfExtent.X, field->HalfExtent.Z));
			const std::span<const scene::DrawInstance *const> nearby(near.Rows.data(), near.Count);
			const bool overflow = near.Overflow;
			core::Metrics::Count("weather.effects.occlusion_candidates", near.Count);
			if (overflow) core::Metrics::Count("weather.effects.occlusion_capacity_refused", 1);
			std::erase_if(field->SpawnSamples, [&](scene::GpuParticleSpawnSample &spawn) {
				const auto world = centre + frame.VectorToWorldSpace(spawn.Position);
				if (overflow || NearbyWeatherHit(nearby, world, above, GEOMETRY_RAY_METRES)) return true;
				const auto velocity = frame.VectorToWorldSpace(spawn.Velocity) + emission.WindMetresPerSecond;
				if (const auto hit = NearbyWeatherHit(nearby, world, velocity, spawn.Lifetime))
					spawn.Lifetime = std::min(spawn.Lifetime, std::max(0.0f, *hit - 0.01f));
				return spawn.Lifetime < 0.01f;
			});
			if (field->SpawnSamples.empty()) return std::nullopt;
			GpuParticleFieldView packet;
			packet.Precipitation = {
				.BoundMillimetresPerHour = weather::PopulationMillimetresPerHour(emission, maximumParticles),
				.Particles = weather::PopulationParticles(emission, maximumParticles),
				.Scale = scale,
				.PathWindMetresPerSecond = emission.WindMetresPerSecond,
				.AuthoredSamples = authored != nullptr && !authored->SpawnSamples.empty(),
				.SizedStones = authored == nullptr
			};
			packet.Field = std::move(*field);
			packet.Frame = frame;
			packet.DefinitionRevision = ++signature;
			return packet;
		}

		// The particles that show a weather's precipitation round `centre`: how many, how they look and
		// the paths left to them by the geometry. Which of them show, as what and how fast is decided on
		// the device from the weather itself.
		std::optional<GpuParticleFieldView>
		CollectPrecipitation(ecs::Store &store, const View &view, core::Vector3 centre, uint64_t &signature) {
			const auto &environment = view.Lighting.EnvironmentState;
			const auto &controls = environment.Weather;
			// An authored field drawing this weather's precipitation supplies its look, layers, seed,
			// bounds, following, spawn samples, its population cap and a rate scale.
			bool enabled = true;
			float scale = 1.0f;
			uint32_t maximumParticles = 1048576;
			const scene::GpuParticleField *authored = nullptr;
			store.Each<const scene::GpuParticleSource, const scene::GpuParticleField>(
				[&](ecs::Entity, const scene::GpuParticleSource &link, const scene::GpuParticleField &look) {
					if (authored != nullptr || link.Source != environment.CloudProvider) return;
					enabled = look.Enabled;
					scale = std::max(link.Scale, 0.0f);
					maximumParticles = look.RequestedCount;
					authored = &look;
				}
			);
			if (!enabled) return std::nullopt;
			auto emission = weather::PrecipitationEmissionOf(controls, scale, centre.Y);
			// The samples belong to the weather layer, so a particle keeps its path across maintenance.
			emission.SpawnSeed = weather::Hash(
				controls.Seed ^ weather::WeatherLayerKey(controls.LayerName.Text()) ^ 0x50524543u
			);
			core::CFrame frame;
			frame.Position = centre;
			auto packet =
				PrecipitationPacket(view, emission, frame, maximumParticles, scale, authored, signature);
			if (packet) packet->Source = environment.CloudProvider;
			return packet;
		}
		// How hard it falls when every particle there is shows, in mm/h, where snow counts for more.
		// Shown are as many as the root of the share of that, or light rain could not be seen.
		constexpr float PLANET_FULL_RAIN = scene::PLANET_RAIN_MILLIMETRES_PER_HOUR;
		constexpr float PLANET_FULL_SNOW = PLANET_FULL_RAIN * scene::PLANET_SNOW_SHARE;
		// What stands for that population, by which `weather::BuildPrecipitationParticles` sizes it.
		constexpr float PLANET_POPULATION_RATE = 8.0f;
		// How fast rain comes and goes, and how far an eye moves at once before it is at another place.
		constexpr double PLANET_FALL_SECONDS = 1.2;
		constexpr double PLANET_FALL_JUMP_METRES = 200.0;

		// Brings `fall` to this frame. False where there is no planet with clouds.
		void UpdatePlanetFall(
			ecs::Store &store, const scene::Environment &environment, core::Vector3 eye, PlanetFall &fall
		) {
			const auto *const body = scene::HasPlanetClouds(environment) && environment.Rain.Enabled &&
											 environment.Rain.Strength > 0
										 ? environment.Planets.Nearest({eye.X, eye.Y, eye.Z})
										 : nullptr;
			if (body == nullptr) {
				fall = {};
				return;
			}
			const core::Vector3 up = environment.Planets.UpAt({eye.X, eye.Y, eye.Z});
			const double altitude = environment.Planets.AltitudeAt({eye.X, eye.Y, eye.Z});
			scene::PlanetWeatherAt here;
			if (altitude < scene::PlanetAirTop(environment, body->Planet)) {
				scene::PlanetLand land = scene::PlanetLandOf(store, body->Planet);
				if (land.State != scene::PlanetLandState::Awaited)
					if (const auto weather = scene::PlanetWeather::Of(
							environment,
							body->Planet,
							scene::PlanetGround::Make(body->Planet, std::move(land.Map))
						))
						here = weather->At({up.X, up.Y, up.Z}, altitude);
			}
			const auto time = store.Time();
			const world::WorldPoint at = world::WorldPointOf(store, eye);
			const double moved = std::hypot(at.X - fall.Eye.X, at.Y - fall.Eye.Y, at.Z - fall.Eye.Z);
			const double step = time.FrameDelta > 0 ? double(time.FrameDelta) : time.Elapsed - fall.Seconds;
			// No time passing means a still image, which shows the weather it is asked for.
			const bool jumped =
				fall.World != store.Identity() || moved > PLANET_FALL_JUMP_METRES || !(step > 0);
			const float share = jumped ? 1.0f : float(1.0 - std::exp(-step / PLANET_FALL_SECONDS));
			const auto follow = [&](float &rate, float target) {
				rate += (target - rate) * share;
				if (target <= 0.0f && rate < 0.02f) rate = 0.0f;
			};
			follow(fall.Rain, here.RainMillimetresPerHour);
			follow(fall.Snow, here.SnowMillimetresPerHour);
			fall.Along = up * -1.0f;
			fall.Eye = at;
			fall.World = store.Identity();
			fall.Seconds = time.Elapsed;
		}

		// The drops and flakes of a planet about the eye, in a box that stands on the local ground.
		void CollectPlanetFall(ecs::Store &store, const View &view, WeatherEffectsFrame &frame) {
			const auto &environment = view.Lighting.EnvironmentState;
			const core::Vector3 eye = view.VisibilityCameraFrame().Position;
			if (!Finite(eye)) return;
			UpdatePlanetFall(store, environment, eye, frame.Fall);
			PlanetFall &fall = frame.Fall;
			if (!fall.Falls()) {
				frame.Precipitation.reset();
				fall.Collected = false;
				return;
			}
			const core::Vector3 up = fall.Along * -1.0f;
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			// It waits for the eye to go half a tile, which then still has this much of it below. A corner
			// of a tile could be far over the eye where down is not along an axis.
			const core::Vector3 centre =
				eye + up * (PRECIPITATION_HEIGHT_METRES * 0.5f - 0.75f * CAMERA_TILE_METRES);
			const core::CFrame box(centre, glm::rotation(glm::vec3{0, 1, 0}, glm::vec3{up.X, up.Y, up.Z}));
			// Under a roof there is no packet, and that is not worked out again each frame either.
			bool rebuild = !fall.Collected || frame.World != store.Identity() ||
						   (centre - frame.CentreMetres).Magnitude() > 0.5f * CAMERA_TILE_METRES ||
						   (frame.Precipitation &&
							world::MoveBetween(frame.Precipitation->Origin, origin) != core::Vector3{});
			// Roofs that move are looked for again each half second.
			const uint64_t tick = uint64_t(fall.Seconds * 2.0);
			if (rebuild || frame.Tick != tick) {
				const NearbyRows near = RowsNear(view, box, PRECIPITATION_RADIUS_METRES);
				uint64_t geometry = NO_GEOMETRY;
				for (size_t index = 0; index < near.Count; ++index)
					FoldGeometry(geometry, *near.Rows[index]);
				rebuild = rebuild || geometry != frame.Geometry;
				frame.Geometry = geometry;
				frame.Tick = tick;
			}
			if (rebuild) {
				weather::PrecipitationEmission emission;
				emission.BoundMillimetresPerHour = PLANET_POPULATION_RATE;
				emission.SpawnSeed = weather::Hash(environment.CloudVolume.Seed ^ 0x504c4e54u);
				frame.Precipitation =
					PrecipitationPacket(view, emission, box, 1048576, 1.0f, nullptr, frame.Signature);
				frame.World = store.Identity();
				frame.CentreMetres = centre;
				fall.Collected = true;
				core::Metrics::Count("weather.effects.rebuild", 1);
				if (frame.Precipitation) {
					frame.Precipitation->Origin = origin;
					frame.Precipitation->Source = environment.CloudProvider;
				}
			}
			if (!frame.Precipitation) return;
			GpuParticleFieldView &packet = *frame.Precipitation;
			const auto shown = [](float rate, float full) {
				return PLANET_POPULATION_RATE * std::sqrt(std::clamp(rate / full, 0.0f, 1.0f));
			};
			packet.Precipitation.Even = true;
			packet.Precipitation.Rates = {
				shown(fall.Rain, PLANET_FULL_RAIN), shown(fall.Snow, PLANET_FULL_SNOW), 0.0f
			};
			packet.Seconds = fall.Seconds;
			packet.Effect = environment.CloudEffect;
		}

		// Leaves the sky's own colour behind for the cloud, which is lit from above.
		void DimSkyAmbient(scene::WorldLighting &lighting, float share) {
			auto &ambient = lighting.OutdoorAmbient;
			lighting.EnvironmentState.SkyAmbientAboveCloud = ambient;
			ambient = {ambient.R * share, ambient.G * share, ambient.B * share};
		}
	}

	std::optional<float> WeatherGeometryHit(
		std::span<const scene::DrawInstance> geometry,
		core::Vector3 originMetres,
		core::Vector3 velocityMetresPerSecond,
		float maximumSeconds
	) {
		if (!Finite(originMetres) || !Finite(velocityMetresPerSecond) || !std::isfinite(maximumSeconds) ||
			maximumSeconds <= 0)
			return std::nullopt;
		std::optional<float> nearest;
		for (const auto &instance : geometry) {
			if (const auto hit = WeatherBoundHit(
					instance, originMetres, velocityMetresPerSecond, nearest.value_or(maximumSeconds)
				))
				nearest = hit;
		}
		return nearest;
	}

	void CollectWeatherEffects(
		ecs::Store &store,
		const View &view,
		WeatherEffectsFrame &frame,
		effects::RibbonBuffer &ribbons,
		std::vector<SceneLight> &lights
	) {
		ENGINE_PROFILE_CAT("weather consumers collect", core::ProfileCategory::Weather);
		const auto &environment = view.Lighting.EnvironmentState;
		if (!environment.HasWeatherCompute || !environment.Weather.Enabled) {
			if (environment.Planets.Any())
				CollectPlanetFall(store, view, frame);
			else {
				frame.Fall = {};
				frame.Precipitation.reset();
			}
			frame.Sample.reset();
			frame.Fog.reset();
			frame.Shade = {};
			frame.HasLighting = false;
			return;
		}
		frame.Fall = {};
		const auto &controls = environment.Weather;
		const auto &clock = environment.Clock;
		const auto eye = view.VisibilityCameraFrame().Position;
		if (!Finite(eye)) return;
		const float skyShare = UpdateSkyShade(store, environment, eye, frame.Shade);
		const auto *events = store.Get<weather::WeatherEvents>(environment.CloudProvider);
		const bool needsAir = controls.PrecipitationRate > 0 || controls.FogStrength > 0 ||
							  controls.AtmosphereDensityStrength > 0 || controls.AtmosphereHazeStrength > 0 ||
							  controls.AtmosphereGlareSuppression > 0;
		if (!needsAir) {
			frame.Precipitation.reset();
			frame.Sample.reset();
			frame.Fog.reset();
			frame.HasLighting = skyShare < 1.0f;
			if (frame.HasLighting) {
				frame.Lighting = view.Lighting;
				DimSkyAmbient(frame.Lighting, skyShare);
			}
			if (events)
				for (const auto &event : events->Events)
					AppendLightning(event, clock, eye, ribbons, lights);
			return;
		}
		const core::Vector3 centre{
			std::floor(eye.X / CAMERA_TILE_METRES) * CAMERA_TILE_METRES,
			std::floor(eye.Y / CAMERA_TILE_METRES) * CAMERA_TILE_METRES + PRECIPITATION_HEIGHT_METRES * 0.5f,
			std::floor(eye.Z / CAMERA_TILE_METRES) * CAMERA_TILE_METRES
		};
		// Rows that promise to be as they were are not read again to find that out.
		uint64_t geometry = frame.Geometry;
		if (view.InstanceRevision == 0 || view.InstanceRevision != frame.GeometryRevision ||
			view.Instances.data() != frame.GeometryRows.data() ||
			view.Instances.size() != frame.GeometryRows.size()) {
			ENGINE_DELTA("render.weather.geometry.read");
			geometry = GeometrySignature(view.Instances);
			frame.GeometryRows = view.Instances;
			frame.GeometryRevision = view.InstanceRevision;
		}
		// Half-second emission maintenance stays responsive to geometry, teleports
		// and definition changes; particle motion itself remains a device step.
		const uint64_t maintenanceTicks = std::max(1u, clock.TickRate / 2u);
		const bool rebuild = (!frame.Sample && !frame.Precipitation) || frame.World != store.Identity() ||
							 frame.Epoch != clock.Epoch || frame.Definition != controls.DefinitionRevision ||
							 frame.Geometry != geometry || frame.CentreMetres != centre ||
							 clock.Tick < frame.Tick || clock.Tick - frame.Tick >= maintenanceTicks;
		// A stateful weather has no samples until its first checkpoint arrives.
		if (rebuild || !frame.Sample) {
			const auto ground = WeatherGeometryHit(
				view.Instances, eye + core::Vector3{0, 0.1f, 0}, {0, -1, 0}, GEOMETRY_RAY_METRES
			);
			const float groundHeight = ground ? eye.Y + 0.1f - *ground : 0.0f;
			// Only the eye's own response: air, fog and the rain it stands in. What falls round it is
			// sampled on the device.
			frame.Sample = weather::QueryWeather(store, environment.CloudProvider, eye, groundHeight);
			const auto &sample = frame.Sample;
			frame.Fog.reset();
			if (sample) {
				// Fog exists below an observer flying above it too. Sample the
				// cooled surface air separately from the eye's atmospheric response.
				const auto surfaceAir = controls.FogStrength > 0
											? weather::QueryWeather(
												  store,
												  environment.CloudProvider,
												  core::Vector3{centre.X, groundHeight + 1.0f, centre.Z},
												  groundHeight
											  )
											: std::optional<weather::ConsumerSample>{};
				const float fogHeight = std::min(FOG_HEIGHT_METRES, controls.BaseHeightMetres - groundHeight);
				if (surfaceAir && surfaceAir->FogExtinctionPerMetre > 0 && fogHeight > 0) {
					scene::VolumeState fog;
					fog.Enabled = true;
					fog.Frame.Position = {centre.X, groundHeight + fogHeight * 0.5f, centre.Z};
					fog.HalfExtent = {
						PRECIPITATION_RADIUS_METRES * 2, fogHeight * 0.5f, PRECIPITATION_RADIUS_METRES * 2
					};
					fog.Colour = environment.Air.Colour;
					fog.Density = 1;
					fog.Extinction = surfaceAir->FogExtinctionPerMetre;
					fog.NoiseStrength = 0;
					fog.Falloff = 0.1f;
					frame.Fog = fog;
				}
			}
		}
		if (rebuild) {
			ENGINE_DELTA("render.weather.effects.rebuild");
			frame.Precipitation = CollectPrecipitation(store, view, centre, frame.Signature);
			frame.World = store.Identity();
			frame.Epoch = clock.Epoch;
			frame.Tick = clock.Tick;
			frame.Definition = controls.DefinitionRevision;
			frame.Geometry = geometry;
			frame.CentreMetres = centre;
			core::Metrics::Count("weather.effects.rebuild", 1);
		}
		if (frame.Precipitation)
			frame.Precipitation->VortexCount = static_cast<uint32_t>(scene::CollectVortices(
				store, environment.CloudProvider, scene::WeatherSeconds(clock), frame.Precipitation->Vortices
			));
		// Authored lighting and camera-selected local volumes can change between
		// emission maintenance passes. Compose them freshly from the current copy.
		frame.Lighting = view.Lighting;
		frame.HasLighting = frame.Sample.has_value() || skyShare < 1.0f;
		if (skyShare < 1.0f) DimSkyAmbient(frame.Lighting, skyShare);
		if (frame.Sample) {
			weather::AtmosphereResponse response;
			response.DensityStrength = controls.AtmosphereDensityStrength;
			response.HazeStrength = controls.AtmosphereHazeStrength;
			response.GlareSuppression = controls.AtmosphereGlareSuppression;
			response.DensityPrecedence = response.DensityStrength > 0 ? weather::ResponsePrecedence::Weather
																	  : weather::ResponsePrecedence::Authored;
			response.HazePrecedence = response.HazeStrength > 0 ? weather::ResponsePrecedence::Weather
																: weather::ResponsePrecedence::Authored;
			response.GlarePrecedence = response.GlareSuppression > 0 ? weather::ResponsePrecedence::Weather
																	 : weather::ResponsePrecedence::Authored;
			frame.Lighting.EnvironmentState.Air =
				weather::ApplyAtmosphereResponse(environment.Air, *frame.Sample, response);
			frame.Lighting.EnvironmentState.HasAtmosphere =
				environment.HasAtmosphere || response.DensityStrength > 0 || response.HazeStrength > 0 ||
				response.GlareSuppression > 0;
		}
		if (frame.Fog && frame.Lighting.VolumeCount < scene::MAX_SCENE_VOLUMES)
			frame.Lighting.Volumes[frame.Lighting.VolumeCount++] = *frame.Fog;
		if (frame.Precipitation) {
			frame.Precipitation->Seconds =
				clock.TickRate == 0 ? 0 : (double(clock.Tick) + clock.Fraction) / clock.TickRate;
			// Rain and snow take the grade of the cloud that drops them.
			frame.Precipitation->Effect = environment.CloudEffect;
		}
		if (events) {
			for (const auto &event : events->Events)
				AppendLightning(event, clock, eye, ribbons, lights);
		}
	}
}
