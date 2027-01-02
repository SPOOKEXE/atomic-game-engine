#include "FrameProfiler.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Scheduler.hpp>

#include <algorithm>
#include <chrono>
#include <vector>

namespace server {
	using engine::core::FrameGraph;
	using engine::core::FrameReading;
	using engine::core::FrameSpan;
	using engine::core::HeapProfile;

	void FrameProfiler::Start(bool keys) {
		if (!Running) {
			Running = true;
			FrameGraph::SetEnabled(true);
			FrameGraph::SetRecentKept(true);
			HeapProfile::SetSamplingEnabled(true);
		}
		if (!keys || Keys) return;
		Keys = TerminalKeys::Open();
		if (Keys)
			ENGINE_INFO(
				"frame graph: E and Q step through raw, q50, q90 and max of the last {} ticks, F1 saves all "
				"four as Markdown",
				engine::core::FRAME_WINDOW_FRAMES
			);
	}

	void FrameProfiler::AfterTick(engine::world::Universe &worlds) {
		if (!Running) return;
		Systems.Begin();
		const std::vector<engine::world::WorldId> ids = worlds.Worlds();
		for (const engine::world::WorldId id : ids) {
			if (worlds.IsRemote(id)) continue;
			// Told apart by world only where there is more than one.
			const std::string prefix = ids.size() > 1 ? std::string(worlds.NameOf(id).Text()) + ": " : "";
			worlds.Enter(id, [&](engine::ecs::Store &, engine::ecs::Scheduler &scheduler) {
				for (const auto &timing : scheduler.Timings())
					Systems.Put(prefix + std::string(timing.Name), timing.Milliseconds, 1, true);
			});
		}
		// The server's own reports read run totals, so nothing here drains them.
		Counters.AddTotals(engine::core::Metrics::Counters());
		if (Keys) Type(Keys->Read());
	}

	void FrameProfiler::AfterHeapSample() {
		if (!Running) return;
		constexpr int64_t TREE_FLOOR = 16 * 1024;
		Heap.Add({HeapProfile::Totals(), {}, HeapProfile::TreeRows(TREE_FLOOR)});
	}

	void FrameProfiler::Type(std::string_view bytes) {
		Typed.append(bytes);
		for (;;) {
			const ProfilerKeyPress press = DecodeProfilerKey(Typed);
			if (press.Consumed == 0) return;
			Typed.erase(0, press.Consumed);
			switch (press.Pressed) {
			case ProfilerKey::Next:
			case ProfilerKey::Previous:
				Shown = engine::core::StepFrameStatistic(Shown, press.Pressed == ProfilerKey::Next ? 1 : -1);
				Print();
				break;
			case ProfilerKey::Save: {
				std::filesystem::path saved;
				std::string failure;
				if (Save(saved, failure))
					ENGINE_INFO("frame graph: report written to {}", saved.string());
				else
					ENGINE_ERROR("frame graph: report not saved: {}", failure);
				break;
			}
			case ProfilerKey::None:
				break;
			}
		}
	}

	bool FrameProfiler::Save(std::filesystem::path &saved, std::string &failure) const {
		const engine::core::FrameWindow ticks = FrameGraph::CopyRecent();
		engine::core::DeltaSample updates;
		engine::core::DeltaProfile::Read(updates);
		saved = engine::core::NextFrameReportPath(
			Folder.empty() ? engine::assets::ProfileDirectory() : Folder,
			"server",
			std::chrono::system_clock::now()
		);
		return engine::core::WriteFrameReport(
			saved,
			{.Program = "server",
			 .Unit = "tick",
			 .Frames = &ticks,
			 .Systems = &Systems,
			 .Counters = &Counters,
			 .Heap = HeapProfile::IsCompiledIn() ? &Heap : nullptr,
			 .Deltas = engine::core::DeltaProfile::IsEnabled() ? &updates : nullptr},
			failure
		);
	}

	void FrameProfiler::Print() const {
		const FrameReading reading = FrameGraph::ReadRecent(Shown);
		ENGINE_INFO(
			"tick {} of {}: {:.3f} ms, busy {:.3f}, idle {:.3f}, outside every span {:.3f}",
			engine::core::GetFrameStatisticName(Shown),
			reading.Frames,
			reading.FrameMilliseconds,
			reading.BusyMilliseconds,
			reading.IdleMilliseconds,
			reading.UnmarkedMilliseconds
		);
		// The costliest by their own time: a terminal has no room for the tree,
		// and the report has it.
		constexpr size_t ROWS = 12;
		std::vector<const FrameSpan *> spans;
		for (const FrameSpan &span : reading.Spans)
			if (span.SelfMilliseconds > 0.0f && span.Category != engine::core::ProfileCategory::Idle)
				spans.push_back(&span);
		const size_t shown = std::min(spans.size(), ROWS);
		std::partial_sort(
			spans.begin(),
			spans.begin() + static_cast<std::ptrdiff_t>(shown),
			spans.end(),
			[](const FrameSpan *a, const FrameSpan *b) { return a->SelfMilliseconds > b->SelfMilliseconds; }
		);
		for (size_t index = 0; index < shown; index++)
			ENGINE_INFO(
				"  {:9.3f} ms  {:<10}  {}",
				spans[index]->SelfMilliseconds,
				engine::core::GetCategoryName(spans[index]->Category),
				spans[index]->Name
			);
	}
}
