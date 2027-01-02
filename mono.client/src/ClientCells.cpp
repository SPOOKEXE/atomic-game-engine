#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <client/Client.hpp>

namespace client {

	bool Client::OpenStreamedWorlds(std::span<const engine::world::WorldId> worlds) {
		using namespace engine;
		// Its own client, because play starts only once every cell is in.
		ContentSession content;
		for (const world::WorldId id : worlds) {
			bool opened = true;
			const auto entered = Universe_->Enter(id, [&](ecs::Store &store) {
				if (!game::IsStreamedWorld(store)) return;
				const bool configured =
					!Settings.ContentSources.empty() || !Settings.ContentPublisherKey.empty();
				if (!content.Client && configured && !BuildContentClient(content)) {
					opened = false;
					return;
				}
				const core::Name name = Universe_->NameOf(id);
				game::CellOpenReport report;
				std::string error;
				opened =
					game::OpenStreamedWorld(store, name.Text(), content.Client.get(), false, report, error);
				if (!opened) ENGINE_ERROR("world '{}' could not be opened: {}", name.Text(), error);
			});
			if (!opened || entered != world::WorldStatus::Ok) return false;
		}
		return true;
	}

	void Client::StreamCells(ContentSession &content, std::span<const engine::world::WorldId> worlds) {
		using namespace engine;
		std::erase_if(content.Cells, [&](const auto &entry) {
			return std::none_of(worlds.begin(), worlds.end(), [&](world::WorldId world) {
				return world.Index == entry.first;
			});
		});
		for (const world::WorldId world : worlds) {
			if (!world.IsValid()) continue;
			(void)Universe_->Enter(world, [&](ecs::Store &store) {
				const scene::StreamingSettings settings = scene::StreamingSettingsOf(store);
				const auto found = content.Cells.find(world.Index);
				if (!settings.Enabled) {
					if (found == content.Cells.end()) return;
					// Streaming was switched off, so this client's own cells go.
					found->second->Streamer.Clear(store, nullptr);
					content.Cells.erase(found);
					return;
				}
				CellView &view =
					found != content.Cells.end()
						? *found->second
						: *content.Cells.emplace(world.Index, std::make_unique<CellView>()).first->second;
				if (view.Tick == store.Time().Tick) return;
				view.Tick = store.Time().Tick;
				view.GraceSeconds = settings.GraceSeconds;

				ENGINE_PROFILE_CAT("stream cells", core::ProfileCategory::Assets);
				view.Sources.clear();
				scene::PortalClosure portals;
				scene::AppendViewerInterest(store, settings, false, view.Sources, &portals);
				// The process that draws this world for another one has no camera
				// and no body in it.
				if (Settings.PresentationSession != 0)
					scene::AppendWindowInterest(store, settings, view.Sources, &portals);
				scene::ExpireStreamingLeases(store);
				scene::AppendLeaseInterest(store, ecs::NULL_ENTITY, true, view.Sources);
				const bool sourced = content.Client && !content.PackagedOnly;
				const game::CellSource source =
					sourced ? game::CellSourceOf(*content.Client) : game::CellSource{};
				view.Streamer.Tick(store, sourced ? &source : nullptr, view.Sources);

				const game::CellStreamerState &state = view.Streamer.State();
				core::Metrics::SetGauge("client.cells.wanted", state.Wanted);
				core::Metrics::SetGauge(
					"client.cells.active", state.Cells[static_cast<size_t>(world::CellState::Active)]
				);
				core::Metrics::SetGauge("client.cells.bytes", static_cast<double>(state.ActiveBytes));
				core::Metrics::SetGauge("client.cells.staged.bytes", static_cast<double>(state.StagedBytes));
				core::Metrics::SetGauge("client.cells.refused", state.Refused);
				core::Metrics::SetGauge("client.cells.portal.views", portals.Views);
				core::Metrics::SetGauge("client.cells.portal.depth", portals.Deepest);
				core::Metrics::SetGauge("client.cells.portal.clipped", portals.Clipped);
			});
		}
	}

	void Client::HoldCellContent(ContentSession &content, engine::world::WorldId world, bool scanned) {
		const auto found = content.Cells.find(world.Index);
		if (found == content.Cells.end()) return;
		CellView &view = *found->second;
		const double now = engine::core::Clock::Seconds();
		if (scanned) view.Residency.Want(content.Wanted, now);
		if (view.Streamer.LeaseRevision() != view.LeaseRevision) {
			// A waiting cell's content is asked for before its instances exist, so
			// it is there when they are.
			view.LeaseRevision = view.Streamer.LeaseRevision();
			view.Names.clear();
			view.Streamer.LeasedContent(view.Names);
			view.Residency.Lease(view.Names, now);
			content.Wanted.insert(content.Wanted.end(), view.Names.begin(), view.Names.end());
		}
		view.Residency.Release(now, view.GraceSeconds, view.Names);
		const engine::core::Name owner = Universe_->NameOf(world);
		for (const engine::core::Name name : view.Names)
			ReleaseAsset(content, name, owner);
		if (!view.Names.empty())
			engine::core::Metrics::Count("client.cells.released", static_cast<double>(view.Names.size()));
		engine::core::Metrics::SetGauge("client.cells.content", static_cast<double>(view.Residency.Count()));
	}
}
