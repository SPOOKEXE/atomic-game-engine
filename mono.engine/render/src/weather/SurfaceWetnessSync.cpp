// See `engine/render/weather/SurfaceWetness.hpp`.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "weather/RainGpu.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/weather/SurfaceWetness.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>

#include <algorithm>

namespace engine::render {
	namespace {
		// Strokes one entry holds for its next update; more are dropped oldest first.
		constexpr size_t PENDING_STROKES = 64;
	}

	RainResources &Renderer::Impl::RainState() {
		if (!Rain) {
			Rain = std::make_shared<RainResources>();
			Rain->Device = Device;
		}
		return *Rain;
	}

	size_t SyncSurfaceWetness(Renderer &renderer, ecs::Store &store, core::Name owner) {
		ENGINE_PROFILE_CAT("surface wetness sync", core::ProfileCategory::Weather);
		auto &State = RendererAccess::State(renderer);
		if (!State || State->Device == nullptr) return 0;
		RendererAccess::RequireOwningThread(renderer, "SyncSurfaceWetness");
		RainResources &rain = State->RainState();
		const uint64_t pass = ++rain.SyncPasses[owner.Id()];
		size_t synced = 0;
		std::vector<ecs::Entity> rows;
		store.Each<const scene::SurfaceWetness>([&](ecs::Entity entity,
													const scene::SurfaceWetness &wetness) {
			if (wetness.Enabled) rows.push_back(entity);
		});
		for (const ecs::Entity entity : rows) {
			const ecs::Entity part = store.ParentOf(entity);
			const auto *settings = store.Get<scene::SurfaceWetness>(entity);
			if (part == ecs::NULL_ENTITY || settings == nullptr) continue;
			auto [found, added] = rain.Wetness.try_emplace(WetnessKey{owner.Id(), part.Id});
			WetnessEntry &entry = found->second;
			if (added) ++rain.Generation;
			if (!added && entry.Instance != entity) {
				// Another instance now wets this part: start it from dry.
				rain.Release(entry);
				entry = WetnessEntry{};
			}
			entry.Instance = entity;
			entry.Settings = *settings;
			entry.Seen = pass;
			if (const auto *strokes = store.Get<scene::SurfaceWetnessStrokes>(entity)) {
				const uint32_t newest = strokes->Next - 1;
				const uint32_t oldest = newest >= scene::WETNESS_STROKE_CAPACITY
											? newest - scene::WETNESS_STROKE_CAPACITY + 1
											: 1;
				for (uint32_t serial = std::max(entry.TakenStroke + 1, oldest);
					 serial <= newest && serial != 0;
					 ++serial) {
					const scene::WetnessStroke &stroke =
						strokes->Recent[serial % scene::WETNESS_STROKE_CAPACITY];
					if (stroke.Serial == serial) entry.Pending.push_back(stroke);
				}
				entry.TakenStroke = std::max(entry.TakenStroke, newest);
				if (entry.Pending.size() > PENDING_STROKES)
					entry.Pending.erase(entry.Pending.begin(), entry.Pending.end() - PENDING_STROKES);
			}
			if (const auto *drops = store.Get<scene::SurfaceWetnessDrops>(entity);
				drops != nullptr && drops->Revision != entry.DropsRevision) {
				entry.Drops = drops->Drops;
				entry.DropsRevision = drops->Revision;
			}
			if (!entry.ReadingPublished) {
				if (auto *reading = store.GetMutableImmediate<scene::SurfaceWetnessReading>(entity)) {
					const uint64_t readings = reading->Readings + 1;
					*reading = entry.Reading;
					reading->Readings = readings;
				}
				entry.ReadingPublished = true;
			}
			++synced;
		}
		if (synced > 0) ENGINE_DELTA("render.weather.wetness.sync");
		if (synced > 0) PrepareWetnessPipelines(*State, rain);
		for (auto at = rain.Wetness.begin(); at != rain.Wetness.end();) {
			if (at->first.Owner == owner.Id() && at->second.Seen != pass) {
				rain.Release(at->second);
				at = rain.Wetness.erase(at);
				++rain.Generation;
			} else {
				++at;
			}
		}
		return synced;
	}

	SurfaceWetnessUsage SurfaceWetnessUsageOf(const Renderer &renderer) {
		const auto &State = RendererAccess::State(renderer);
		SurfaceWetnessUsage usage;
		if (!State || !State->Rain) return usage;
		usage.Bytes = State->Rain->Bytes;
		usage.Refused = State->Rain->Refused;
		for (const auto &[key, entry] : State->Rain->Wetness)
			if (entry.State != nullptr) ++usage.States;
		return usage;
	}
}
