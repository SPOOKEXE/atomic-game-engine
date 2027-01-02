#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/WeatherGround.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/weather/StatefulRuntime.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace engine::game {
	namespace {
		constexpr uint32_t Q16_ONE = 65536;
		constexpr uint64_t MAX_WEATHER_CATCH_UP_TICKS = 32;

		// Every probe straight down as one physics ray batch; triggers are not ground. On a
		// round body down is to its middle, and a height is what is left of the probe's own.
		void GroundHeights(
			const ecs::Store &store,
			std::span<const weather::WeatherGroundProbe> probes,
			std::span<std::optional<float>> heights
		) {
			const size_t count = std::min(probes.size(), heights.size());
			core::Metrics::Count("weather.ground.height_queries", static_cast<double>(count));
			static thread_local std::vector<physics::RaycastRequest> rays;
			static thread_local std::vector<std::optional<physics::ColliderHit>> hits;
			rays.clear();
			const scene::WorldGravity world = scene::WorldGravityOf(store);
			for (size_t at = 0; at < count; ++at)
				rays.push_back(
					{core::Ray{probes[at].Origin, -world.UpAt(probes[at].Origin)}, probes[at].MaximumDistance}
				);
			hits.assign(count, std::nullopt);
			physics::PhysicsQueryParams filter;
			filter.Triggers = physics::QueryTriggers::Exclude;
			physics::RaycastBatch(store, rays, filter, hits);
			for (size_t at = 0; at < count; ++at)
				heights[at] = !hits[at]		  ? std::nullopt
							  : world.Round() ? std::optional(probes[at].Origin.Y - hits[at]->Distance)
											  : std::optional(hits[at]->Position.Y);
		}

		bool MayImpact(const ecs::Store &store, ecs::Entity provider) {
			const auto *controls = scene::WeatherControlsOf(store, provider);
			const auto *clock = store.Get<scene::WeatherClock>(provider);
			if (!controls || !clock || !controls->Enabled || !scene::ValidWeatherClock(*clock) ||
				clock->Paused || clock->TimeScaleQ16 == 0)
				return false;
			const auto *state = store.Get<weather::WeatherRuntimeState>(provider);
			const bool ready = state && state->Ready && state->Epoch == clock->Epoch;
			const uint64_t completed = ready ? state->LastTick : clock->AnchorTick;
			if (clock->Tick <= completed) return false;
			const uint64_t ticks = std::min(MAX_WEATHER_CATCH_UP_TICKS, clock->Tick - completed);
			const double seconds =
				static_cast<double>(ticks) * clock->TimeScaleQ16 / Q16_ONE / clock->TickRate;
			const double charge = ready ? static_cast<double>(state->ChargeQ16) / Q16_ONE : 0;
			const double hail = ready ? static_cast<double>(state->HailGrowthQ16) / Q16_ONE : 0;
			const double roundingBound = static_cast<double>(ticks) / (2 * Q16_ONE);
			// Conservative unit-proxy bounds avoid rebuilding indexes before a discharge can exist.
			return (controls->LightningRate > 0 &&
					charge + seconds * controls->LightningRate * controls->StormIntensity + roundingBound >=
						1) ||
				   (controls->HailIntensity > 0 &&
					hail + seconds * controls->HailIntensity + roundingBound >= 1);
		}

		void PrepareWeatherGround(ecs::Store &store) {
			if (store.AdoptOnly()) return;
			const auto *cache = store.Resource<weather::WeatherRuntimeCache>();
			if (!cache) return;
			const bool queryNeeded =
				std::any_of(cache->Layers.begin(), cache->Layers.end(), [&](const auto &layer) {
					return layer.Compiled && MayImpact(store, layer.Provider);
				});
			if (!queryNeeded) return;
			ENGINE_PROFILE_CAT("weather ground index preparation", core::ProfileCategory::Weather);
			ENGINE_DELTA("game.weather.ground.index");
			InstallWeatherGround(store);
			if (!store.HasResource<physics::PhysicsWorld>()) return;
			// Contacts publish after the solver's earlier index build. Refresh once before const event
			// queries.
			physics::SyncBroadphase(store);
		}

		void PrepareWeatherTerrain(ecs::Store &store) {
			if (store.AdoptOnly()) return;
			store.Observe<weather::StatefulWeatherState>();
			store.Observe<weather::StatefulWeatherCheckpoint>();
			const uint64_t definitions = store.ComponentChangeVersion<scene::WeatherCompute>();
			const uint64_t definitionMembership = store.ComponentMembershipVersion<scene::WeatherCompute>();
			const uint64_t accepted = store.ComponentChangeVersion<scene::WeatherAcceptedDefinition>();
			const uint64_t acceptedMembership =
				store.ComponentMembershipVersion<scene::WeatherAcceptedDefinition>();
			const uint64_t physicalMembership =
				store.ComponentMembershipVersion<weather::StatefulWeatherState>();
			const uint64_t checkpointMembership =
				store.ComponentMembershipVersion<weather::StatefulWeatherCheckpoint>();
			const auto *previous = store.Resource<weather::WeatherGroundQuery>();
			if (previous && previous->Heights && previous->PreparedDefinitionWrites == definitions &&
				previous->PreparedDefinitionMembership == definitionMembership &&
				previous->PreparedAcceptedWrites == accepted &&
				previous->PreparedAcceptedMembership == acceptedMembership &&
				previous->PreparedPhysicalMembership == physicalMembership &&
				previous->PreparedCheckpointMembership == checkpointMembership)
				return;
			bool needed = false;
			store.Each<const scene::WeatherCompute>([&](ecs::Entity provider, const auto &) {
				const auto *controls = scene::WeatherControlsOf(store, provider);
				if (!controls || !controls->Enabled || controls->Mode != scene::WeatherMode::Stateful) return;
				const auto *physical = store.Get<weather::StatefulWeatherState>(provider);
				if (!physical) {
					needed |= !store.Has<weather::StatefulWeatherCheckpoint>(provider);
					return;
				}
				auto normalized = *controls;
				normalized.Enabled = true;
				normalized.Paused = false;
				normalized.TimeScale = 1;
				auto expected =
					weather::MakeSimulationDefinition(normalized, physical->Simulation.Definition.LayerName);
				if (!expected) return;
				expected->WorldEpoch = physical->Simulation.Definition.WorldEpoch;
				expected->Revision = physical->Simulation.Definition.Revision;
				needed |= *expected != physical->Simulation.Definition;
			});
			if (needed) {
				ENGINE_PROFILE_CAT("weather terrain snapshot preparation", core::ProfileCategory::Weather);
				ENGINE_DELTA("game.weather.terrain.snapshot");
				InstallWeatherGround(store);
				if (store.HasResource<physics::PhysicsWorld>()) {
					core::Metrics::Count("weather.terrain.broadphase_syncs", 1);
					physics::SyncBroadphase(store);
				}
			}
			if (auto *query = store.ResourceMutable<weather::WeatherGroundQuery>()) {
				query->PreparedDefinitionWrites = definitions;
				query->PreparedDefinitionMembership = definitionMembership;
				query->PreparedAcceptedWrites = accepted;
				query->PreparedAcceptedMembership = acceptedMembership;
				query->PreparedPhysicalMembership = physicalMembership;
				query->PreparedCheckpointMembership = checkpointMembership;
			}
		}
	}

	void InstallWeatherGround(ecs::Store &store) {
		if (store.AdoptOnly()) return;
		const auto *installed = store.Resource<weather::WeatherGroundQuery>();
		if (!installed || !installed->Heights) store.SetResource(weather::WeatherGroundQuery{GroundHeights});
	}

	void RegisterWeatherGroundSystem(ecs::Scheduler &scheduler) {
		scheduler.Add(
			"weather.terrain",
			ecs::Phase::PreSimulation,
			PrepareWeatherTerrain,
			ecs::SystemOrder{{}, {}, {"weather.stateful"}, {"weather.clock"}}
		);
		scheduler.SetCategory("weather.terrain", core::ProfileCategory::Weather);
		scheduler.Add("weather.ground", ecs::Phase::Animation, PrepareWeatherGround);
		scheduler.SetCategory("weather.ground", core::ProfileCategory::Weather);
	}
}
