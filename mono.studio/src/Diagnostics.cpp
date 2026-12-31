// The three panels that answer "why is this slow" and "what is holding this
// memory".
//
// **imgui windows rather than the client's overlay, and that is the whole
// difference.** `render::DrawDebugPanels` writes pixels into a
// `render::OverlayImage`, which is right for a game - there is no other
// interface to put them in. In the editor there is: the overlay is drawn under
// the dockspace, so panels written into it are painted over by imgui every
// frame, and reusing it here meant two panels that drew correctly and could
// never be seen.
//
// So these are ordinary panels. They dock, they close, they are in the View
// menu, and they read exactly the same `core::FrameGraph` the client's overlay
// does - the data is shared even though the drawing is not.

#include "EditorState.hpp"
#include "FrameGraphCaches.hpp"
#include "FrameGraphFlame.hpp"
#include "FrameGraphGeometry.hpp"
#include "FrameGraphSampler.hpp"
#include "FrameGraphSnapshot.hpp"
#include "FrameGraphTable.hpp"
#include "ProfilerFlame.hpp"
#include "SimulationInspection.hpp"
#include "SpanDescriptions.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/CoreWait.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/GpuTraffic.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/WorkerLanes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/ui/FlameBars.hpp>
#include <engine/ui/Fonts.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <format>
#include <imgui.h>
#include <iterator>
#include <limits>
#include <studio/Diagnostics.hpp>
#include <studio/Editor.hpp>
#include <studio/Widgets.hpp>
#include <unordered_map>
#include <vector>

namespace studio {
	namespace {
		// The synthetic child for time the graph itself lost.
		constexpr std::string_view DROPPED_SPAN = "dropped spans";

		struct GpuDurationDisplay {
			double Value = 0.0;
			int Precision = 2;
			const char *Unit = "us";
		};

		GpuDurationDisplay DisplayGpuDuration(float milliseconds) {
			const double duration = std::isfinite(milliseconds) ? std::max(milliseconds, 0.0f) : 0.0;
			if (duration < 0.001) {
				return {.Value = duration * 1'000'000.0, .Precision = 1, .Unit = "ns"};
			}
			if (duration < 1.0) {
				return {.Value = duration * 1'000.0, .Precision = 2, .Unit = "us"};
			}
			return {.Value = duration, .Precision = 3, .Unit = "ms"};
		}
	}

	engine::core::FrameStatistic RecentStatisticOf(DiagnosticAggregation mode) {
		switch (mode) {
		case DiagnosticAggregation::RecentMedian:
			return engine::core::FrameStatistic::Median;
		case DiagnosticAggregation::RecentNinetieth:
			return engine::core::FrameStatistic::Ninetieth;
		case DiagnosticAggregation::RecentMaximum:
			return engine::core::FrameStatistic::Maximum;
		case DiagnosticAggregation::Latest:
		case DiagnosticAggregation::Average:
		case DiagnosticAggregation::Maximum:
		case DiagnosticAggregation::Minimum:
			break;
		}
		return engine::core::FrameStatistic::Raw;
	}

	DiagnosticAggregation ModeShowing(engine::core::FrameStatistic statistic) {
		switch (statistic) {
		case engine::core::FrameStatistic::Median:
			return DiagnosticAggregation::RecentMedian;
		case engine::core::FrameStatistic::Ninetieth:
			return DiagnosticAggregation::RecentNinetieth;
		case engine::core::FrameStatistic::Maximum:
			return DiagnosticAggregation::RecentMaximum;
		case engine::core::FrameStatistic::Raw:
		case engine::core::FrameStatistic::Count:
			break;
		}
		return DiagnosticAggregation::Latest;
	}

	bool ShouldReplaceDiagnosticSnapshot(
		DiagnosticAggregation mode, bool hasSelected, float selectedMilliseconds, float candidateMilliseconds
	) {
		if (!hasSelected || mode == DiagnosticAggregation::Latest) {
			return true;
		}
		if (mode == DiagnosticAggregation::Maximum) {
			return candidateMilliseconds > selectedMilliseconds;
		}
		return mode == DiagnosticAggregation::Minimum && candidateMilliseconds < selectedMilliseconds;
	}

	bool SelectHeapHistorySnapshot(
		std::span<const engine::core::HeapHistorySnapshot> snapshots,
		DiagnosticAggregation mode,
		engine::core::HeapHistorySnapshot &selected
	) {
		if (snapshots.empty()) {
			return false;
		}

		if (mode == DiagnosticAggregation::Average) {
			selected = {};
			selected.Sample.Seconds = snapshots.back().Sample.Seconds;
			for (const engine::core::HeapHistorySnapshot &snapshot : snapshots) {
				selected.Sample.LiveBytes += snapshot.Sample.LiveBytes;
				selected.Sample.LiveBlocks += snapshot.Sample.LiveBlocks;
				selected.InclusiveBytes.resize(
					std::max(selected.InclusiveBytes.size(), snapshot.InclusiveBytes.size())
				);
				for (size_t node = 0; node < snapshot.InclusiveBytes.size(); node++) {
					selected.InclusiveBytes[node] += snapshot.InclusiveBytes[node];
				}
			}
			const int64_t count = static_cast<int64_t>(snapshots.size());
			selected.Sample.LiveBytes /= count;
			selected.Sample.LiveBlocks /= count;
			for (int64_t &bytes : selected.InclusiveBytes) {
				bytes /= count;
			}
			return true;
		}

		size_t chosen = snapshots.size() - 1;
		if (mode != DiagnosticAggregation::Latest) {
			for (size_t index = 0; index < snapshots.size(); index++) {
				const bool maximum = mode == DiagnosticAggregation::Maximum;
				if ((maximum && snapshots[index].Sample.LiveBytes > snapshots[chosen].Sample.LiveBytes) ||
					(!maximum && snapshots[index].Sample.LiveBytes < snapshots[chosen].Sample.LiveBytes)) {
					chosen = index;
				}
			}
		}
		selected = snapshots[chosen];
		return true;
	}

	std::string_view DescribeDeviceSpan(std::string_view name) {
		if (name == "gpu frame") {
			return "One frame on the GPU, from its first timestamp to its last.";
		}
		if (name == "unaccounted") {
			return "GPU time between passes that no timestamp covers. A block of milliseconds that is "
				   "somewhere "
				   "else in every frame is most likely another program using this card.";
		}
		if (name.starts_with("gpu imagegraph")) {
			return "Image graphs, from their own command buffers. Their place in the frame is not known, "
				   "so they are drawn after its last pass.";
		}
		if (name.starts_with("gpu ")) {
			if (const std::string_view pass = DescribePass(name.substr(4)); !pass.empty()) return pass;
		}
		return "Time the GPU spent in this pass, from its own timestamps. Recording it is CPU work, in "
			   "the frame graph.";
	}

	std::string DescribeHeldFrames(std::string_view held, std::string_view shown, double seconds) {
		const auto whole = static_cast<long long>(std::max(seconds, 0.0));
		const std::string age = whole < 60	   ? std::format("{} s", whole)
								: whole < 3600 ? std::format("{} min", whole / 60)
											   : std::format("{} h", whole / 3600);
		std::string text = held.empty() ? "no world" : std::string(held);
		text += std::format(", {} ago", age);
		if (held != shown) text += std::format(", not {}", shown.empty() ? "what is shown now" : shown);
		return text;
	}

	std::string_view
	DescribeDiagnosticSpan(std::string_view name, engine::core::ProfileCategory category, bool reported) {
		if (name == "unaccounted") {
			return "Measured parent time not covered by a direct child scope.";
		}
		if (name == DROPPED_SPAN) {
			return "Time in scopes that opened inside this parent and were not recorded: too deep, or past "
				   "the span buffer.";
		}
		if (reported && engine::core::IsWorkerLane(name)) {
			return "What one worker thread did while this thread waited for it, at the times it did it. "
				   "The space before the bar is the worker waking up, the space after it a wait for others.";
		}
		if (name == engine::core::CORE_WAIT_SPAN) {
			return "This thread was ready and every core was busy with other threads or programs. It is no "
				   "work of the scope around it, and in the next frame it may be in another one.";
		}
		if (name == HELPER_SPAN) {
			return "What the other threads that ran this parallel loop spent on it, added up. The bar "
				   "covers the time the loop ran, while its caller worked and waited too.";
		}
		if (name == "content.demand") {
			return "Checks asset-reference revisions and scans only worlds whose references changed.";
		}
		if (name == "content.demand.catalogue") {
			return "Offers the published mesh-name catalogue to worlds that do not hold its current list.";
		}
		if (name == "content.demand.references" || name == "content.demand.scan") {
			return "Checks content-bearing component revisions and scans only changed worlds.";
		}
		if (name == "content.demand.issue") {
			return "Issues the bounded set of unique asset names not already requested.";
		}
		if (name == "sync rendered") {
			return "Keeps the Rendered tag aligned with visible descendants of Workspace.";
		}
		if (name == "sync rendered.revision") {
			return "Checks hierarchy, visual and class mutation/membership epochs before resolving "
				   "Workspace or walking visibility.";
		}
		if (name == "sync rendered.walk") {
			return "Walks the Workspace hierarchy and marks visible drawable descendants.";
		}
		if (name == "sync rendered.count") {
			return "Reads the retained visible-row count after the revision gate hits.";
		}
		if (name == "sync rendered.sweep") {
			return "Removes stale Rendered tags and clears surviving marks.";
		}
		if (name == "frame graph.average") {
			return "Accumulates this frame into the panel's retained interval average.";
		}
		if (name == "frame graph.publish") {
			return "Publishes the retained interval into the stable snapshot shown by the panel.";
		}
		if (name == "frame graph layout") {
			return "Builds display rows and synthetic unaccounted gaps after a snapshot changes.";
		}
		if (name == "SDL event queue") {
			return "Polls the platform event queue, including the empty-queue pump.";
		}
		if (name == "submit.scene SDL handoff") {
			return "Hands recorded scene commands to SDL; this is backend CPU time, not GPU execution.";
		}
		if (name == "submit.scene gather staged images") {
			return "Collects recorded image resources that this scene submission will publish.";
		}
		if (name == "submit.scene publish state") {
			return "Publishes submitted image/import state and retains completion fences.";
		}
		if (const std::string_view known = DescribeKnownSpan(name); !known.empty()) return known;
		if (category == engine::core::ProfileCategory::Render) {
			if (const std::string_view pass = DescribePass(name); !pass.empty()) return pass;
		}
		if (category == engine::core::ProfileCategory::Gpu) {
			return "Completed GPU query duration; samples can arrive late and have no correlated CPU "
				   "start time.";
		}
		if (reported) {
			return "Producer work measured on another worker and projected into its parent's timeline.";
		}

		switch (category) {
		case engine::core::ProfileCategory::Render:
			return "CPU work that prepares, records, or composes rendering commands.";
		case engine::core::ProfileCategory::Gpu:
			return "GPU execution time reported from device timestamps.";
		case engine::core::ProfileCategory::ECS:
			return "Entity-component query or scheduler work on world storage.";
		case engine::core::ProfileCategory::Physics:
			return "Collision, broadphase, solver, or rigid-body work.";
		case engine::core::ProfileCategory::Simulation:
			return "Fixed-step, world-driver, barrier, or lifecycle work.";
		case engine::core::ProfileCategory::Script:
			return "Script scheduling, VM execution, or binding work.";
		case engine::core::ProfileCategory::Network:
			return "Replication, transport, or network protocol work.";
		case engine::core::ProfileCategory::Assets:
			return "Asset demand, delivery, verification, decoding, or registration work.";
		case engine::core::ProfileCategory::Interface:
			return "ScreenGui layout, compiling, typing, hover or recording.";
		case engine::core::ProfileCategory::Particles:
			return "Emitter, trail, beam or particle draw work.";
		case engine::core::ProfileCategory::Animation:
			return "Animation tracks, clips or root motion.";
		case engine::core::ProfileCategory::Bones:
			return "Posing, inverse kinematics, ragdolls or skin palettes.";
		case engine::core::ProfileCategory::Cloth:
			return "Cloth, soft body or strand work.";
		case engine::core::ProfileCategory::Audio:
			return "Sound mixing, emitters or playback.";
		case engine::core::ProfileCategory::Weather:
			return "Cloud, rain, wetness or weather clock work.";
		case engine::core::ProfileCategory::Terrain:
			return "Work of generated ground or of the plants on it.";
		case engine::core::ProfileCategory::Images:
			return "Image graph or editable image work.";
		case engine::core::ProfileCategory::Portals:
			return "Portal, mirror, wormhole or surface camera work.";
		case engine::core::ProfileCategory::Idle:
			return "Time deliberately waiting for a deadline, display, worker, or external event.";
		case engine::core::ProfileCategory::Engine:
			return "General application or engine orchestration work.";
		case engine::core::ProfileCategory::Count:
			break;
		}
		return "Recorded work with no more specific category description.";
	}

	void AccumulateDiagnosticSpans(
		std::span<const engine::core::FrameSpan> frame, std::vector<DiagnosticSpan> &totals
	) {
		// Retained because averaging runs every frame while the panel is open.
		// Each mapping takes one earlier frame's source indices to their rows in
		// `totals`.
		//
		// **Several, because consecutive frames rarely share one shape.** A
		// frame that ran a simulation tick records the tick's spans and the
		// next presented frame does not, and GPU readings arrive on some frames
		// only. One retained mapping was therefore discarded on almost every
		// frame, and each discard rebuilt two hash tables over every span.
		struct TargetMapping {
			std::vector<uint32_t> Targets;
			const std::vector<DiagnosticSpan> *Totals = nullptr;
		};
		static thread_local std::array<TargetMapping, 8> mappings;
		static thread_local size_t nextMapping = 0;

		const auto accumulate = [](const engine::core::FrameSpan &source, DiagnosticSpan &target) {
			target.StartMilliseconds += source.StartMilliseconds;
			target.Milliseconds += source.Milliseconds;
			target.SelfMilliseconds += source.SelfMilliseconds;
			target.IdleMilliseconds += source.IdleMilliseconds;
			target.DroppedMilliseconds += source.DroppedMilliseconds;
			target.Summary = target.Summary || source.Summary;
			target.Occurrences++;
		};

		// The common case is a recorded tree seen on an earlier frame. Reuse its
		// source-to-total mapping, so an intermittent row retained in `totals`
		// does not force a hash-table rebuild for every smaller later frame.
		TargetMapping *stale = nullptr;
		for (TargetMapping &mapping : mappings) {
			if (mapping.Totals != &totals || mapping.Targets.size() != frame.size()) {
				continue;
			}
			const std::vector<uint32_t> &targets = mapping.Targets;
			bool sameStructure = true;
			for (size_t index = 0; index < frame.size(); index++) {
				const engine::core::FrameSpan &source = frame[index];
				const uint32_t targetIndex = targets[index];
				if (targetIndex >= totals.size()) {
					sameStructure = false;
					break;
				}
				if (source.Parent < index && targets[source.Parent] >= totals.size()) {
					sameStructure = false;
					break;
				}
				const uint32_t parent =
					source.Parent < index ? targets[source.Parent] : engine::core::FrameGraph::NO_PARENT;
				const DiagnosticSpan &target = totals[targetIndex];
				if (target.Name != source.Name || target.Depth != source.Depth || target.Parent != parent ||
					target.Owner != source.Owner || target.Category != source.Category ||
					target.Reported != source.Reported) {
					sameStructure = false;
					break;
				}
			}
			if (sameStructure) {
				for (size_t index = 0; index < frame.size(); index++) {
					accumulate(frame[index], totals[targets[index]]);
				}
				return;
			}
			// Same size and owner but no longer true: the slot to rebuild.
			stale = &mapping;
		}
		if (stale == nullptr) {
			stale = &mappings[nextMapping];
			nextMapping = (nextMapping + 1) % mappings.size();
		}
		std::vector<uint32_t> &targets = stale->Targets;
		// Cleared until the rebuild below completes, so a mapping half written
		// when an allocation throws is never trusted.
		stale->Totals = nullptr;

		struct SiblingKey {
			uint32_t Parent = engine::core::FrameGraph::NO_PARENT;
			std::string_view Name;
			engine::core::ProfileOwner Owner = engine::core::ProfileOwner::Engine;
			engine::core::ProfileCategory Category = engine::core::ProfileCategory::Engine;
			bool Reported = false;

			bool operator==(const SiblingKey &) const = default;
		};
		struct StructuralKey {
			SiblingKey Sibling;
			uint32_t Depth = 0;
			uint32_t Ordinal = 0;

			bool operator==(const StructuralKey &) const = default;
		};
		struct SiblingHash {
			size_t operator()(const SiblingKey &key) const {
				return std::hash<std::string_view>{}(key.Name) ^ (static_cast<size_t>(key.Parent) << 1) ^
					   (static_cast<size_t>(key.Owner) << 9) ^ (static_cast<size_t>(key.Category) << 13) ^
					   (static_cast<size_t>(key.Reported) << 17);
			}
		};
		struct StructuralHash {
			size_t operator()(const StructuralKey &key) const {
				const size_t sibling = SiblingHash{}(key.Sibling);
				return sibling ^ (static_cast<size_t>(key.Depth) << 3) ^
					   (static_cast<size_t>(key.Ordinal) << 11);
			}
		};

		// The previous pair of linear searches made N spans cost N squared and
		// turned a granular particle or server capture into profiler lag.
		static thread_local std::unordered_map<SiblingKey, uint32_t, SiblingHash> ordinals;
		static thread_local std::unordered_map<StructuralKey, uint32_t, StructuralHash> targetByKey;

		totals.reserve(totals.size() + frame.size());
		targets.assign(frame.size(), engine::core::FrameGraph::NO_PARENT);
		ordinals.clear();
		targetByKey.clear();
		ordinals.reserve(totals.size());
		targetByKey.reserve(totals.size() + frame.size());

		for (size_t index = 0; index < totals.size(); index++) {
			const DiagnosticSpan &span = totals[index];
			const SiblingKey sibling{span.Parent, span.Name, span.Owner, span.Category, span.Reported};
			const uint32_t ordinal = ordinals[sibling]++;
			targetByKey.emplace(
				StructuralKey{.Sibling = sibling, .Depth = span.Depth, .Ordinal = ordinal},
				static_cast<uint32_t>(index)
			);
		}
		ordinals.clear();

		for (size_t index = 0; index < frame.size(); index++) {
			const engine::core::FrameSpan &source = frame[index];
			const uint32_t parent =
				source.Parent < index ? targets[source.Parent] : engine::core::FrameGraph::NO_PARENT;

			// The ordinal is local to one parent. Three worlds can each contain an
			// `ecs.systems`; they are three children of three different parents, not
			// the first, second and third occurrence of one global name.
			const SiblingKey sibling{parent, source.Name, source.Owner, source.Category, source.Reported};
			const uint32_t ordinal = ordinals[sibling]++;
			const StructuralKey key{.Sibling = sibling, .Depth = source.Depth, .Ordinal = ordinal};

			DiagnosticSpan *target = nullptr;
			uint32_t targetIndex = engine::core::FrameGraph::NO_PARENT;
			const auto found = targetByKey.find(key);
			if (found != targetByKey.end()) {
				targetIndex = found->second;
				target = &totals[targetIndex];
			}

			if (target == nullptr) {
				totals.push_back(
					DiagnosticSpan{
						.Name = std::string(source.Name),
						.Depth = source.Depth,
						.Parent = parent,
						.Category = source.Category,
						.Owner = source.Owner,
						.Reported = source.Reported,
						.Summary = source.Summary,
						.Concurrent = source.Concurrent,
					}
				);
				targetIndex = static_cast<uint32_t>(totals.size() - 1);
				target = &totals.back();
				targetByKey.emplace(key, targetIndex);
			}

			targets[index] = targetIndex;
			accumulate(source, *target);
		}

		// Keys borrow names from `totals` and `frame`. Keep the buckets between
		// frames, but never keep those borrowed views after either owner can move.
		ordinals.clear();
		targetByKey.clear();
		stale->Totals = &totals;
	}

	namespace {
		// Copies the spans `keep` accepts, reparenting each to its nearest kept
		// ancestor so the result is still a valid tree.
		template <typename Keep>
		void FilterDiagnosticSpansWhere(
			std::span<const DiagnosticSpan> spans, std::vector<DiagnosticSpan> &filtered, Keep keep
		) {
			filtered.clear();
			filtered.reserve(spans.size());
			static thread_local std::vector<uint32_t> retained;
			retained.assign(spans.size(), engine::core::FrameGraph::NO_PARENT);

			for (size_t index = 0; index < spans.size(); index++) {
				const DiagnosticSpan &source = spans[index];
				if (!keep(source)) {
					continue;
				}

				uint32_t parent = source.Parent;
				while (parent < index && retained[parent] == engine::core::FrameGraph::NO_PARENT) {
					parent = spans[parent].Parent;
				}
				const uint32_t filteredParent =
					parent < index ? retained[parent] : engine::core::FrameGraph::NO_PARENT;

				DiagnosticSpan copy = source;
				copy.Parent = filteredParent;
				copy.Depth = filteredParent == engine::core::FrameGraph::NO_PARENT
								 ? 0
								 : filtered[filteredParent].Depth + 1;
				retained[index] = static_cast<uint32_t>(filtered.size());
				filtered.push_back(std::move(copy));
			}
		}
	}

	void FilterDiagnosticSpans(
		std::span<const DiagnosticSpan> spans,
		engine::core::ProfileOwner owner,
		std::vector<DiagnosticSpan> &filtered
	) {
		if (owner == engine::core::ProfileOwner::All) {
			filtered.assign(spans.begin(), spans.end());
			return;
		}
		FilterDiagnosticSpansWhere(spans, filtered, [owner](const DiagnosticSpan &span) {
			return span.Owner == owner;
		});
	}

	void FilterDiagnosticSpans(
		std::span<const DiagnosticSpan> spans,
		engine::core::ProfileDomain domain,
		std::vector<DiagnosticSpan> &filtered
	) {
		if (domain == engine::core::ProfileDomain::All) {
			filtered.assign(spans.begin(), spans.end());
			return;
		}
		FilterDiagnosticSpansWhere(spans, filtered, [domain](const DiagnosticSpan &span) {
			return engine::core::DomainOf(span.Category) == domain;
		});
	}

	void FocusDiagnosticSpans(
		std::span<const DiagnosticSpan> spans,
		uint32_t root,
		std::vector<DiagnosticSpan> &focused,
		std::vector<uint32_t> &sourceIndices
	) {
		focused.clear();
		sourceIndices.clear();
		if (root >= spans.size()) {
			return;
		}

		std::vector<uint32_t> retained(spans.size(), engine::core::FrameGraph::NO_PARENT);
		focused.reserve(spans.size());
		sourceIndices.reserve(spans.size());

		for (size_t index = 0; index < spans.size(); index++) {
			uint32_t ancestor = static_cast<uint32_t>(index);
			bool isDescendant = false;
			for (size_t depth = 0; depth < spans.size() && ancestor < spans.size(); depth++) {
				if (ancestor == root) {
					isDescendant = true;
					break;
				}
				ancestor = spans[ancestor].Parent;
			}
			if (!isDescendant) {
				continue;
			}

			DiagnosticSpan copy = spans[index];
			copy.Parent = index == root ? engine::core::FrameGraph::NO_PARENT : retained[spans[index].Parent];
			copy.Depth =
				copy.Parent == engine::core::FrameGraph::NO_PARENT ? 0 : focused[copy.Parent].Depth + 1;
			retained[index] = static_cast<uint32_t>(focused.size());
			focused.push_back(std::move(copy));
			sourceIndices.push_back(static_cast<uint32_t>(index));
		}

		// A device sample has no CPU start, so its subtree keeps the frame axis.
		if (focused.empty() || focused.front().Category == engine::core::ProfileCategory::Gpu) return;
		const float origin = focused.front().StartMilliseconds;
		for (DiagnosticSpan &span : focused) {
			if (span.Category != engine::core::ProfileCategory::Gpu) span.StartMilliseconds -= origin;
		}
	}

	void FinishDiagnosticAverage(std::vector<DiagnosticSpan> &spans, uint32_t frames) {
		if (frames == 0) {
			return;
		}

		const float frameCount = static_cast<float>(frames);
		for (DiagnosticSpan &span : spans) {
			const float occurrences = static_cast<float>(std::max(span.Occurrences, 1u));
			span.StartMilliseconds /= occurrences;
			const float durationCount =
				span.Category == engine::core::ProfileCategory::Gpu ? occurrences : frameCount;
			span.Milliseconds /= durationCount;
			span.SelfMilliseconds /= durationCount;
			span.IdleMilliseconds /= durationCount;
			span.DroppedMilliseconds /= durationCount;
		}
	}

	namespace {
		// @param lanesOnly Leaves everything outside a worker's lane, and the lanes' own
		//                  starts, as they are.
		float NestTimeline(
			std::vector<DiagnosticSpan> &spans,
			float frameMilliseconds,
			DiagnosticTimeline timeline,
			bool lanesOnly
		) {
			const float frame = std::max(frameMilliseconds, 0.0f);
			static thread_local std::vector<uint8_t> inLane;
			engine::core::MarkLaneSpans(spans, inLane);
			const auto placed = [&](size_t index) {
				if (inLane[index] != 0) return true;
				return !lanesOnly && !spans[index].Reported &&
					   spans[index].Category != engine::core::ProfileCategory::Gpu;
			};
			// Lanes run beside each other and beside the wait that joins them. Each keeps its
			// distance from the parent's start, whatever its siblings take.
			const auto isLane = [&](size_t index) {
				return inLane[index] != 0 && engine::core::IsWorkerLane(spans[index].Name);
			};
			// Slot zero stands for the frame, and each span has the one after its index.
			const auto slotOf = [&spans](size_t index) {
				const size_t parent = spans[index].Parent;
				return parent < index ? parent + 1 : size_t{0};
			};

			static thread_local std::vector<float> inside;
			static thread_local std::vector<float> measuredStart;
			static thread_local std::vector<uint32_t> order;
			inside.assign(spans.size() + 1, 0.0f);
			// How far into each parent its lanes go.
			static thread_local std::vector<float> reached;
			reached.assign(spans.size() + 1, 0.0f);
			measuredStart.assign(spans.size() + 1, 0.0f);
			order.clear();
			// Children come after their parents, so backwards each width is settled
			// before the parent adds it up.
			for (size_t index = spans.size(); index-- > 0;) {
				DiagnosticSpan &span = spans[index];
				measuredStart[index + 1] = span.StartMilliseconds;
				if (!placed(index)) continue;
				span.Milliseconds =
					std::max({span.Milliseconds, inside[index + 1], reached[index + 1], 0.0f});
				const size_t slot = slotOf(index);
				if (!isLane(index)) {
					inside[slot] += span.Milliseconds;
				} else if (slot != 0) {
					const float from =
						std::max(span.StartMilliseconds - spans[slot - 1].StartMilliseconds, 0.0f);
					reached[slot] = std::max(reached[slot], from + span.Milliseconds);
				}
			}
			const float whole = std::max(frame, inside[0]);

			for (size_t index = 0; index < spans.size(); index++)
				if (placed(index)) order.push_back(static_cast<uint32_t>(index));
			std::ranges::stable_sort(order, [&](uint32_t left, uint32_t right) {
				const size_t leftSlot = slotOf(left);
				const size_t rightSlot = slotOf(right);
				if (leftSlot != rightSlot) return leftSlot < rightSlot;
				return timeline == DiagnosticTimeline::ByStart &&
					   measuredStart[left + 1] < measuredStart[right + 1];
			});

			// One parent's children at a time, and every parent before its children.
			for (size_t at = 0; at < order.size();) {
				const size_t slot = slotOf(order[at]);
				const float parentStart = slot == 0 ? 0.0f : spans[slot - 1].StartMilliseconds;
				const float parentEnd = slot == 0 ? whole : parentStart + spans[slot - 1].Milliseconds;
				float remaining = inside[slot];
				float cursor = parentStart;
				for (; at < order.size() && slotOf(order[at]) == slot; at++) {
					DiagnosticSpan &span = spans[order[at]];
					const float wanted = parentStart + measuredStart[order[at] + 1] - measuredStart[slot];
					if (isLane(order[at])) {
						span.StartMilliseconds = std::max(wanted, parentStart);
						continue;
					}
					// No later than leaves room for the siblings still to come.
					span.StartMilliseconds = std::max(cursor, std::min(wanted, parentEnd - remaining));
					cursor = span.StartMilliseconds + span.Milliseconds;
					remaining -= span.Milliseconds;
				}
			}
			return whole;
		}
	}

	float NestDiagnosticTimeline(
		std::vector<DiagnosticSpan> &spans, float frameMilliseconds, DiagnosticTimeline timeline
	) {
		return NestTimeline(spans, frameMilliseconds, timeline, false);
	}

	void PackWorkerLanes(std::vector<DiagnosticSpan> &spans) {
		NestTimeline(spans, 0.0f, DiagnosticTimeline::ByStart, true);
	}

	std::string_view
	LabelDiagnosticSpan(std::span<const DiagnosticSpan> spans, size_t index, std::string &storage) {
		const DiagnosticSpan &span = spans[index];
		if (span.Name != HELPER_SPAN || span.Parent >= index) return span.Name;
		storage = std::format("{}: {}", span.Name, spans[span.Parent].Name);
		return storage;
	}

	void FitReportedDiagnosticTimeline(std::vector<DiagnosticSpan> &spans, float frameMilliseconds) {
		const float frameEnd = std::max(frameMilliseconds, 0.0f);
		const size_t count = spans.size();
		static thread_local std::vector<size_t> firstChild;
		static thread_local std::vector<size_t> nextSibling;
		static thread_local std::vector<size_t> lastChild;
		firstChild.assign(count, count);
		nextSibling.assign(count, count);
		lastChild.assign(count, count);
		for (size_t childIndex = 0; childIndex < count; childIndex++) {
			const size_t parentIndex = spans[childIndex].Parent;
			if (parentIndex >= childIndex) {
				continue;
			}
			if (firstChild[parentIndex] == count) {
				firstChild[parentIndex] = childIndex;
			} else {
				nextSibling[lastChild[parentIndex]] = childIndex;
			}
			lastChild[parentIndex] = childIndex;
		}

		// What stands in a worker's lane is at its own time already.
		static thread_local std::vector<uint8_t> inLane;
		engine::core::MarkLaneSpans(spans, inLane);
		const auto projected = [&](size_t index) {
			return spans[index].Reported && inLane[index] == 0 &&
				   spans[index].Category != engine::core::ProfileCategory::Gpu;
		};

		for (size_t parentIndex = 0; parentIndex < count; parentIndex++) {
			DiagnosticSpan &parent = spans[parentIndex];
			if (parent.Category == engine::core::ProfileCategory::Gpu) {
				continue;
			}
			const float parentStart = std::clamp(parent.StartMilliseconds, 0.0f, frameEnd);
			const float parentEnd =
				std::clamp(parent.StartMilliseconds + parent.Milliseconds, parentStart, frameEnd);
			if (parentEnd <= parentStart) {
				continue;
			}

			// Helpers ran while their loop's caller drained and waited, and `Jobs`
			// reports them right after both. Anywhere else they would cover the
			// parent's own work.
			float reportedTotal = 0.0f;
			size_t reportedCount = 0;
			bool helped = false;
			bool afterLoop = false;
			for (size_t childIndex = firstChild[parentIndex]; childIndex < count;
				 childIndex = nextSibling[childIndex]) {
				const DiagnosticSpan &child = spans[childIndex];
				if (projected(childIndex)) {
					if (afterLoop && child.Name == HELPER_SPAN) {
						helped = true;
					} else {
						reportedTotal += std::max(child.Milliseconds, 0.0f);
						reportedCount++;
					}
				}
				afterLoop = child.Name == "jobs.drain" || (afterLoop && child.Name == "jobs.join");
			}
			if (reportedCount == 0 && !helped) {
				continue;
			}

			float gapStart = parentStart;
			float gapEnd = parentEnd;
			if (!parent.Reported || inLane[parentIndex] != 0) {
				float coveredUntil = parentStart;
				float widest = -1.0f;
				struct ChildInterval {
					float Start = 0.0f;
					float End = 0.0f;
				};
				static thread_local std::vector<ChildInterval> measuredChildren;
				measuredChildren.clear();
				for (size_t childIndex = firstChild[parentIndex]; childIndex < count;
					 childIndex = nextSibling[childIndex]) {
					const DiagnosticSpan &child = spans[childIndex];
					// A lane runs beside its parent's own thread and covers none of it.
					const bool beside =
						child.Reported && (inLane[childIndex] == 0 || engine::core::IsWorkerLane(child.Name));
					if (beside || child.Milliseconds <= 0.0f) {
						continue;
					}

					const float childStart = std::clamp(child.StartMilliseconds, parentStart, parentEnd);
					const float childEnd =
						std::clamp(child.StartMilliseconds + child.Milliseconds, childStart, parentEnd);
					measuredChildren.push_back({childStart, childEnd});
				}
				std::sort(
					measuredChildren.begin(),
					measuredChildren.end(),
					[](const ChildInterval &left, const ChildInterval &right) {
						return left.Start == right.Start ? left.End < right.End : left.Start < right.Start;
					}
				);
				for (const ChildInterval &child : measuredChildren) {
					if (child.Start - coveredUntil > widest) {
						widest = child.Start - coveredUntil;
						gapStart = coveredUntil;
						gapEnd = child.Start;
					}
					coveredUntil = std::max(coveredUntil, child.End);
				}
				if (parentEnd - coveredUntil > widest) {
					gapStart = coveredUntil;
					gapEnd = parentEnd;
				}
			}

			const float gap = std::max(gapEnd - gapStart, 0.0f);
			float cursor = gapStart;
			float loopStart = 0.0f;
			float loopEnd = 0.0f;
			afterLoop = false;
			for (size_t childIndex = firstChild[parentIndex]; childIndex < count;
				 childIndex = nextSibling[childIndex]) {
				DiagnosticSpan &child = spans[childIndex];
				if (projected(childIndex)) {
					if (afterLoop && child.Name == HELPER_SPAN) {
						child.StartMilliseconds = loopStart;
						child.Milliseconds = std::max(loopEnd - loopStart, 0.0f);
					} else {
						const float share = reportedTotal > 0.0f
												? std::max(child.Milliseconds, 0.0f) / reportedTotal
												: 1.0f / static_cast<float>(reportedCount);
						child.StartMilliseconds = cursor;
						child.Milliseconds = gap * share;
						cursor += child.Milliseconds;
					}
				}
				const bool drains = child.Name == "jobs.drain";
				if (drains) loopStart = child.StartMilliseconds;
				afterLoop = drains || (afterLoop && child.Name == "jobs.join");
				if (afterLoop) loopEnd = child.StartMilliseconds + child.Milliseconds;
			}
		}

		// Averaging and reported summaries use different clocks: measured spans
		// retain their frame position while a reported parent is projected into a
		// measured gap. Keep the final display tree geometrically honest by
		// clipping every descendant to the interval its parent occupies. Without
		// this, a child of `simulation` can appear inside the following
		// `presentation` sibling even though those scopes never overlapped.
		for (size_t index = 0; index < spans.size(); index++) {
			DiagnosticSpan &span = spans[index];
			if (span.Parent >= index || span.Category == engine::core::ProfileCategory::Gpu ||
				spans[span.Parent].Category == engine::core::ProfileCategory::Gpu) {
				continue;
			}

			const DiagnosticSpan &parent = spans[span.Parent];
			const float parentStart = std::clamp(parent.StartMilliseconds, 0.0f, frameEnd);
			const float parentEnd =
				std::clamp(parent.StartMilliseconds + parent.Milliseconds, parentStart, frameEnd);
			const float childEnd = span.StartMilliseconds + std::max(span.Milliseconds, 0.0f);
			span.StartMilliseconds = std::clamp(span.StartMilliseconds, parentStart, parentEnd);
			span.Milliseconds =
				std::clamp(childEnd, span.StartMilliseconds, parentEnd) - span.StartMilliseconds;
		}
	}

	void AppendUnaccountedDiagnosticSpans(std::vector<DiagnosticSpan> &spans) {
		const size_t recorded = spans.size();
		struct ChildInterval {
			uint32_t Parent = engine::core::FrameGraph::NO_PARENT;
			float Start = 0.0f;
			float End = 0.0f;
		};

		// Retained because this runs every repaint while the profiler is open.
		// A diagnostic that allocates a second span tree each frame would show up
		// in the heap panel as the problem it was opened to investigate.
		static thread_local std::vector<ChildInterval> children;
		children.clear();
		children.reserve(recorded);
		// A worker's lane is a thread's own time, so it has gaps like the frame's thread.
		static thread_local std::vector<uint8_t> inLane;
		engine::core::MarkLaneSpans(spans, inLane);
		for (size_t index = 0; index < recorded; index++) {
			const DiagnosticSpan &child = spans[index];
			const bool beside =
				child.Reported && (inLane[index] == 0 || engine::core::IsWorkerLane(child.Name));
			if (child.Parent >= recorded || child.Milliseconds <= 0.0f || beside) {
				continue;
			}

			const DiagnosticSpan &parent = spans[child.Parent];
			const float parentStart = parent.StartMilliseconds;
			const float parentEnd = parentStart + std::max(parent.Milliseconds, 0.0f);
			const float childStart = std::clamp(child.StartMilliseconds, parentStart, parentEnd);
			const float childEnd =
				std::clamp(child.StartMilliseconds + child.Milliseconds, parentStart, parentEnd);
			if (childEnd > childStart) {
				children.push_back({child.Parent, childStart, childEnd});
			}
		}

		std::sort(
			children.begin(), children.end(), [](const ChildInterval &left, const ChildInterval &right) {
				if (left.Parent != right.Parent) {
					return left.Parent < right.Parent;
				}
				if (left.Start != right.Start) {
					return left.Start < right.Start;
				}
				return left.End < right.End;
			}
		);
		spans.reserve(recorded + children.size() * 2);

		size_t firstChild = 0;
		for (size_t parentIndex = 0; parentIndex < recorded; parentIndex++) {
			// The few fields the gaps need, by value: `spans` grows below, and a
			// whole copy of each parent also copies its name for nothing.
			struct {
				bool Reported;
				uint32_t Depth;
				float StartMilliseconds;
				float Milliseconds;
				float SelfMilliseconds;
				float DroppedMilliseconds;
				engine::core::ProfileOwner Owner;
			} const parent{
				spans[parentIndex].Reported,
				spans[parentIndex].Depth,
				spans[parentIndex].StartMilliseconds,
				spans[parentIndex].Milliseconds,
				spans[parentIndex].SelfMilliseconds,
				spans[parentIndex].DroppedMilliseconds,
				spans[parentIndex].Owner,
			};
			// Reported hierarchies are logical worker-time breakdowns rather than
			// intervals on this thread. Inventing gaps between them would label
			// concurrency as unaccounted wall time.
			if (parent.Reported && inLane[parentIndex] == 0) {
				continue;
			}
			const float parentStart = parent.StartMilliseconds;
			const float parentEnd = parentStart + std::max(parent.Milliseconds, 0.0f);
			if (parentEnd <= parentStart) {
				continue;
			}

			while (firstChild < children.size() && children[firstChild].Parent < parentIndex) {
				firstChild++;
			}

			const auto append = [&](std::string_view name, float start, float milliseconds) {
				if (milliseconds <= 0.0f) return;
				spans.push_back(
					DiagnosticSpan{
						.Name = std::string(name),
						.Depth = parent.Depth + 1,
						.Parent = static_cast<uint32_t>(parentIndex),
						.StartMilliseconds = start,
						.Milliseconds = milliseconds,
						.SelfMilliseconds = milliseconds,
						.Category = engine::core::ProfileCategory::Engine,
						.Owner = parent.Owner,
						.Reported = parent.Reported,
					}
				);
			};
			const float self = std::clamp(parent.SelfMilliseconds, 0.0f, parent.Milliseconds);
			const float lost = std::clamp(parent.DroppedMilliseconds, 0.0f, self);

			// A leaf's own work is already named by the leaf. Gaps only add
			// information when a parent has measured children to compare against.
			if (firstChild == children.size() || children[firstChild].Parent != parentIndex) {
				append(DROPPED_SPAN, parentEnd - lost, lost);
				continue;
			}

			// `SelfMilliseconds` is computed from the original frame tree before
			// Studio averages anything. The geometric gaps below are exact for one
			// frame, but sparse children have conditional start positions and
			// per-frame averaged widths. Their apparent gaps can therefore be much
			// wider than the work the parent actually did. Scale the display gaps to
			// the measured self total so "unaccounted" never invents time.
			float geometricGaps = 0.0f;
			float coveredUntil = parentStart;
			for (size_t childIndex = firstChild;
				 childIndex < children.size() && children[childIndex].Parent == parentIndex;
				 childIndex++) {
				const float childStart = children[childIndex].Start;
				const float childEnd = children[childIndex].End;
				geometricGaps += std::max(childStart - coveredUntil, 0.0f);
				coveredUntil = std::max(coveredUntil, childEnd);
			}
			geometricGaps += std::max(parentEnd - coveredUntil, 0.0f);
			const float gapScale = geometricGaps > 0.0f ? std::min(self / geometricGaps, 1.0f) : 0.0f;

			// Where in the parent the lost scopes ran is not known. A full buffer
			// loses the last ones, so they are given the last gaps first.
			float before = lost > 0.0f ? std::max(geometricGaps * gapScale - lost, 0.0f)
									   : std::numeric_limits<float>::max();
			const auto appendGap = [&](float start, float available) {
				const float measured = std::max(available, 0.0f) * gapScale;
				const float unaccounted = std::min(measured, before);
				before -= unaccounted;
				append("unaccounted", start, unaccounted);
				append(DROPPED_SPAN, start + unaccounted, measured - unaccounted);
			};

			coveredUntil = parentStart;
			for (size_t childIndex = firstChild;
				 childIndex < children.size() && children[childIndex].Parent == parentIndex;
				 childIndex++) {
				appendGap(coveredUntil, children[childIndex].Start - coveredUntil);
				coveredUntil = std::max(coveredUntil, children[childIndex].End);
			}
			appendGap(coveredUntil, parentEnd - coveredUntil);
		}
	}

	uint32_t LayoutDiagnosticRows(std::span<const DiagnosticSpan> spans, std::vector<uint32_t> &rows) {
		rows.assign(spans.size(), 0);
		if (spans.empty()) {
			return 0;
		}

		// A plain struct rather than nested pairs: a pair is not trivially
		// copyable, so every mid-row insert moved its tail one element at a time.
		struct Interval {
			float Start = 0.0f;
			float End = 0.0f;
			size_t Index = 0;
		};
		struct RowIntervals {
			// Ordered by start, then by span index.
			std::vector<Interval> ByStart;
		};
		static thread_local std::array<std::vector<RowIntervals>, 2> occupied;
		for (std::vector<RowIntervals> &lane : occupied) {
			for (RowIntervals &row : lane) {
				row.ByStart.clear();
			}
		}

		// The lane each span belongs to, and the deepest row that the lanes of one parent
		// have used. A worker's lane starts below everything of the one before it, so
		// that two workers never share a row.
		static thread_local std::vector<uint32_t> workerLane;
		static thread_local std::vector<uint32_t> lanesDeepest;
		workerLane.assign(spans.size(), engine::core::FrameGraph::NO_PARENT);
		lanesDeepest.assign(spans.size() + 1, 0);
		const auto lanesOf = [&spans](size_t root) {
			return spans[root].Parent < root ? size_t{spans[root].Parent} : spans.size();
		};

		uint32_t rowCount = 1;
		for (size_t index = 0; index < spans.size(); index++) {
			const DiagnosticSpan &span = spans[index];
			const bool isLane = span.Reported && engine::core::IsWorkerLane(span.Name);
			if (isLane) {
				workerLane[index] = static_cast<uint32_t>(index);
			} else if (span.Parent < index) {
				workerLane[index] = workerLane[span.Parent];
			}
			const size_t lane = span.Category == engine::core::ProfileCategory::Gpu ? 1 : 0;
			const bool sameLaneParent =
				span.Parent < index &&
				(spans[span.Parent].Category == engine::core::ProfileCategory::Gpu) == (lane == 1);
			uint32_t firstRow = sameLaneParent ? rows[span.Parent] + 1 : 0;
			if (isLane) {
				const uint32_t deepest = lanesDeepest[lanesOf(index)];
				if (deepest > 0) firstRow = std::max(firstRow, deepest + 1);
			}
			const float start = span.StartMilliseconds;
			const float end = start + std::max(span.Milliseconds, 0.0f);
			uint32_t row = firstRow;
			for (;; row++) {
				if (occupied[lane].size() <= row) {
					occupied[lane].resize(static_cast<size_t>(row) + 1);
				}
				auto &intervals = occupied[lane][row].ByStart;
				// A start and the end before it are rounded apart when they are the
				// same moment, and must not cost a row.
				const float rounding = 1.0e-6f + std::abs(end) * 5.0e-7f;
				// Spans arrive in start order within a parent, so the usual
				// placement is after everything already on the row. That needs
				// neither the search nor a mid-vector insert.
				if (intervals.empty() ||
					(intervals.back().Start <= start && intervals.back().End <= start + rounding)) {
					intervals.push_back(Interval{start, end, index});
					break;
				}
				// Index zero is the lowest key at this start, so the search
				// lands before every interval that begins at or after it.
				const auto next = std::lower_bound(
					intervals.begin(), intervals.end(), start, [](const Interval &interval, float candidate) {
						return interval.Start < candidate;
					}
				);
				const bool overlapsNext = next != intervals.end() && next->Start < end - rounding;
				const bool overlapsPrevious =
					next != intervals.begin() && std::prev(next)->End > start + rounding;
				if (!overlapsNext && !overlapsPrevious) {
					intervals.insert(next, Interval{start, end, index});
					break;
				}
			}
			rows[index] = row;
			rowCount = std::max(rowCount, row + 1);
			for (uint32_t root = workerLane[index]; root < spans.size();) {
				uint32_t &deepest = lanesDeepest[lanesOf(root)];
				deepest = std::max(deepest, row);
				root = spans[root].Parent < root ? workerLane[spans[root].Parent]
												 : engine::core::FrameGraph::NO_PARENT;
			}
		}
		return rowCount;
	}

	namespace {
		using engine::core::FrameGraph;
		using engine::core::FrameSpan;
		using engine::core::ProfileCategory;
		using engine::core::ProfileOwner;

		// How often the frame graph publishes, in seconds. Index 0 is every
		// frame, which is what the panel did before it could be told otherwise.
		//
		// **Six, spanning two decades.** A quarter of a second is as slow as a
		// reading can be and still feel live; five seconds is what somebody
		// watching a load or a stall wants. Filling the gap between them with
		// more entries would be a longer menu answering the same question.
		constexpr std::array<float, 6> FRAME_GRAPH_INTERVALS{0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f};

		constexpr std::array<const char *, 6> FRAME_GRAPH_INTERVAL_NAMES{
			"every frame", "250 ms", "500 ms", "1 s", "2 s", "5 s"
		};
		constexpr std::array<double, 5> HEAP_INTERVALS{0.0, 5.0, 30.0, 60.0, 300.0};
		constexpr std::array<const char *, 5> HEAP_INTERVAL_NAMES{
			"latest sample", "5 s", "30 s", "1 min", "5 min"
		};

		// One row of a label and a value, which is most of the statistics panel.
		void Row(const char *label, const char *format, ...) {
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			ImGui::TextUnformatted(label);
			ImGui::PopStyleColor();

			ImGui::TableSetColumnIndex(1);
			va_list args;
			va_start(args, format);
			ImGui::TextV(format, args);
			va_end(args);
		}
	}

	void Editor::DrawStatistics() {
		if (!ShowStatistics) {
			return;
		}

		if (!BeginPanel("Statistics", &ShowStatistics)) {
			ImGui::End();
			return;
		}

		if (!Statistics.HasSamples()) {
			ImGui::TextDisabled("no frames measured yet");
			ImGui::End();
			return;
		}

		// The headline, big enough to read from across a desk - which is what
		// somebody watching for a stutter is doing.
		{
			const engine::ui::ScopedFont large(engine::ui::Typeface::Interface, engine::ui::TextSize::Large);
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::BrightColour());
			ImGui::Text("render %.0f fps", static_cast<double>(Statistics.Current()));
			ImGui::PopStyleColor();
		}

		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
		ImGui::Text("  %.2f ms", static_cast<double>(Statistics.CurrentMilliseconds()));
		ImGui::PopStyleColor();

		ImGui::Separator();

		constexpr ImGuiTableFlags FLAGS = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg;

		if (ImGui::BeginTable("##fps", 2, FLAGS)) {
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.45f);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.55f);

			Row("minimum", "%.0f fps", static_cast<double>(Statistics.Minimum()));
			Row("average", "%.0f fps", static_cast<double>(Statistics.Average()));
			Row("maximum", "%.0f fps", static_cast<double>(Statistics.Maximum()));

			// **Jitter, and it is the number that matters for "laggy".** A
			// steady 40 fps reads as smooth and a 60 fps average that drops a
			// frame every second does not - an average alone cannot tell those
			// apart, which is exactly the complaint this panel exists to
			// answer.
			Row("jitter", "%.2f ms", static_cast<double>(Statistics.Jitter()));

			ImGui::EndTable();
		}

		// The simulation runs at its world's fixed rate, independent of render
		// frames. Measured from the focused viewport's world, sampled by the
		// status bar.
		ImGui::SeparatorText("simulation");
		if (ImGui::BeginTable("##simulation", 2, FLAGS)) {
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.45f);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.55f);
			const WorldId world = ViewportWorld(FocusedViewport);
			if (!world.IsValid() || ModeOf(world) == RunMode::Edit) {
				Row("measured", "stopped");
			} else if (!StatusBar.Simulation.Valid) {
				Row("measured", "measuring");
			} else {
				Row("measured", "%.1f tps", static_cast<double>(StatusBar.Simulation.Rate));
			}
			if (world.IsValid()) {
				Row("target", "%.0f tps", Universe->SettingsOf(world).TickRate);
				Row("dropped",
					"%llu ticks",
					static_cast<unsigned long long>(Universe->StatisticsOf(world).DroppedTicks));

				// Tier rows and the joint admission live on the world that
				// simulates, which for a replica is its authority.
				CharacterTierCounts tiers;
				JointCapView joints;
				Universe->Enter(VisualWorldOf(world), [&](engine::ecs::Store &store) {
					tiers = CountCharacterTiers(store);
					joints = ReadJointCap(store);
				});
				const uint32_t tiered = tiers.Tiers[0] + tiers.Tiers[1] + tiers.Tiers[2] + tiers.Tiers[3];
				if (tiered + tiers.Untiered > 0) {
					Row("characters",
						"%u full, %u reduced, %u coarse, %u dormant",
						tiers.Tiers[0],
						tiers.Tiers[1],
						tiers.Tiers[2],
						tiers.Tiers[3]);
					if (tiers.Untiered > 0) Row("untiered", "%u", tiers.Untiered);
					// Process-wide gauges: with several worlds the last one ticked wins.
					const auto micros = engine::core::Metrics::GetGauge("character.step.microseconds");
					const auto stepped = engine::core::Metrics::GetGauge("character.step.stepped");
					if (micros && stepped)
						Row("character step", "%.0f us, %.0f stepped", micros->Value, stepped->Value);
				}
				if (joints.Joints > 0) {
					if (joints.OverCap()) ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
					Row("joints",
						"%llu of %llu cap, %llu inactive",
						static_cast<unsigned long long>(joints.Joints),
						static_cast<unsigned long long>(joints.Cap),
						static_cast<unsigned long long>(joints.Inactive));
					if (joints.OverCap()) ImGui::PopStyleColor();
				}
			}
			ImGui::EndTable();
		}

		ImGui::SeparatorText("this frame");

		if (ImGui::BeginTable("##frame", 2, FLAGS)) {
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.45f);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.55f);

			const engine::render::FrameResult frame = FocusedViewport < ViewportResults.size()
														  ? ViewportResults[FocusedViewport]
														  : engine::render::FrameResult{};
			Row("draw calls", "%u", frame.DrawCalls);
			Row("triangles", "%llu", static_cast<unsigned long long>(frame.Triangles));
			Row("uploads",
				"%.2f MiB in %u buffer%s",
				static_cast<double>(frame.UploadedBytes) / (1024.0 * 1024.0),
				frame.UploadCommandBuffers,
				frame.UploadCommandBuffers == 1 ? "" : "s");
			Row("compute",
				"%u dispatch%s, %u dedicated buffer%s on SDL's unified queue",
				frame.ComputeDispatches,
				frame.ComputeDispatches == 1 ? "" : "es",
				frame.AsyncComputeCommandBuffers,
				frame.AsyncComputeCommandBuffers == 1 ? "" : "s");
			Row("downloads",
				"%u later-transfer buffer%s after the main stream",
				frame.DownloadCommandBuffers,
				frame.DownloadCommandBuffers == 1 ? "" : "s");
			Row("traffic plan",
				"%u command buffer%s, submitted serially",
				frame.TrafficCommandBuffers,
				frame.TrafficCommandBuffers == 1 ? "" : "s");

			size_t instances = 0;
			for (const WorldId world : Universe->Worlds()) {
				if (!Universe->IsRemote(world)) {
					instances += InstanceCountOf(world);
				}
			}
			Row("instances", "%zu", instances);
			Row("worlds", "%zu", Universe->Count());
			Row("backend", "%s", Renderer.BackendName().data());

			ImGui::EndTable();
		}

		ImGui::End();
	}

	void Editor::DrawFrameGraph() {
		DrawFrameGraphPanel(false);
	}

	// One switch per category seen: its colour, its name and its time. Hiding one
	// takes its spans off the graph and its time out of every figure above.
	void Editor::DrawProfileCategories(bool gpu) {
		FrameGraphView &view = gpu ? GpuFrameGraphState : FrameGraphState;
		ENGINE_PROFILE_CAT("frame graph categories", engine::core::ProfileCategory::Render);
		constexpr auto COUNT = static_cast<size_t>(ProfileCategory::Count);
		static_assert(COUNT <= 32, "a category needs a bit in HiddenCategories");
		for (size_t index = 0; index < COUNT; index++) {
			if (view.Categories[index].Spans > 0) view.SeenCategories |= 1u << index;
		}

		const uint32_t before = view.HiddenCategories;
		const auto palette = engine::ui::SystemPalette(engine::ui::AccentColour());
		const auto toggle = [&](size_t index) {
			// Shift keeps this one alone, and again brings the rest back.
			const uint32_t bit = 1u << index;
			if (!ImGui::GetIO().KeyShift) {
				view.HiddenCategories ^= bit;
			} else {
				view.HiddenCategories = view.HiddenCategories == ~bit ? 0 : ~bit;
			}
		};
		const auto swatch = [&](size_t index, bool hidden) {
			const float side = ImGui::GetTextLineHeight() * 0.7f;
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const ImVec2 upper(at.x, at.y + (ImGui::GetTextLineHeight() - side) * 0.5f);
			const ImVec2 lower(upper.x + side, upper.y + side);
			if (hidden) {
				ImGui::GetWindowDrawList()->AddRect(upper, lower, palette[index]);
			} else {
				ImGui::GetWindowDrawList()->AddRectFilled(upper, lower, palette[index]);
			}
			ImGui::Dummy(ImVec2(side, ImGui::GetTextLineHeight()));
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
		};

		const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
		bool first = true;
		for (size_t index = 0; index < COUNT; index++) {
			if ((view.SeenCategories >> index & 1u) == 0) continue;
			const bool hidden = (view.HiddenCategories >> index & 1u) != 0;
			const std::string_view name = engine::core::GetCategoryName(static_cast<ProfileCategory>(index));
			char label[64];
			std::snprintf(
				label,
				sizeof(label),
				"%.*s %.2f",
				static_cast<int>(name.size()),
				name.data(),
				static_cast<double>(view.Categories[index].SelfMilliseconds)
			);
			const float width = ImGui::CalcTextSize(label).x + ImGui::GetTextLineHeight();
			if (!first) {
				ImGui::SameLine(0.0f, engine::ui::Scaled(12.0f));
				if (ImGui::GetCursorScreenPos().x + width > right) ImGui::NewLine();
			}
			first = false;

			ImGui::PushID(static_cast<int>(index));
			ImGui::BeginGroup();
			swatch(index, hidden);
			ImGui::PushStyleColor(
				ImGuiCol_Text, hidden ? engine::ui::MutedColour() : ImGui::GetColorU32(ImGuiCol_Text)
			);
			ImGui::TextUnformatted(label);
			ImGui::PopStyleColor();
			if (hidden) {
				const ImVec2 low = ImGui::GetItemRectMin();
				const ImVec2 high = ImGui::GetItemRectMax();
				const float middle = (low.y + high.y) * 0.5f;
				ImGui::GetWindowDrawList()->AddLine(
					ImVec2(low.x, middle), ImVec2(high.x, middle), engine::ui::MutedColour()
				);
			}
			ImGui::EndGroup();
			if (ImGui::IsItemClicked()) toggle(index);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Click: %s. Shift click: only this, or all again.", hidden ? "show" : "hide"
				);
			}
			ImGui::PopID();
		}
		if (view.HiddenCategories != 0) {
			ImGui::SameLine(0.0f, engine::ui::Scaled(12.0f));
			if (ImGui::SmallButton("show all")) view.HiddenCategories = 0;
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			ImGui::Text("%.2f ms hidden", static_cast<double>(view.Hidden.Milliseconds));
			ImGui::PopStyleColor();
		}

		if (ImGui::CollapsingHeader("Systems")) {
			constexpr ImGuiTableFlags FLAGS =
				ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
			const float busy = std::max(view.ShownFrameMilliseconds() - view.ShownIdleMilliseconds(), 0.0f);
			if (ImGui::BeginTable("##systems", 5, FLAGS)) {
				ImGui::TableSetupColumn("system", ImGuiTableColumnFlags_WidthStretch, 0.18f);
				ImGui::TableSetupColumn("self", ImGuiTableColumnFlags_WidthStretch, 0.1f);
				ImGui::TableSetupColumn("share", ImGuiTableColumnFlags_WidthStretch, 0.1f);
				ImGui::TableSetupColumn("spans", ImGuiTableColumnFlags_WidthStretch, 0.08f);
				ImGui::TableSetupColumn("counts", ImGuiTableColumnFlags_WidthStretch, 0.54f);
				ImGui::TableHeadersRow();
				for (size_t index = 0; index < COUNT; index++) {
					if ((view.SeenCategories >> index & 1u) == 0) continue;
					const auto category = static_cast<ProfileCategory>(index);
					const bool hidden = (view.HiddenCategories >> index & 1u) != 0;
					const std::string name(engine::core::GetCategoryName(category));
					const FrameGraphDisplay::CategoryTotal &total = view.Categories[index];
					ImGui::PushID(static_cast<int>(index));
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					swatch(index, hidden);
					if (ImGui::Selectable(name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
						toggle(index);
					ImGui::TableNextColumn();
					ImGui::Text("%.3f", static_cast<double>(total.SelfMilliseconds));
					ImGui::TableNextColumn();
					if (hidden || busy <= 0.0f || category == ProfileCategory::Idle ||
						category == ProfileCategory::Gpu) {
						ImGui::TextUnformatted("-");
					} else {
						ImGui::Text("%.1f%%", static_cast<double>(total.SelfMilliseconds / busy * 100.0f));
					}
					ImGui::TableNextColumn();
					ImGui::Text("%u", total.Spans);
					ImGui::TableNextColumn();
					std::string counts;
					for (const DiagnosticCount &count : view.Counts) {
						if (count.Category != category) continue;
						char text[96];
						std::snprintf(text, sizeof(text), "%s %.0f", count.Name.c_str(), count.Value);
						if (!counts.empty()) counts += "   ";
						counts += text;
					}
					ImGui::TextUnformatted(counts.c_str());
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
		}
		if (view.HiddenCategories != before) view.DisplayDirty = true;
	}

	void Editor::DrawGpuFrameGraph() {
		DrawFrameGraphPanel(true);
	}

	void Editor::SetFrameGraphMode(bool gpu, DiagnosticAggregation mode) {
		FrameGraphView &view = gpu ? GpuFrameGraphState : FrameGraphState;
		view.Mode = mode;
		// A running graph shows the mode with its next reading. A paused one still
		// has its last ten frames, and an interval's average, max or min needs
		// frames it no longer has.
		const bool kept = mode == DiagnosticAggregation::Latest ||
						  RecentStatisticOf(mode) != engine::core::FrameStatistic::Raw;
		if (view.Paused && kept && view.Sampler && view.Sampler->ReadRecent(RecentStatisticOf(mode), view))
			view.DisplayDirty = true;
	}

	void Editor::FrameGraphKeys(bool gpu) {
		// Elsewhere Q and E fly the camera or are typed.
		if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) || ImGui::GetIO().WantTextInput) return;
		const int step = (ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1 : 0) -
						 (ImGui::IsKeyPressed(ImGuiKey_Q, false) ? 1 : 0);
		if (step != 0) {
			const auto shown = RecentStatisticOf((gpu ? GpuFrameGraphState : FrameGraphState).Mode);
			SetFrameGraphMode(gpu, ModeShowing(engine::core::StepFrameStatistic(shown, step)));
		}
		if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) SaveFrameReport();
	}

	void Editor::SampleFrameRows() {
		const bool running = (FrameGraphVisible && !FrameGraphState.Paused) ||
							 (GpuFrameGraphVisible && GpuFrameGraphEnabled && !GpuFrameGraphState.Paused);
		if (!running) {
			// A pause keeps its rows beside its frames. A closed panel keeps none.
			if (!FrameGraphVisible && !GpuFrameGraphVisible) {
				ReportSystems.Clear();
				ReportCounters.Clear();
				ReportHeap.Clear();
			}
			return;
		}
		{
			ENGINE_PROFILE_CAT("memory sample.systems", engine::core::ProfileCategory::Engine);
			ReportSystems.Begin();
			if (const WorldId world = ViewportWorld(FocusedViewport); world.IsValid()) {
				Universe->Enter(world, [this](engine::ecs::Store &, engine::ecs::Scheduler &scheduler) {
					for (const auto &timing : scheduler.Timings())
						ReportSystems.Put(timing.Name, timing.Milliseconds, 1, true);
				});
			}
		}
		ENGINE_PROFILE_CAT("memory sample.counters", engine::core::ProfileCategory::Engine);
		// Nothing drains the counters in the editor.
		ReportCounters.AddTotals(engine::core::Metrics::Counters());
	}

	void Editor::SaveFrameReport() {
		const auto framesOf = [](const FrameGraphView &view) {
			return view.Sampler ? view.Sampler->CopyRecent() : engine::core::FrameWindow{};
		};
		const engine::core::FrameWindow frames = framesOf(FrameGraphState);
		const engine::core::FrameWindow device = framesOf(GpuFrameGraphState);
		engine::core::DeltaSample updates;
		engine::core::DeltaProfile::Read(updates);
		const std::filesystem::path path = engine::core::NextFrameReportPath(
			engine::assets::ProfileDirectory(), "studio", std::chrono::system_clock::now()
		);
		std::string failure;
		const bool saved = engine::core::WriteFrameReport(
			path,
			{.Program = "studio",
			 .Frames = frames.Frames() > 0 ? &frames : nullptr,
			 .Gpu = device.Frames() > 0 ? &device : nullptr,
			 .Systems = &ReportSystems,
			 .Counters = &ReportCounters,
			 .Heap = engine::core::HeapProfile::IsCompiledIn() ? &ReportHeap : nullptr,
			 .Deltas = engine::core::DeltaProfile::IsEnabled() ? &updates : nullptr},
			failure
		);
		if (saved) {
			ENGINE_INFO(
				"frame report of {} CPU and {} GPU frame(s) written to {}",
				frames.Frames(),
				device.Frames(),
				path.string()
			);
			FrameReportNote = "saved " + path.string();
		} else {
			ENGINE_ERROR("frame report not saved: {}", failure);
			FrameReportNote = failure;
		}
		FrameReportNoteUntil = ImGui::GetTime() + 6.0;
	}

	// The CPU and GPU frame graphs share every control: the update interval,
	// latest/average/max/min, pause, the flame graph and the table. Only where
	// a frame's spans come from differs. The CPU panel reads `FrameGraph`; the
	// GPU panel drains `GpuFrameGraph`, whose device ranges carry their own
	// start offsets and are laid out on the timeline as ordinary spans.
	void Editor::DrawFrameGraphPanel(bool gpu) {
		bool &open = gpu ? ShowGpuFrameGraph : ShowFrameGraph;
		bool &visible = gpu ? GpuFrameGraphVisible : FrameGraphVisible;
		visible = false;
		// Not drawn means not read, whichever way this returns below.
		FrameGraphView &view = gpu ? GpuFrameGraphState : FrameGraphState;
		const auto rest = [&view] {
			if (view.Sampler) view.Sampler->Configure({});
			view.Sampling = false;
		};
		if (!open) {
			if (!gpu && view.Sampler) {
				FrameGraph::SetSink({});
				view.Sampler.reset();
				view.Sampling = false;
			}
			return;
		}

		if (!gpu && FocusFrameGraphFrames > 0) {
			FocusFrameGraphFrames--;
			ImGui::SetNextWindowFocus();
		}
		if (!BeginPanel(gpu ? "GPU FrameGraph" : "CPU FrameGraph###Frame Graph", &open)) {
			rest();
			ImGui::End();
			return;
		}
		visible = true;

		frame_graph_detail::UpdateFrameGraphCounters(
			view.PresentationSummary,
			view.HasPresentationSummary,
			view.DroppedGpuMarks,
			view.Paused,
			Statistics,
			[this] { return Renderer.DroppedProfileMarks(); }
		);
		if (gpu) {
			ImGui::Checkbox("enabled", &GpuFrameGraphEnabled);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Write GPU timestamps while this panel is open. Off writes none.");
			}
			ImGui::SameLine();
			ImGui::Checkbox("precise breakdown", &GpuFrameGraphPrecise);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"A timestamp range per shader pass. A still world is drawn a few times for this and\n"
					"then keeps its last reading. Off, each frame carries one range (gpu frame)\n"
					"plus the compute producers' own totals, which costs the device two writes."
				);
			}
			if (!Renderer.Timed()) {
				ImGui::SameLine();
				ImGui::TextDisabled("this device has no GPU timestamps");
			}
			if (!GpuFrameGraphEnabled) {
				ImGui::TextDisabled("disabled - nothing is recorded");
				ImGui::End();
				return;
			}
			if (view.DroppedGpuMarks > 0) {
				ImGui::TextColored(
					ImVec4(1.0f, 0.55f, 0.2f, 1.0f),
					"%zu GPU timestamp marks dropped; the pool grows for the next frame",
					view.DroppedGpuMarks
				);
			}
			view.ShowCascadedCaches = false;
		} else {
			if (ImGui::RadioButton("Frame timings", !view.ShowCascadedCaches)) {
				view.ShowCascadedCaches = false;
			}
			ImGui::SameLine();
			if (ImGui::RadioButton("Cascaded Cache Hits", view.ShowCascadedCaches)) {
				view.ShowCascadedCaches = true;
			}
			if (!view.ShowCascadedCaches) {
				ImGui::SameLine();
				if (ImGui::Checkbox("precise breakdown", &view.Precise)) view.DisplayDirty = true;
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip(
						"Every scope. Off, one bar for each system that ran, with the time of all inside "
						"it.\n"
						"A saved report has every scope either way."
					);
				}
			}
		}

		if (view.ShowCascadedCaches) {
			ImGui::TextUnformatted("Live collection, sampled display (250 ms).");

			if (ViewportPresentations.empty()) {
				ImGui::TextDisabled("no viewport cache has been observed yet");
				ImGui::End();
				return;
			}
			view.CacheViewport = std::min(view.CacheViewport, ViewportPresentations.size() - 1);
			ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));
			if (ImGui::BeginCombo("viewport", ViewportTitle(view.CacheViewport))) {
				for (size_t index = 0; index < ViewportPresentations.size(); index++) {
					const bool selected = view.CacheViewport == index;
					if (ImGui::Selectable(ViewportTitle(index), selected)) {
						view.CacheViewport = index;
					}
					if (selected) {
						ImGui::SetItemDefaultFocus();
					}
				}
				ImGui::EndCombo();
			}

			engine::render::PresentationCacheProfile &profile =
				ViewportPresentations[view.CacheViewport].CacheProfile();
			ImGui::SameLine();
			if (ImGui::Button("Reset counters")) {
				profile.Reset();
				view.NextCacheProfile = 0.0;
			}
			if (frame_graph_detail::SampleCacheProfile(view, profile, view.CacheViewport, ImGui::GetTime())) {
				view.CachePassActivity = Renderer.ViewPassActivity(view.CacheViewport);
				view.CacheRecording = view.CacheViewport < ViewportResults.size()
										  ? ViewportResults[view.CacheViewport]
										  : engine::render::FrameResult{};
			}
			const auto activities = view.CacheProfile.Activities();
			const auto &damage = view.CacheProfile.LastDamage();
			const auto drawDamage = [&](bool host) {
				const int columns = host ? 2 : 4;
				if (!ImGui::BeginTable("dirty bits", columns, ImGuiTableFlags_SizingStretchProp)) return;
				for (int pair = 0; pair < columns / 2; pair++) {
					ImGui::TableSetupColumn("flag", ImGuiTableColumnFlags_WidthStretch);
					ImGui::TableSetupColumn(
						"dirty", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(80.0f)
					);
				}
				ImGui::TableHeadersRow();
				size_t shown = 0;
				for (const auto &flag : frame_graph_detail::DAMAGE_FLAGS) {
					if (flag.Host != host) continue;
					const int column = static_cast<int>(shown++ % 2) * 2;
					if (column == 0) ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(column);
					ImGui::TextUnformatted(flag.Name);
					ImGui::TableSetColumnIndex(column + 1);
					if (!view.CacheProfile.HasObservations())
						ImGui::TextDisabled("not seen");
					else
						ImGui::TextUnformatted(damage.*flag.Member ? "true" : "false");
				}
				ImGui::EndTable();
			};

			constexpr ImGuiTableFlags flags = ImGuiTableFlags_BordersV | ImGuiTableFlags_RowBg |
											  ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp |
											  ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate;
			const auto drawCaches = [&](bool host) {
				if (ImGui::BeginTable("cache activity", 5, flags)) {
					ImGui::TableSetupColumn("layer", ImGuiTableColumnFlags_WidthStretch, 2.0f);
					ImGui::TableSetupColumn(
						"last", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(64.0f)
					);
					ImGui::TableSetupColumn(
						"hits",
						ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending,
						engine::ui::Scaled(80.0f)
					);
					ImGui::TableSetupColumn(
						"writes",
						ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending,
						engine::ui::Scaled(80.0f)
					);
					ImGui::TableSetupColumn(
						"hit rate",
						ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending,
						engine::ui::Scaled(80.0f)
					);
					ImGui::TableHeadersRow();

					const size_t group = host ? 1 : 0;
					ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs();
					frame_graph_detail::CacheSort sort;
					const bool sorted = specs != nullptr && specs->SpecsCount > 0;
					if (sorted) sort = {specs->Specs[0].ColumnIndex, specs->Specs[0].SortDirection};
					if (view.CacheOrderRevision[group] != view.CacheProfileRevision ||
						(specs != nullptr && specs->SpecsDirty)) {
						frame_graph_detail::BuildCacheOrder(
							activities, host, sorted ? &sort : nullptr, view.CacheOrder[group]
						);
						view.CacheOrderRevision[group] = view.CacheProfileRevision;
						if (specs != nullptr) specs->SpecsDirty = false;
					}
					for (const size_t index : view.CacheOrder[group]) {
						const engine::render::PresentationCacheLayerInfo &layer =
							engine::render::PRESENTATION_CACHE_LAYERS[index];
						const engine::render::PresentationCacheActivity &activity = activities[index];
						const uint64_t decisions = activity.Hits + activity.Writes;
						const double hitRate = decisions == 0 ? 0.0
															  : static_cast<double>(activity.Hits) * 100.0 /
																	static_cast<double>(decisions);

						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(0);
						const float indent =
							sorted ? 0.0f : engine::ui::Scaled(16.0f) * static_cast<float>(layer.Depth);
						if (indent > 0.0f) ImGui::Indent(indent);
						ImGui::TextUnformatted(layer.Name.data(), layer.Name.data() + layer.Name.size());
						if (indent > 0.0f) ImGui::Unindent(indent);
						ImGui::TableSetColumnIndex(1);
						if (activity.Last ==
							engine::render::PresentationCacheActivity::Decision::NotApplicable) {
							ImGui::TextDisabled("n/a");
						} else if (activity.Last ==
								   engine::render::PresentationCacheActivity::Decision::NotObserved) {
							ImGui::TextDisabled("not seen");
						} else if (activity.Wrote()) {
							ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
							ImGui::TextUnformatted("write");
							ImGui::PopStyleColor();
						} else {
							ImGui::TextUnformatted("hit");
						}
						ImGui::TableSetColumnIndex(2);
						ImGui::Text("%" PRIu64, activity.Hits);
						ImGui::TableSetColumnIndex(3);
						ImGui::Text("%" PRIu64, activity.Writes);
						ImGui::TableSetColumnIndex(4);
						if (decisions == 0) {
							ImGui::TextDisabled("-");
						} else {
							ImGui::Text("%.1f%%", hitRate);
						}
					}
					ImGui::EndTable();
				}
			};
			for (const bool host : {false, true}) {
				ImGui::PushID(host ? "host" : "viewport");
				ImGui::SeparatorText(host ? "Host Studio UI and presentation" : "Viewport scene and game UI");
				drawDamage(host);
				drawCaches(host);
				ImGui::PopID();
			}

			ImGui::SeparatorText("GPU effective inputs (last scene recording)");
			if (ImGui::BeginTable("GPU activity", 4, ImGuiTableFlags_SizingStretchProp)) {
				for (size_t index = 0; index < frame_graph_detail::PASS_FLAGS.size(); index++) {
					const auto &flag = frame_graph_detail::PASS_FLAGS[index];
					if (index % 2 == 0) ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(static_cast<int>(index % 2) * 2);
					ImGui::TextUnformatted(flag.Name);
					ImGui::TableSetColumnIndex(static_cast<int>(index % 2) * 2 + 1);
					if (!view.CachePassActivity.Valid)
						ImGui::TextDisabled("not seen");
					else
						ImGui::TextUnformatted(view.CachePassActivity.*flag.Member ? "true" : "false");
				}
				ImGui::EndTable();
			}
			ImGui::SeparatorText("Last renderer call: recorded work");
			if (!view.CacheRecording.Submitted) {
				ImGui::TextDisabled("no submission recorded");
			} else {
				ImGui::Text(
					"%u draws | %u compute dispatches | %u uploads",
					view.CacheRecording.DrawCalls,
					view.CacheRecording.ComputeDispatches,
					view.CacheRecording.UploadCommandBuffers
				);
				ImGui::Text(
					"instance rows: %u dirty / %u | chunks: %u dirty / %u",
					view.CacheRecording.InstanceRowsDirty,
					view.CacheRecording.InstanceRows,
					view.CacheRecording.InstanceChunksDirty,
					view.CacheRecording.InstanceChunks
				);
				ImGui::Text(
					"SurfaceCapturePlanWrite %s | surface passes %u",
					view.CacheRecording.SurfaceCapturePlanWrite ? "true" : "false",
					view.CacheRecording.SurfacePasses
				);
				ImGui::Text(
					"uploaded %" PRIu64 " B | scheduled writes %" PRIu64 " B | queue traffic %" PRIu64 " B",
					view.CacheRecording.UploadedBytes,
					view.CacheRecording.ScheduledWriteBytes,
					view.CacheRecording.QueueTransferBytes
				);
				for (const auto node : view.CacheRecording.Nodes)
					ImGui::TextUnformatted(node.Text().data(), node.Text().data() + node.Text().size());
			}

			const double now = ImGui::GetTime();
			if (now >= view.NextImageGraphProfile || view.NextImageGraphProfile - now > 0.25) {
				view.ImageGraphProfile = engine::render::ImageGraphProfile(Renderer);
				view.NextImageGraphProfile = now + 0.25;
			}
			ImGui::Separator();
			ImGui::Text("live image graphs (all worlds)");
			ImGui::TextDisabled("lifetime traffic and sampled residency");
			if (view.ImageGraphProfile.Evaluations == 0 && view.ImageGraphProfile.CacheHits == 0) {
				ImGui::TextDisabled("writes n/a | hits n/a");
			} else {
				ImGui::Text(
					"writes %" PRIu64 " | hits %" PRIu64,
					view.ImageGraphProfile.Evaluations,
					view.ImageGraphProfile.CacheHits
				);
			}
			ImGui::Text(
				"dispatches %" PRIu64 " | commands %" PRIu64,
				view.ImageGraphProfile.ComputeDispatches,
				view.ImageGraphProfile.CommandBuffers
			);
			ImGui::Text(
				"allocated %" PRIu64 " B | copied %" PRIu64 " B | resident %" PRIu64 " B",
				view.ImageGraphProfile.AllocatedBytes,
				view.ImageGraphProfile.CopiedBytes,
				view.ImageGraphProfile.ResidentBytes
			);
			if (view.ImageGraphProfile.HasGpuTimings) {
				ImGui::Text("GPU %.3f us", view.ImageGraphProfile.GpuMicroseconds);
			} else {
				ImGui::TextDisabled("GPU timing unavailable");
			}

			rest();
			ImGui::End();
			return;
		}

		// --- what is shown, and when it changes -----------------------------
		//
		// **Collected only while this panel is open.** Recording every span of
		// every frame is real work, and the reason to open this panel is that
		// work is scarce. The client's overlay makes the same trade.
		//
		// What is *drawn* is a snapshot this function publishes rather than the
		// live buffer, and every control below decides when that publish
		// happens. Drawing the live buffer directly is what made the panel
		// hard to use for its one job: at sixty frames a second a bar is gone
		// before the pointer reaches it.
		const int chosen = std::clamp(view.Interval, 0, static_cast<int>(FRAME_GRAPH_INTERVALS.size()) - 1);
		const float interval = FRAME_GRAPH_INTERVALS[static_cast<size_t>(chosen)];
		// Both panels of a played world are one run, and the graphs cover the two.
		const auto shownWorld = [&] {
			const WorldId world = RunScope();
			return world.IsValid() ? std::string(Universe->NameOf(world).Text()) : std::string();
		};

		{
			ENGINE_PROFILE_CAT("frame graph sampling", engine::core::ProfileCategory::Engine);

			const bool opened = !view.Sampler;
			if (opened) view.Sampler = std::make_shared<FrameGraphSampler>();
			FrameGraphSampler &sampler = *view.Sampler;
			sampler.Configure({
				.Active = !view.Paused,
				.Interval = static_cast<double>(interval),
				.Mode = view.Mode,
				.OwnerFilter = view.OwnerFilter,
				.DomainFilter = view.DomainFilter,
				.HiddenCategories = view.HiddenCategories,
				.Precise = view.Precise,
			});

			if (!gpu) {
				// Frames reach the sampler as they are analysed. The last one that
				// finished before it was listening is handed over here, so opening
				// or resuming the panel does not draw one repaint of old numbers.
				if (!view.Paused && !view.Sampling && (interval <= 0.0f || view.Spans.empty())) {
					FrameGraph::Flush();
					sampler.Add({
						.Spans = FrameGraph::Spans(),
						.Counts = FrameGraph::Counts(),
						.Seconds = static_cast<double>(engine::core::Clock::Nanoseconds()) / 1e9,
						.Milliseconds = FrameGraph::FrameMilliseconds(),
						.IdleMilliseconds = FrameGraph::CategoryMilliseconds(ProfileCategory::Idle),
						.UnmarkedMilliseconds = FrameGraph::UnmarkedMilliseconds(),
						.Dropped = FrameGraph::Dropped(),
						.OffThreadDropped = FrameGraph::OffThreadDropped(),
						.Hit = FrameGraph::Triggered(),
					});
				}
				if (opened) {
					FrameGraph::SetSink([held = view.Sampler](const engine::core::AnalysedFrame &frame) {
						held->Add(frame);
					});
				}
				view.Sampling = !view.Paused;
			} else if (!view.Paused) {
				// The GPU source has nothing new on most CPU frames (a query pool
				// resolves a few frames late), and a frame with nothing new is
				// skipped instead of sampled as an empty one.
				engine::core::GpuFrameGraph::Drain(GpuSample);
				const auto [first, last] = GpuSample.LastFrame;
				GpuFrameSpans.assign(GpuSample.Spans.begin() + first, GpuSample.Spans.begin() + last);
				float end = 0.0f;
				float sum = 0.0f;
				for (FrameSpan &span : GpuFrameSpans) {
					// Device ranges are measured, not reported concurrently with
					// a CPU parent, so the timeline places them by their start.
					span.Category = ProfileCategory::Render;
					span.Reported = false;
					end = std::max(end, span.StartMilliseconds + span.Milliseconds);
					sum += span.Milliseconds;
				}
				// One root over the device frame, the passes beneath it, so the
				// flame lays them out on a timeline the way the CPU tree is.
				// Passes that ran at the same time (async compute) are siblings that
				// overlap, which the layout puts on rows of their own.
				if (GpuFrameSpans.size() > 1) {
					std::stable_sort(
						GpuFrameSpans.begin(),
						GpuFrameSpans.end(),
						[](const FrameSpan &a, const FrameSpan &b) {
							return a.StartMilliseconds < b.StartMilliseconds;
						}
					);
					// Passes that follow each other may read a clock step into one
					// another, which is not running at once.
					constexpr float CLOCK_STEP = 1.0e-4f;
					float before = 0.0f;
					for (FrameSpan &span : GpuFrameSpans) {
						if (span.StartMilliseconds < before && span.StartMilliseconds + CLOCK_STEP >= before)
							span.StartMilliseconds = before;
						before = span.StartMilliseconds + span.Milliseconds;
						span.Depth = 1;
						span.Parent = 0;
					}
					FrameSpan root;
					root.Parent = engine::core::FrameGraph::NO_PARENT;
					root.Name = "gpu frame";
					root.Milliseconds = end;
					root.SelfMilliseconds = std::max(end - sum, 0.0f);
					root.Category = ProfileCategory::Render;
					GpuFrameSpans.insert(GpuFrameSpans.begin(), root);
				}
				if (GpuSample.Frames > 0) {
					sampler.Add({
						.Spans = GpuFrameSpans,
						.Counts = {},
						.Seconds = static_cast<double>(engine::core::Clock::Nanoseconds()) / 1e9,
						.Milliseconds = end,
						.UnmarkedMilliseconds = std::max(end - sum, 0.0f),
						.Dropped = GpuSample.Dropped,
					});
				}
			}

			std::optional<engine::core::FrameTriggerHit> fired;
			bool stale = false;
			if (!view.Paused && sampler.Take(view, stale, fired)) {
				view.TakenWorld = shownWorld();
				view.TakenSeconds = ImGui::GetTime();
				view.DisplayDirty = stale;
				view.TableOrderDirty = true;
				view.FocusRoot = FrameGraph::NO_PARENT;
				// **The graph pauses itself on the frame the rule fired**, which is
				// the frame worth reading, and the sampler published exactly that
				// one.
				if (fired) {
					view.Paused = true;
					view.PausedByRule = true;
					view.Fired = *fired;
				}
			}
		}

		FrameGraphKeys(gpu);
		if (view.DisplayDirty) {
			ENGINE_PROFILE_CAT("frame graph layout", engine::core::ProfileCategory::Engine);
			BuildFrameGraphDisplay(view);
			view.TableOrderDirty = true;
			view.FocusRoot = FrameGraph::NO_PARENT;
			view.DisplayDirty = false;
		}
		// Every figure below is without the hidden categories.
		const float frameMs = view.ShownFrameMilliseconds();
		const float idleMs = view.ShownIdleMilliseconds();
		const float busyMs = std::max(frameMs - idleMs, 0.0f);

		const std::vector<DiagnosticSpan> &graphSpans = view.DisplaySpans;
		const std::vector<DiagnosticSpan> &spans = view.Selected();

		const char *millisecondsFormat = frameMs < 1.0f ? "%.3f" : "%.2f";
		// The graph closes once per update-loop iteration. Presentation may span
		// several of those iterations while the presentation schedule is waiting
		// for its next opportunity, so this duration is not the inverse of FPS.
		// The GPU panel's frame is the device's: from its first timestamp to its
		// last, with `unmarked` the gaps no range covered.
		const char *frameLabel = gpu ? "device" : "update";
		ImGui::Text(frameMs < 1.0f ? "%s %.3f ms" : "%s %.2f ms", frameLabel, static_cast<double>(frameMs));
		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
		if (frameMs < 1.0f) {
			ImGui::Text(
				"  busy %.3f   idle %.3f   unmarked %.3f",
				static_cast<double>(busyMs),
				static_cast<double>(idleMs),
				static_cast<double>(view.UnmarkedMilliseconds)
			);
		} else {
			ImGui::Text(
				"  busy %.2f   idle %.2f   unmarked %.2f",
				static_cast<double>(busyMs),
				static_cast<double>(idleMs),
				static_cast<double>(view.UnmarkedMilliseconds)
			);
		}
		ImGui::PopStyleColor();

		if (view.HasPresentationSummary) {
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			ImGui::Text(
				"render %.2f ms / %.0f fps",
				static_cast<double>(view.PresentationSummary.CurrentMilliseconds),
				static_cast<double>(view.PresentationSummary.Current)
			);
			ImGui::PopStyleColor();
		}

		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
		// The rate the loop actually schedules, which under Decoupled Display is
		// the display rate rather than the four configured ceilings alone.
		if (VerticalSync && !(DecoupledDisplay && !Settings.Headless)) {
			ImGui::TextUnformatted("render cap display (vsync)");
		} else if (const float cap = ScheduledRate(); cap > 0.0f) {
			ImGui::Text("render cap %.0f fps", static_cast<double>(cap));
		} else {
			ImGui::TextUnformatted("render cap unlimited");
		}
		ImGui::PopStyleColor();
		ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
		ImGui::TextUnformatted("owner self + reported work");
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Sums named self work, including reported producer durations. Overlapping producers can "
				"exceed frame wall time."
			);
		}
		for (size_t index = static_cast<size_t>(ProfileOwner::Engine);
			 index < static_cast<size_t>(ProfileOwner::Count);
			 index++) {
			const float milliseconds = view.OwnerMilliseconds[index];
			if (milliseconds <= 0.0f) {
				continue;
			}
			const auto owner = static_cast<ProfileOwner>(index);
			const std::string_view name = engine::core::GetProfileOwnerName(owner);
			ImGui::SameLine();
			ImGui::Text(
				frameMs < 1.0f ? "%.*s %.3f" : "%.*s %.2f",
				static_cast<int>(name.size()),
				name.data(),
				static_cast<double>(milliseconds)
			);
		}
		// CPU self time per loop: what the world's fixed ticks cost against
		// what drawing them cost.
		for (const auto domain :
			 {engine::core::ProfileDomain::Simulation, engine::core::ProfileDomain::Render}) {
			const std::string_view name = engine::core::GetProfileDomainName(domain);
			ImGui::SameLine();
			ImGui::Text(
				frameMs < 1.0f ? "| %.*s %.3f" : "| %.*s %.2f",
				static_cast<int>(name.size()),
				name.data(),
				static_cast<double>(view.DomainMilliseconds[static_cast<size_t>(domain)])
			);
		}
		if (const WorldId world = ViewportWorld(FocusedViewport);
			world.IsValid() && ModeOf(world) != RunMode::Edit && StatusBar.Simulation.Valid) {
			ImGui::SameLine();
			ImGui::Text("| sim %.0f tps", static_cast<double>(StatusBar.Simulation.Rate));
		}
		ImGui::PopStyleColor();

		// --- the controls ----------------------------------------------------

		{
			ENGINE_PROFILE_CAT("frame graph controls", engine::core::ProfileCategory::Render);
			if (ImGui::Button(view.Paused ? "Resume" : "Pause")) {
				view.Paused = !view.Paused;

				// Resuming disarms the latch, so the next matching frame stops the
				// graph again. Pausing by hand clears the label rather than leaving
				// a stale rule named beside a pause nobody's rule took.
				view.PausedByRule = false;
				FrameGraph::ClearTrigger();

				// Resuming starts the next interval from now, so the freeze ends
				// with a whole fresh window rather than what was left of the old.
				view.Sampler->Restart(interval <= 0.0f);
			}

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Freeze what is on screen. Nothing is sampled while paused, so the\n"
					"numbers below are exactly the ones that were there when it was pressed."
				);
			}

			ImGui::SameLine();
			ImGui::SetNextItemWidth(engine::ui::Scaled(120.0f));
			if (ImGui::BeginCombo("update", FRAME_GRAPH_INTERVAL_NAMES[static_cast<size_t>(chosen)])) {
				for (int index = 0; index < static_cast<int>(FRAME_GRAPH_INTERVALS.size()); index++) {
					const bool selected = index == chosen;
					if (ImGui::Selectable(FRAME_GRAPH_INTERVAL_NAMES[static_cast<size_t>(index)], selected)) {
						view.Interval = index;
					}
					if (selected) {
						ImGui::SetItemDefaultFocus();
					}
				}
				ImGui::EndCombo();
			}

			ImGui::SameLine();
			ImGui::SetNextItemWidth(engine::ui::Scaled(92.0f));
			const std::string ownerName(engine::core::GetProfileOwnerName(view.OwnerFilter));
			if (ImGui::BeginCombo("owner", ownerName.c_str())) {
				for (size_t index = 0; index < static_cast<size_t>(ProfileOwner::Count); index++) {
					const auto owner = static_cast<ProfileOwner>(index);
					const std::string name(engine::core::GetProfileOwnerName(owner));
					if (ImGui::Selectable(name.c_str(), owner == view.OwnerFilter)) {
						view.OwnerFilter = owner;
						view.DisplayDirty = true;
					}
				}
				ImGui::EndCombo();
			}

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Show all nested application work, or only spans submitted by one product layer."
				);
			}

			ImGui::SameLine();
			ImGui::SetNextItemWidth(engine::ui::Scaled(104.0f));
			const std::string domainName(engine::core::GetProfileDomainName(view.DomainFilter));
			if (ImGui::BeginCombo("domain", domainName.c_str())) {
				for (size_t index = 0; index < static_cast<size_t>(engine::core::ProfileDomain::Count);
					 index++) {
					const auto domain = static_cast<engine::core::ProfileDomain>(index);
					const std::string name(engine::core::GetProfileDomainName(domain));
					if (ImGui::Selectable(name.c_str(), domain == view.DomainFilter)) {
						view.DomainFilter = domain;
						view.DisplayDirty = true;
					}
				}
				ImGui::EndCombo();
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Simulation is world ticks: ECS, physics, scripts and network. Render is drawing "
					"them: render and GPU."
				);
			}

			ImGui::SameLine();

			ImGui::SetNextItemWidth(engine::ui::Scaled(92.0f));
			constexpr std::array<const char *, 7> MODE_NAMES{
				"latest", "average", "max", "min", "q50 of 10", "q90 of 10", "max of 10"
			};
			// Average, max and min choose from an interval, and "every frame" has
			// none: they are greyed there and act as the latest frame.
			const auto needsInterval = [](size_t index) {
				return index >= static_cast<size_t>(DiagnosticAggregation::Average) &&
					   index <= static_cast<size_t>(DiagnosticAggregation::Minimum);
			};
			const auto mode = static_cast<size_t>(view.Mode);
			const bool idle = interval <= 0.0f && needsInterval(mode);
			if (ImGui::BeginCombo("mode", MODE_NAMES[idle ? 0 : mode])) {
				for (size_t index = 0; index < MODE_NAMES.size(); index++) {
					ImGui::BeginDisabled(interval <= 0.0f && needsInterval(index));
					if (ImGui::Selectable(MODE_NAMES[index], index == mode))
						SetFrameGraphMode(gpu, static_cast<DiagnosticAggregation>(index));
					ImGui::EndDisabled();
				}
				ImGui::EndCombo();
			}

			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Latest takes the current frame. Average builds a structural mean.\n"
					"Max and Min select one complete frame of the interval by total frame\n"
					"time, preserving the actual hierarchy.\n"
					"q50, q90 and max of 10 pick each figure on its own from the last ten\n"
					"frames. Q and E step through latest and these three."
				);
			}

			ImGui::SameLine();
			if (ImGui::Button("Save report")) SaveFrameReport();
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"F1. Writes latest, q50, q90 and max of the last ten frames to one\n"
					"Markdown file: both graphs, categories, systems, counters and heap."
				);
			}
			if (ImGui::GetTime() < FrameReportNoteUntil) {
				ImGui::SameLine();
				ImGui::TextUnformatted(FrameReportNote.c_str());
			}

			if (view.Paused) {
				const std::string held =
					DescribeHeldFrames(view.TakenWorld, shownWorld(), ImGui::GetTime() - view.TakenSeconds);
				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				if (view.PausedByRule) {
					ImGui::Text(
						"- stopped: %s was %.2f ms (%s)",
						view.Fired.Subject.c_str(),
						static_cast<double>(view.Fired.Reading),
						held.c_str()
					);
				} else {
					ImGui::Text("- paused: %s", held.c_str());
				}
				ImGui::PopStyleColor();
			} else if (interval > 0.0f && view.Mode == DiagnosticAggregation::Average) {
				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
				ImGui::Text("- mean of %u frame(s)", view.PublishedFrames);
				ImGui::PopStyleColor();
			}
		}

		DrawProfileCategories(gpu);

		// **The share is of busy, not of the frame.** With vsync on, fifteen of
		// a sixteen millisecond frame are a sleep - so a span measured against
		// the whole frame reads as one per cent whatever it costs, and the
		// panel becomes one on which nothing is ever worth optimising.
		// **Two different things, so two lines.** A scope that found the tree too
		// deep or the buffer full is missing time, and shows as `dropped spans`. One
		// opened on another thread took none of this frame's time, and a play with
		// worlds on workers has hundreds of those in every frame.
		const size_t offThread = std::min(view.OffThreadDropped, view.Dropped);
		const size_t lost = view.Dropped - offThread;
		if (const size_t skipped = gpu ? 0 : FrameGraph::SkippedFrames(); skipped > 0) {
			ImGui::TextDisabled("%zu frames left out - the analysis thread was behind", skipped);
		}
		if (lost > 0) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			if (gpu) {
				ImGui::Text(
					"%zu GPU ranges past the buffer in these %u frames; their time reads as unaccounted",
					lost,
					view.PublishedFrames
				);
			} else {
				ImGui::Text(
					"%zu spans lost in these %u frames - deeper than %u, or past %zu in a frame; their time "
					"is in the bars named dropped spans",
					lost,
					view.PublishedFrames,
					FrameGraph::MAXIMUM_DEPTH,
					FrameGraph::MAXIMUM_SPANS
				);
			}
			ImGui::PopStyleColor();
		}
		if (offThread > 0) {
			ImGui::TextDisabled(
				"%zu scopes on other threads are not in the tree; no time of this one is missing", offThread
			);
		}

		// **The switch lives in Preferences > Compute now, and this says so.**
		// It used to sit here, on the argument that the dropped-span line above
		// is the symptom and the switch is the cure, so a menu between them is a
		// warning you have to know what to do about. That argument was right
		// about the *pairing* and wrong about the place: it is one of several
		// decisions about how this process uses its cores, the rest of which had
		// nowhere to be, and a checkbox that changes how the whole engine
		// dispatches is not a property of a panel. The pairing survives as this
		// line, which is the part that was actually load-bearing.
		//
		// Said whenever it is on rather than only when spans are dropped,
		// because the whole risk of the switch is reading a number taken with it
		// and treating it as the engine's real cost.
		// An unoptimised profile still helps locate work, but its timings do not
		// describe the release preset. Keep that distinction visible in the panel.
#if defined(__OPTIMIZE__) || (defined(_MSC_VER) && defined(NDEBUG))
		constexpr bool optimised = true;
#else
		constexpr bool optimised = false;
#endif
		if (!optimised) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			ImGui::TextUnformatted("unoptimised engine build (-O0); release timings differ");
			ImGui::PopStyleColor();
		}

		if (engine::parallel::ForceSerialCompute()) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			ImGui::TextUnformatted("serial compute is on - these timings are not the shipped cost");
			ImGui::PopStyleColor();
		} else if (offThread > 0) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			ImGui::TextUnformatted("Preferences > Compute > force serial compute puts them in it");
			ImGui::PopStyleColor();
		}
		// --- the event scheduler ---------------------------------------------
		//
		// **Rules live here and run in `FrameGraph::EndFrame`.** This panel
		// samples four times a second at its shortest interval, and the frame a
		// rule is written for is one frame long, so a rule tested here would
		// miss almost every spike it was written to catch. What is here is the
		// writing of them.
		//
		// Folded away by default: most sessions never write one, and an empty
		// table above the flame graph would push the thing somebody opened the
		// panel for off the screen.
		if (!gpu &&
			ImGui::CollapsingHeader(view.Triggers.empty() ? "Event scheduler" : "Event scheduler (armed)")) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			ImGui::TextWrapped(
				"A rule stops the graph on the frame that meets it, so the picture left on "
				"screen is the bad frame rather than an average that contains it."
			);
			ImGui::PopStyleColor();

			bool changed = false;
			size_t remove = view.Triggers.size();

			for (size_t index = 0; index < view.Triggers.size(); index++) {
				engine::core::FrameTrigger &rule = view.Triggers[index];
				ImGui::PushID(static_cast<int>(index));

				changed |= ImGui::Checkbox("##on", &rule.Enabled);
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip(
						"A rule that is off is kept, so it can be armed again without retyping."
					);
				}

				// **The names come from `core` rather than from a table here.**
				// The preferences file writes the same words, and two tables
				// that have to agree are one commit from disagreeing - a rule
				// that loads as a different subject than it was saved as.
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				const std::string subject(engine::core::GetTriggerSubjectName(rule.Subject));
				if (ImGui::BeginCombo("##subject", subject.c_str())) {
					for (size_t at = 0; at <= static_cast<size_t>(engine::core::TriggerSubject::Dropped);
						 at++) {
						const auto option = static_cast<engine::core::TriggerSubject>(at);
						const std::string name(engine::core::GetTriggerSubjectName(option));
						if (ImGui::Selectable(name.c_str(), option == rule.Subject)) {
							rule.Subject = option;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}

				// Only the subjects that name something get a name to edit. A
				// field that is ignored is one somebody fills in and then
				// wonders why the rule does not fire.
				if (rule.Subject == engine::core::TriggerSubject::Span ||
					rule.Subject == engine::core::TriggerSubject::SpanSelf) {
					ImGui::SameLine();
					ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));

					std::vector<char> buffer(128, '\0');
					std::snprintf(buffer.data(), buffer.size(), "%s", rule.Name.c_str());
					if (ImGui::InputTextWithHint("##name", "span name", buffer.data(), buffer.size())) {
						rule.Name = buffer.data();
						changed = true;
					}

					// **The names in the frame, offered rather than typed.** A
					// rule matches exactly, and `pump events` typed as `pump
					// event` is a rule that never fires and says nothing about
					// why. The list is what was published, which is what a
					// person is looking at when they write the rule.
					ImGui::SameLine();
					if (ImGui::BeginCombo("##pick", "", ImGuiComboFlags_NoPreview)) {
						for (const DiagnosticSpan &span : spans) {
							if (ImGui::Selectable(span.Name.c_str())) {
								rule.Name = span.Name;
								changed = true;
							}
						}
						ImGui::EndCombo();
					}
				} else if (rule.Subject == engine::core::TriggerSubject::Category) {
					ImGui::SameLine();
					ImGui::SetNextItemWidth(engine::ui::Scaled(120.0f));
					const std::string current(engine::core::GetCategoryName(rule.Category));
					if (ImGui::BeginCombo("##category", current.c_str())) {
						for (size_t at = 0; at < static_cast<size_t>(ProfileCategory::Count); at++) {
							const auto category = static_cast<ProfileCategory>(at);
							const std::string name(engine::core::GetCategoryName(category));
							if (ImGui::Selectable(name.c_str(), category == rule.Category)) {
								rule.Category = category;
								changed = true;
							}
						}
						ImGui::EndCombo();
					}
				}

				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(70.0f));
				const std::string test(engine::core::GetTriggerTestName(rule.Test));
				if (ImGui::BeginCombo("##test", test.c_str())) {
					for (const engine::core::TriggerTest option :
						 {engine::core::TriggerTest::Above, engine::core::TriggerTest::Below}) {
						const std::string name(engine::core::GetTriggerTestName(option));
						if (ImGui::Selectable(name.c_str(), option == rule.Test)) {
							rule.Test = option;
							changed = true;
						}
					}
					ImGui::EndCombo();
				}

				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(90.0f));
				const bool counting = rule.Subject == engine::core::TriggerSubject::Dropped;
				if (ImGui::InputFloat(
						"##threshold", &rule.Threshold, 0.0f, 0.0f, counting ? "%.0f" : "%.2f ms"
					)) {
					changed = true;
				}

				ImGui::SameLine();
				if (ImGui::Button("x")) {
					remove = index;
				}

				ImGui::PopID();
			}

			if (remove < view.Triggers.size()) {
				view.Triggers.erase(view.Triggers.begin() + static_cast<ptrdiff_t>(remove));
				changed = true;
			}

			if (ImGui::Button("Add rule")) {
				// Seeded with the case this was built for rather than with an
				// empty row: a rule with no name matches no span, and a first
				// row that does nothing teaches nothing about what a rule is.
				view.Triggers.push_back(
					engine::core::FrameTrigger{
						.Name = "pump events",
						.Subject = engine::core::TriggerSubject::Span,
						.Test = engine::core::TriggerTest::Above,
						.Threshold = 2.0f,
					}
				);
				changed = true;
			}

			// Pushed only when something moved. The list is copied on the way
			// in, and copying it every repaint would be a per-frame allocation
			// to say nothing changed.
			if (changed) {
				FrameGraph::SetTriggers(view.Triggers);
			}
		}
		if (spans.empty()) {
			ImGui::Separator();
			ImGui::TextDisabled("nothing recorded yet - the next frame fills this in");
			ImGui::End();
			return;
		}

		ImGui::Separator();

		// --- the flame graph ------------------------------------------------
		//
		// **Laid out by time, not by rank.** A bar chart sorted by cost says
		// what was expensive; a flame graph says what was expensive *and* what
		// it happened inside, which is the question when a frame is slow for a
		// reason nobody wrote down. `StartMilliseconds` and `Depth` are exactly
		// the two axes. Device samples have no CPU start and use the duration
		// lane below.

		{
			ENGINE_PROFILE_CAT("frame graph flame", engine::core::ProfileCategory::Render);
			const auto focus = [&](uint32_t root) {
				view.FocusRoot = root;
				if (root == FrameGraph::NO_PARENT) {
					view.FocusedSpans.clear();
					view.FocusedRows.clear();
					view.FocusedSourceIndices.clear();
					view.FocusedDisplayRows = 0;
					return;
				}
				FocusDiagnosticSpans(graphSpans, root, view.FocusedSpans, view.FocusedSourceIndices);
				view.FocusedDisplayRows = LayoutDiagnosticRows(view.FocusedSpans, view.FocusedRows);
				frame_graph_detail::BuildFlameCache(
					view.FocusedSpans,
					view.FocusedRows,
					view.FocusedSourceIndices,
					spans.size(),
					view.FocusedDisplayRows,
					view.FocusedFlame
				);
			};
			const bool focused = view.FocusRoot != FrameGraph::NO_PARENT;
			const std::vector<DiagnosticSpan> &visibleSpans = focused ? view.FocusedSpans : graphSpans;
			const std::vector<uint32_t> &visibleRows = focused ? view.FocusedRows : view.Rows;
			const float rowHeight =
				std::max(std::floor(engine::ui::Scaled(engine::ui::Size::Row) * 0.72f), 1.0f);
			auto &flame = focused ? view.FocusedFlame : view.Flame;
			const uint32_t cpuRowCount = flame.CpuRows;
			const uint32_t gpuRowCount = flame.GpuRows;
			const float gpuMaximumMilliseconds = flame.GpuMaximumMilliseconds;
			const uint32_t gpuMaximumSamples = flame.GpuMaximumSamples;
			// A focused CPU root spans the whole width, so its children can be read.
			const bool zoomed = focused && !visibleSpans.empty() &&
								visibleSpans.front().Category != ProfileCategory::Gpu &&
								visibleSpans.front().Milliseconds > 0.0001f;
			const float timelineMs =
				zoomed ? visibleSpans.front().Milliseconds : std::max(frameMs, view.TimelineMilliseconds);
			// Bars are fitted into a picture, so what is written about one comes from
			// the reading. Only the synthetic bars have no row there.
			const auto figuresOf = [&](uint32_t source) -> const DiagnosticSpan & {
				return source < spans.size() ? spans[source] : graphSpans[source];
			};
			if (focused && view.FocusRoot < graphSpans.size()) {
				std::string storage;
				const std::string_view label = LabelDiagnosticSpan(graphSpans, view.FocusRoot, storage);
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
				ImGui::Text(
					"focus %.*s  %.3f ms  right-click: up  click it again or empty: all",
					static_cast<int>(label.size()),
					label.data(),
					static_cast<double>(figuresOf(view.FocusRoot).Milliseconds)
				);
				ImGui::PopStyleColor();
			}
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float graphWidth = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
			const float scale = timelineMs > 0.0001f ? graphWidth / timelineMs : 0.0f;
			const float graphHeight = rowHeight * static_cast<float>(cpuRowCount);
			const ImVec2 graphLower(origin.x + graphWidth, origin.y + graphHeight);
			const bool mouseInGraph = ImGui::IsMouseHoveringRect(origin, graphLower);
			const float labelMinimumWidth = engine::ui::Scaled(34.0f);

			ImDrawList *draw = ImGui::GetWindowDrawList();
			const ImVec2 clipMinimum = draw->GetClipRectMin();
			const ImVec2 clipMaximum = draw->GetClipRectMax();
			const auto intersectsWindowClip = [&](const ImVec2 &upper, const ImVec2 &lower) {
				return upper.x < clipMaximum.x && lower.x > clipMinimum.x && upper.y < clipMaximum.y &&
					   lower.y > clipMinimum.y;
			};
			uint32_t hoveredSource = FrameGraph::NO_PARENT;
			uint32_t clickedSource = FrameGraph::NO_PARENT;

			const auto palette = engine::ui::SystemPalette(engine::ui::AccentColour());
			const auto colourOf = [&palette](ProfileCategory category) {
				const auto index = static_cast<size_t>(category);
				return palette[index < palette.size() ? index : 0];
			};
			if (!flame.Geometry[0]) flame.Geometry[0] = std::make_shared<frame_graph_detail::FlameGeometry>();
			auto &cpuGeometry = *flame.Geometry[0];
			const auto drawSpan = [&](size_t index) {
				const DiagnosticSpan &span = visibleSpans[index];
				// Clamped to the graph: a bar drawn past the right edge lands on top of
				// whatever is beside it.
				const float left =
					origin.x +
					std::clamp(span.StartMilliseconds * scale, 0.0f, std::max(graphWidth - 1.0f, 0.0f));
				const float room = std::max(origin.x + graphWidth - left, 1.0f);
				const float width = std::clamp(span.Milliseconds * scale, 1.0f, room);
				const float top = origin.y + static_cast<float>(visibleRows[index]) * rowHeight;

				const ImVec2 upper(left, top);
				const ImVec2 lower(left + width, top + rowHeight);
				if (!intersectsWindowClip(upper, lower)) {
					return;
				}

				const ImU32 colour = span.Name == "unaccounted"	 ? IM_COL32(94, 99, 112, 210)
									 : span.Name == DROPPED_SPAN ? IM_COL32(170, 96, 60, 230)
																 : colourOf(span.Category);
				draw->AddRectFilled(upper, lower, colour);

				if (mouseInGraph && ImGui::IsMouseHoveringRect(upper, lower)) {
					cpuGeometry.Hovered = static_cast<uint32_t>(index);
					draw->AddRect(upper, lower, engine::ui::BrightColour());
				}

				// Only where the label fits. Text clipped mid-word is noise, and a
				// flame graph is read as shape first.
				if (width > labelMinimumWidth) {
					const ImVec4 labelClip(upper.x, upper.y, lower.x, lower.y);
					std::string storage;
					const std::string_view label = LabelDiagnosticSpan(
						graphSpans,
						focused ? view.FocusedSourceIndices[index] : static_cast<uint32_t>(index),
						storage
					);
					draw->AddText(
						nullptr,
						0.0f,
						ImVec2(left + 3.0f, top + 1.0f),
						IM_COL32(16, 18, 22, 235),
						label.data(),
						label.data() + label.size(),
						0.0f,
						&labelClip
					);
				}
			};

			// Accounting is the background of the timeline. Reported worker work is
			// deliberately fitted into the measured wall-time gap that waited for it,
			// so drawing synthetic gaps last would cover the useful worker bars.
			const auto cpuKey = frame_graph_detail::GeometryKey(
				*draw,
				flame.Revision,
				origin,
				graphWidth,
				rowHeight,
				scale,
				labelMinimumWidth,
				mouseInGraph,
				engine::ui::AccentColour(),
				engine::ui::BrightColour()
			);
			frame_graph_detail::PaintGeometry(
				cpuGeometry,
				cpuKey,
				*draw,
				[&] {
					for (const size_t kind :
						 {frame_graph_detail::ACCOUNTING_PASS, frame_graph_detail::CPU_PASS}) {
						auto &pass = flame.Passes[kind];
						frame_graph_detail::PrepareFlameRows(
							pass, origin.y, rowHeight, clipMinimum.y, clipMaximum.y
						);
						for (const uint32_t index : pass.Visible)
							drawSpan(index);
					}
				},
				view.Paused || interval > 0.0f
			);
			if (cpuGeometry.Hovered < visibleSpans.size()) {
				hoveredSource =
					focused ? view.FocusedSourceIndices[cpuGeometry.Hovered] : cpuGeometry.Hovered;
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clickedSource = hoveredSource;
			}

			ImGui::Dummy(ImVec2(graphWidth, graphHeight));
			const bool cpuGraphHovered = ImGui::IsItemHovered();
			const bool cpuGraphRightClick = cpuGraphHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
			const bool cpuGraphLeftClick = cpuGraphHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);

			bool gpuGraphRightClick = false;
			bool gpuGraphLeftClick = false;
			if (gpuRowCount > 0) {
				ImGui::Spacing();
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
				const GpuDurationDisplay maximum = DisplayGpuDuration(gpuMaximumMilliseconds);
				if (view.Mode == DiagnosticAggregation::Average) {
					ImGui::Text(
						"GPU duration scale: longest mean %.*f %s from %u timestamp samples; samples may "
						"arrive late",
						maximum.Precision,
						maximum.Value,
						maximum.Unit,
						gpuMaximumSamples
					);
				} else {
					ImGui::Text(
						"GPU duration scale: longest query %.*f %s; samples may arrive several frames late",
						maximum.Precision,
						maximum.Value,
						maximum.Unit
					);
				}
				ImGui::PopStyleColor();
				const ImVec2 gpuOrigin = ImGui::GetCursorScreenPos();
				const float gpuHeight = rowHeight * static_cast<float>(gpuRowCount);
				const ImVec2 gpuLower(gpuOrigin.x + graphWidth, gpuOrigin.y + gpuHeight);
				const bool mouseInGpuGraph = ImGui::IsMouseHoveringRect(gpuOrigin, gpuLower);
				auto &gpuPass = flame.Passes[frame_graph_detail::GPU_PASS];
				frame_graph_detail::PrepareFlameRows(
					gpuPass, gpuOrigin.y, rowHeight, clipMinimum.y, clipMaximum.y
				);
				if (!flame.Geometry[1])
					flame.Geometry[1] = std::make_shared<frame_graph_detail::FlameGeometry>();
				auto &gpuGeometry = *flame.Geometry[1];
				const auto gpuKey = frame_graph_detail::GeometryKey(
					*draw,
					flame.Revision,
					gpuOrigin,
					graphWidth,
					rowHeight,
					gpuMaximumMilliseconds,
					labelMinimumWidth,
					mouseInGpuGraph,
					engine::ui::AccentColour(),
					engine::ui::BrightColour()
				);
				frame_graph_detail::PaintGeometry(
					gpuGeometry,
					gpuKey,
					*draw,
					[&] {
						for (const uint32_t index : gpuPass.Visible) {
							const DiagnosticSpan &span = visibleSpans[index];
							const float duration = std::max(span.Milliseconds, 0.0f);
							const float width =
								gpuMaximumMilliseconds > 0.0f
									? std::clamp(
										  duration / gpuMaximumMilliseconds * graphWidth, 1.0f, graphWidth
									  )
									: 1.0f;
							const float top =
								gpuOrigin.y + static_cast<float>(visibleRows[index]) * rowHeight;
							const ImVec2 upper(gpuOrigin.x, top);
							const ImVec2 lower(gpuOrigin.x + width, top + rowHeight);
							if (!intersectsWindowClip(upper, lower)) {
								continue;
							}
							draw->AddRectFilled(upper, lower, colourOf(span.Category));
							if (mouseInGpuGraph && ImGui::IsMouseHoveringRect(upper, lower)) {
								gpuGeometry.Hovered = index;
								draw->AddRect(upper, lower, engine::ui::BrightColour());
							}
							if (width > labelMinimumWidth) {
								const ImVec4 labelClip(upper.x, upper.y, lower.x, lower.y);
								draw->AddText(
									nullptr,
									0.0f,
									ImVec2(upper.x + 3.0f, top + 1.0f),
									IM_COL32(16, 18, 22, 235),
									span.Name.data(),
									span.Name.data() + span.Name.size(),
									0.0f,
									&labelClip
								);
							}
						}
					},
					view.Paused || interval > 0.0f
				);
				if (gpuGeometry.Hovered < visibleSpans.size()) {
					hoveredSource =
						focused ? view.FocusedSourceIndices[gpuGeometry.Hovered] : gpuGeometry.Hovered;
					if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clickedSource = hoveredSource;
				}

				ImGui::Dummy(ImVec2(graphWidth, gpuHeight));
				const bool gpuGraphHovered = ImGui::IsItemHovered();
				gpuGraphRightClick = gpuGraphHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
				gpuGraphLeftClick = gpuGraphHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
			}

			if ((cpuGraphRightClick || gpuGraphRightClick) && view.FocusRoot != FrameGraph::NO_PARENT) {
				focus(graphSpans[view.FocusRoot].Parent);
			} else if (clickedSource != FrameGraph::NO_PARENT && clickedSource != view.FocusRoot) {
				// Keep the selected frame stable while its subtree is inspected.
				view.Paused = true;
				view.PausedByRule = false;
				focus(clickedSource);
			} else if ((cpuGraphLeftClick || gpuGraphLeftClick) &&
					   ImGui::GetMouseClickedCount(ImGuiMouseButton_Left) == 1) {
				// Not for the second half of a double click, which would undo what its
				// first half chose before anybody could read it.
				focus(FrameGraph::NO_PARENT);
			}

			const auto describe = [&](uint32_t source) {
				const DiagnosticSpan &span = figuresOf(source);
				std::string storage;
				const std::string_view label = LabelDiagnosticSpan(graphSpans, source, storage);
				ImGui::TextUnformatted(label.data(), label.data() + label.size());
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
				if (span.Category == ProfileCategory::Gpu) {
					const GpuDurationDisplay duration = DisplayGpuDuration(span.Milliseconds);
					if (view.Mode == DiagnosticAggregation::Average) {
						ImGui::Text(
							"%.*f %s mean from %u timestamp samples",
							duration.Precision,
							duration.Value,
							duration.Unit,
							span.Occurrences
						);
					} else {
						ImGui::Text(
							"%.*f %s device duration", duration.Precision, duration.Value, duration.Unit
						);
					}
				} else {
					ImGui::Text(
						"%.3f ms   self %.3f   idle %.3f",
						static_cast<double>(span.Milliseconds),
						static_cast<double>(span.SelfMilliseconds),
						static_cast<double>(span.IdleMilliseconds)
					);
					if (span.DroppedMilliseconds > 0.0f)
						ImGui::Text(
							"%.3f ms of self in spans that were lost",
							static_cast<double>(span.DroppedMilliseconds)
						);
				}
				const std::string_view description =
					gpu ? DescribeDeviceSpan(span.Name)
						: DescribeDiagnosticSpan(span.Name, span.Category, span.Reported);
				ImGui::TextWrapped("%.*s", static_cast<int>(description.size()), description.data());
				if (gpu)
					ImGui::TextWrapped(
						"This is the time on the GPU. The CPU's graph has what recording took."
					);
				else if (span.Category == ProfileCategory::Render && !DescribePass(span.Name).empty())
					ImGui::TextWrapped(
						"This is the time to record it on the CPU. The GPU's graph has what it costs there."
					);
				ImGui::Text(
					"%s owner   %s%s",
					GetProfileOwnerName(span.Owner).data(),
					GetCategoryName(span.Category).data(),
					span.Reported
						? (span.Category == ProfileCategory::Gpu ? "   (reported device duration)"
																 : "   (reported from another thread)")
						: ""
				);
				ImGui::PopStyleColor();
				if (span.Name == "jobs.join.assigned" && source < spans.size()) {
					const std::vector<uint32_t> joined = JoinedWorkerSpans(spans, source);
					if (!joined.empty()) {
						ImGui::Separator();
						ImGui::TextUnformatted("this thread waited for");
						for (const uint32_t index : joined)
							ImGui::Text(
								"%s%s  %.3f ms",
								engine::core::IsWorkerLane(spans[index].Name) ? "" : "    ",
								spans[index].Name.c_str(),
								spans[index].Milliseconds
							);
					}
				}
			};

			// The chosen bar stays described. Zooming in on it moves it from under the
			// pointer, so a tooltip alone is gone a frame after the click.
			if (view.FocusRoot != FrameGraph::NO_PARENT && view.FocusRoot < graphSpans.size()) {
				ImGui::Spacing();
				describe(view.FocusRoot);
			}
			if (hoveredSource != FrameGraph::NO_PARENT && hoveredSource != view.FocusRoot) {
				ImGui::BeginTooltip();
				describe(hoveredSource);
				ImGui::EndTooltip();
			}

			ImGui::Spacing();
		}

		// --- the table ------------------------------------------------------

		constexpr ImGuiTableFlags FLAGS = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
										  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp |
										  ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate |
										  // Or an order saved long ago wins over the default.
										  ImGuiTableFlags_NoSavedSettings;

		{
			ENGINE_PROFILE_CAT("frame graph table", engine::core::ProfileCategory::Render);
			if (ImGui::BeginTable("##spans", 4, FLAGS)) {
				ImGui::TableSetupColumn("span", ImGuiTableColumnFlags_WidthStretch, 0.52f);
				ImGui::TableSetupColumn(
					"busy",
					ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_PreferSortDescending |
						ImGuiTableColumnFlags_DefaultSort,
					0.16f
				);
				ImGui::TableSetupColumn(
					"idle",
					ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_PreferSortDescending,
					0.16f
				);
				ImGui::TableSetupColumn(
					"share",
					ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_PreferSortDescending,
					0.16f
				);
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableHeadersRow();
				ImGuiTableSortSpecs *sortSpecs = ImGui::TableGetSortSpecs();
				const bool sortSpecsDirty = sortSpecs != nullptr && sortSpecs->SpecsDirty;
				if (view.TableOrderDirty || sortSpecsDirty) {
					const frame_graph_table_detail::Sort sort =
						sortSpecs != nullptr && sortSpecs->SpecsCount > 0
							? frame_graph_table_detail::
								  Sort{sortSpecs->Specs[0].ColumnIndex, sortSpecs->Specs[0].SortDirection}
							: frame_graph_table_detail::Sort{};
					const frame_graph_table_detail::Sort *activeSort =
						sortSpecs != nullptr && sortSpecs->SpecsCount > 0 ? &sort : nullptr;
					frame_graph_table_detail::BuildOrder(spans, busyMs, activeSort, view.TableOrder);
					view.TableOrderDirty = false;
					if (sortSpecs != nullptr) {
						sortSpecs->SpecsDirty = false;
					}
				}
				const bool sorted = sortSpecs != nullptr && sortSpecs->SpecsCount > 0;

				ImGuiListClipper clipper;
				clipper.Begin(
					static_cast<int>(view.TableOrder.size()), ImGui::GetTextLineHeightWithSpacing()
				);
				while (clipper.Step()) {
					for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
						const size_t spanIndex = view.TableOrder[static_cast<size_t>(index)];
						const DiagnosticSpan &span = spans[spanIndex];
						ImGui::TableNextRow();

						ImGui::TableSetColumnIndex(0);
						const float indent =
							sorted ? 0.0f : static_cast<float>(span.Depth) * engine::ui::Scaled(10.0f);
						// Zero would mean the style's own indent, not none.
						if (indent > 0.0f) ImGui::Indent(indent);
						std::string storage;
						const std::string_view label = LabelDiagnosticSpan(spans, spanIndex, storage);
						ImGui::TextUnformatted(label.data(), label.data() + label.size());
						if (indent > 0.0f) ImGui::Unindent(indent);

						const bool deviceDuration = span.Category == ProfileCategory::Gpu;
						const float spanBusy = frame_graph_table_detail::BusyMilliseconds(span);
						const float share = frame_graph_table_detail::Share(span, busyMs).value_or(0.0f);

						ImGui::TableSetColumnIndex(1);
						if (deviceDuration) {
							const GpuDurationDisplay duration = DisplayGpuDuration(spanBusy);
							ImGui::Text("%.*f %s", duration.Precision, duration.Value, duration.Unit);
						} else {
							ImGui::Text(millisecondsFormat, static_cast<double>(spanBusy));
						}

						ImGui::TableSetColumnIndex(2);
						ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
						if (span.IdleMilliseconds > 0.0001f) {
							ImGui::Text(millisecondsFormat, static_cast<double>(span.IdleMilliseconds));
						} else {
							ImGui::TextUnformatted("-");
						}
						ImGui::PopStyleColor();

						ImGui::TableSetColumnIndex(3);
						// The expensive rows in the warning colour, so the thing worth
						// looking at is the thing that catches the eye.
						if (deviceDuration) {
							ImGui::TextUnformatted("device");
							if (ImGui::IsItemHovered()) {
								const GpuDurationDisplay duration = DisplayGpuDuration(spanBusy);
								if (view.Mode == DiagnosticAggregation::Average) {
									ImGui::SetTooltip(
										"%.*f %s from %u timestamp sample(s); not a CPU busy-time share",
										duration.Precision,
										duration.Value,
										duration.Unit,
										span.Occurrences
									);
								} else {
									ImGui::SetTooltip(
										"%.*f %s device duration; not a CPU busy-time share",
										duration.Precision,
										duration.Value,
										duration.Unit
									);
								}
							}
						} else if (span.Reported) {
							ImGui::TextUnformatted("-");
							if (ImGui::IsItemHovered()) {
								ImGui::SetTooltip(
									"Producer duration may overlap measured CPU work and other workers; no "
									"exclusive busy share."
								);
							}
						} else if (share >= 25.0f) {
							ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
							ImGui::Text("%.1f%%", static_cast<double>(share));
							ImGui::PopStyleColor();
						} else {
							ImGui::Text("%.1f%%", static_cast<double>(share));
						}
					}
				}

				ImGui::EndTable();
			}
		}

		ImGui::End();
	}

	// --- the heap -------------------------------------------------------------

	namespace {

		// Renders a byte count to three significant figures, signed, so a rate
		// that is giving memory back reads as one.
		std::string FormatBytes(double bytes) {
			const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
			size_t unit = 0;
			while ((bytes >= 1024.0 || bytes <= -1024.0) && unit + 1 < std::size(units)) {
				bytes /= 1024.0;
				unit++;
			}

			char text[64];
			std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.2f %s", bytes, units[unit]);
			return text;
		}
	}

	void Editor::DrawHeap() {
		HeapVisible = false;
		if (!ShowHeap) {
			return;
		}

		if (!BeginPanel("CPU Heap###Heap", &ShowHeap)) {
			ImGui::End();
			return;
		}
		HeapVisible = true;

		ImGui::Checkbox("enabled", &HeapEnabled);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Take a reading once a second while this panel is open.");
		}
		ImGui::SameLine();
		ImGui::Checkbox("precise", &HeapPrecise);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Precise: the allocator tag tree (dev build).\n"
				"Coarse: process resident bytes and each world's ECS storage."
			);
		}
		if (!HeapEnabled) {
			ImGui::TextDisabled("disabled - nothing is recorded");
			ImGui::End();
			return;
		}

		const bool precise = HeapPrecise && engine::core::HeapProfile::IsCompiledIn();
		if (HeapPrecise && !precise) {
			// Said rather than shown as zeroes: a heap panel reporting no bytes
			// is a much more alarming thing than one saying it was left out.
			ImGui::TextDisabled(
				"precise needs the allocator hooks (MONO_HEAP_PROFILE=ON, the dev preset, or the -dev "
				"archive); showing coarse figures"
			);
		}
		if (!precise) {
			const CoarseHeapView &coarse = CoarseHeap;
			ImGui::Text(
				"resident %s   peak %s",
				FormatBytes(static_cast<double>(coarse.ResidentBytes)).c_str(),
				FormatBytes(static_cast<double>(coarse.PeakResidentBytes)).c_str()
			);
			if (coarse.ResidentPlot.size() >= 2) {
				ImGui::PlotLines(
					"##resident",
					coarse.ResidentPlot.data(),
					static_cast<int>(coarse.ResidentPlot.size()),
					0,
					nullptr,
					0.0f,
					FLT_MAX,
					ImVec2(-1.0f, ImGui::GetTextLineHeight() * 6.0f)
				);
				ImGui::TextDisabled("resident MiB, one reading a second");
			} else {
				ImGui::TextDisabled("collecting - the plot needs a second reading");
			}
			if (ImGui::BeginTable(
					"coarse worlds",
					3,
					ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV
				)) {
				ImGui::TableSetupColumn("world", ImGuiTableColumnFlags_WidthStretch, 2.0f);
				ImGui::TableSetupColumn("entities");
				ImGui::TableSetupColumn("ecs storage");
				ImGui::TableHeadersRow();
				for (const CoarseHeapView::World &world : coarse.Worlds) {
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(world.Name.c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%zu", world.Entities);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(FormatBytes(static_cast<double>(world.ResidentBytes)).c_str());
				}
				ImGui::EndTable();
			}
			ImGui::End();
			return;
		}

		// **Refreshed on the sampler's clock, not on the panel's.** `Editor::Run`
		// calls `SampleIfDue` once a frame and it records once a second; this
		// notices the count changing rather than keeping a second timer, so the
		// panel and the readings cannot drift apart.
		HeapView &view = HeapState;
		const std::vector<engine::core::HeapSample> history = engine::core::HeapProfile::History();
		if (!history.empty() && history.back().Seconds != view.LastSampleSeconds) {
			constexpr int64_t TREE_FLOOR = 16 * 1024;
			constexpr int64_t GROWTH_FLOOR = 256 * 1024;
			const int chosen = std::clamp(view.Interval, 0, static_cast<int>(HEAP_INTERVALS.size()) - 1);
			const double presetWindow = HEAP_INTERVALS[static_cast<size_t>(chosen)];
			const double window = view.WindowMilliseconds > 0
									  ? static_cast<double>(view.WindowMilliseconds) / 1000.0
									  : presetWindow;
			const double snapshotWindow = window > 0.0 ? window : std::numeric_limits<double>::epsilon();
			const std::vector<engine::core::HeapHistorySnapshot> snapshots =
				engine::core::HeapProfile::HistorySnapshots(snapshotWindow);
			if (snapshots.empty()) {
				view.LastSampleSeconds = -1.0;
			} else {
				const double newest = snapshots.back().Sample.Seconds;
				engine::core::HeapHistorySnapshot selected;
				if (!SelectHeapHistorySnapshot(snapshots, view.Mode, selected)) {
					view.LastSampleSeconds = -1.0;
				} else {
					std::vector<int64_t> bytes = selected.InclusiveBytes;

					view.Totals = engine::core::HeapProfile::Totals();
					view.Totals.LiveBytes = selected.Sample.LiveBytes;
					view.Totals.LiveBlocks = selected.Sample.LiveBlocks;
					std::vector<int64_t> children(bytes.size());
					for (size_t child = 1; child < bytes.size(); child++) {
						const uint32_t parent =
							engine::core::HeapProfile::Node(static_cast<uint32_t>(child)).Parent;
						if (parent < children.size()) children[parent] += bytes[child];
					}
					view.Rows = engine::core::HeapProfile::TreeRows(0);
					for (engine::core::HeapTreeRow &row : view.Rows) {
						if (row.Node >= bytes.size()) {
							row.InclusiveBytes = row.SelfBytes = 0;
							continue;
						}
						row.InclusiveBytes = bytes[row.Node];
						row.SelfBytes = row.InclusiveBytes - children[row.Node];
					}
					std::erase_if(view.Rows, [treeFloor = TREE_FLOOR](const auto &row) {
						return row.InclusiveBytes < treeFloor;
					});
					if (window > 0.0 && snapshots.size() >= 2) {
						view.Growth = engine::core::HeapProfile::Growth(window, GROWTH_FLOOR);
					} else {
						view.Growth.clear();
					}
					view.HistorySeconds = engine::core::HeapProfile::HistorySeconds();
					view.LastSampleSeconds = newest;

					view.Plot.clear();
					view.Plot.reserve(history.size());
					for (const engine::core::HeapSample &sample : history) {
						view.Plot.push_back(static_cast<float>(sample.LiveBytes) / (1024.0f * 1024.0f));
					}
				}
			}
		}

		const engine::core::HeapTotals &totals = view.Totals;
		const int heapInterval = std::clamp(view.Interval, 0, static_cast<int>(HEAP_INTERVALS.size()) - 1);
		constexpr std::array<const char *, 4> HEAP_MODE_NAMES{"latest", "average", "max", "min"};
		ImGui::SetNextItemWidth(engine::ui::Scaled(92.0f));
		const std::string windowPreview = view.WindowMilliseconds > 0
											  ? std::to_string(view.WindowMilliseconds) + " ms"
											  : HEAP_INTERVAL_NAMES[static_cast<size_t>(heapInterval)];
		if (ImGui::BeginCombo("window", windowPreview.c_str())) {
			for (int index = 0; index < static_cast<int>(HEAP_INTERVALS.size()); index++) {
				if (ImGui::Selectable(
						HEAP_INTERVAL_NAMES[static_cast<size_t>(index)], index == heapInterval
					)) {
					view.Interval = index;
					view.WindowMilliseconds = 0;
					view.LastSampleSeconds = -1.0;
				}
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(100.0f));
		if (ImGui::InputInt("ms", &view.WindowMilliseconds, 100, 1000)) {
			view.WindowMilliseconds = std::max(view.WindowMilliseconds, 0);
			view.LastSampleSeconds = -1.0;
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Exact retained window in milliseconds. Zero uses the selected preset; samples remain one "
				"second apart."
			);
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(92.0f));
		const size_t heapMode = static_cast<size_t>(view.Mode);
		if (ImGui::BeginCombo("mode", HEAP_MODE_NAMES[heapMode])) {
			for (size_t index = 0; index < HEAP_MODE_NAMES.size(); index++) {
				if (ImGui::Selectable(HEAP_MODE_NAMES[index], index == heapMode)) {
					view.Mode = static_cast<DiagnosticAggregation>(index);
					view.LastSampleSeconds = -1.0;
				}
			}
			ImGui::EndCombo();
		}
		ImGui::TextDisabled("samples arrive once a second; a shorter window uses the newest sample");
		ImGui::Text(
			"%s selected live in %" PRId64 " blocks   process peak %s   headers %s",
			FormatBytes(static_cast<double>(totals.LiveBytes)).c_str(),
			totals.LiveBlocks,
			FormatBytes(static_cast<double>(totals.PeakBytes)).c_str(),
			FormatBytes(static_cast<double>(totals.OverheadBytes)).c_str()
		);

		if (totals.DroppedScopes > 0 || totals.ForeignFrees > 0) {
			// A partial tree must not look complete, which is the same position
			// the frame graph takes about dropped spans.
			ImGui::TextColored(
				ImVec4(0.95f, 0.70f, 0.30f, 1.0f),
				"%" PRIu64 " scope(s) dropped, %" PRIu64 " foreign free(s) - the tree is not the whole "
				"picture",
				totals.DroppedScopes,
				totals.ForeignFrees
			);
		}

		// **The graph, and it is the reason this panel is not a table.** A leak
		// is a slope, and a slope is a shape rather than a number: a subsystem
		// that saw-tooths between four and six megabytes and one that climbs
		// steadily through five read identically on any row of figures.
		if (view.Plot.size() >= 2) {
			ImGui::PlotLines(
				"##heaplive",
				view.Plot.data(),
				static_cast<int>(view.Plot.size()),
				0,
				nullptr,
				0.0f,
				FLT_MAX,
				ImVec2(-1.0f, ImGui::GetTextLineHeight() * 6.0f)
			);
			ImGui::Text("live MiB over %.0f s retained history, sampled once a second", view.HistorySeconds);
		} else {
			ImGui::TextDisabled("collecting - the plot needs a second reading");
		}

		ImGui::Separator();

		if (view.Rows.empty()) {
			ImGui::TextDisabled("no tagged allocations - every byte is untagged");
			ImGui::End();
			return;
		}

		// The rate for a node, looked up by index. The growth report is short -
		// the tracked nodes that cleared a byte floor - so a scan beats building
		// a map per repaint.
		const auto rateOf = [&view](uint32_t node) {
			for (const engine::core::HeapGrowth &entry : view.Growth) {
				if (entry.Node == node) {
					return entry.BytesPerSecond;
				}
			}
			return 0.0;
		};

		const auto compareRows =
			[&view, &rateOf](const engine::core::HeapTreeRow &left, const engine::core::HeapTreeRow &right) {
				const auto less = [&view, &rateOf](
									  const engine::core::HeapTreeRow &first,
									  const engine::core::HeapTreeRow &second
								  ) {
					switch (view.Sort) {
					case HeapView::SortColumn::Tag:
						return first.Name < second.Name;
					case HeapView::SortColumn::Live:
						return first.InclusiveBytes < second.InclusiveBytes;
					case HeapView::SortColumn::Self:
						return first.SelfBytes < second.SelfBytes;
					case HeapView::SortColumn::Blocks:
						return first.LiveBlocks < second.LiveBlocks;
					case HeapView::SortColumn::Growth:
						return rateOf(first.Node) < rateOf(second.Node);
					}
					return false;
				};
				return view.SortAscending ? less(left, right) : less(right, left);
			};

		std::vector<engine::core::HeapTreeRow> rows = view.Rows;
		std::stable_sort(rows.begin(), rows.end(), compareRows);

		constexpr ImGuiTableFlags TABLE = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
										  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp |
										  ImGuiTableFlags_Sortable;
		if (ImGui::BeginTable("heaptags", 5, TABLE)) {
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("Tag", ImGuiTableColumnFlags_WidthStretch, 3.0f);
			ImGui::TableSetupColumn("Live", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("Self", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("Blocks (latest)", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("Growth", ImGuiTableColumnFlags_WidthStretch, 1.2f);
			ImGui::TableHeadersRow();
			if (ImGuiTableSortSpecs *sort = ImGui::TableGetSortSpecs(); sort != nullptr && sort->SpecsDirty) {
				const ImGuiTableColumnSortSpecs &spec = sort->Specs[0];
				view.Sort = static_cast<HeapView::SortColumn>(spec.ColumnIndex);
				view.SortAscending = spec.SortDirection == ImGuiSortDirection_Ascending;
				std::stable_sort(rows.begin(), rows.end(), compareRows);
				sort->SpecsDirty = false;
			}

			for (const engine::core::HeapTreeRow &row : rows) {
				ImGui::TableNextRow();

				ImGui::TableNextColumn();
				// Two spaces a level. Past a handful of levels a row is more
				// indent than name, and the path is in the tooltip anyway.
				const uint32_t level = row.Depth > 0 ? row.Depth - 1 : 0;
				const std::string indent(std::min<uint32_t>(level, 6) * 2, ' ');
				ImGui::Text("%s%.*s", indent.c_str(), static_cast<int>(row.Name.size()), row.Name.data());

				ImGui::TableNextColumn();
				ImGui::TextUnformatted(FormatBytes(static_cast<double>(row.InclusiveBytes)).c_str());

				ImGui::TableNextColumn();
				ImGui::TextUnformatted(FormatBytes(static_cast<double>(row.SelfBytes)).c_str());

				ImGui::TableNextColumn();
				ImGui::Text("%" PRId64, row.LiveBlocks);

				ImGui::TableNextColumn();
				const double rate = rateOf(row.Node);
				if (std::abs(rate) < 64.0) {
					// A dash rather than a zero, so the column reads as a list
					// of suspects instead of a wall of zeroes with the answer
					// buried in it.
					ImGui::TextDisabled("-");
				} else {
					const bool bad = rate > 64.0 * 1024.0;
					const bool warn = rate > 4.0 * 1024.0;
					const ImVec4 colour = bad	 ? ImVec4(0.93f, 0.38f, 0.38f, 1.0f)
										  : warn ? ImVec4(0.95f, 0.70f, 0.30f, 1.0f)
												 : ImVec4(0.86f, 0.89f, 0.93f, 1.0f);
					ImGui::TextColored(colour, "%s/s", FormatBytes(rate).c_str());
				}
			}
			ImGui::EndTable();
		}

		ImGui::End();
	}

	void Editor::SampleHeaps() {
		// The allocator's own sampler; a no-op unless its sampling is on.
		const bool graphs = FrameGraphVisible || GpuFrameGraphVisible;
		ENGINE_PROFILE_CAT("memory sample.heap", engine::core::ProfileCategory::Engine);
		if (engine::core::HeapProfile::SampleIfDue() && graphs && !FrameGraphState.Paused) {
			constexpr int64_t TREE_FLOOR = 16 * 1024;
			ReportHeap.Add(
				{engine::core::HeapProfile::Totals(),
				 engine::render::HeapFiguresOf(Renderer.MemoryStatistics()),
				 engine::core::HeapProfile::TreeRows(TREE_FLOOR)}
			);
		}

		constexpr size_t RETAINED = 600;
		const auto keep = [](std::vector<float> &plot) {
			if (plot.size() > RETAINED) plot.erase(plot.begin(), plot.begin() + (plot.size() - RETAINED));
		};
		constexpr float MIB = 1024.0f * 1024.0f;
		const double now = engine::core::Clock::Seconds();

		const bool coarseCpu =
			HeapVisible && HeapEnabled && !(HeapPrecise && engine::core::HeapProfile::IsCompiledIn());
		if (coarseCpu && now >= CoarseHeap.NextSample) {
			CoarseHeap.NextSample = now + 1.0;
			CoarseHeap.ResidentBytes = engine::parallel::ResidentBytes();
			CoarseHeap.PeakResidentBytes = engine::parallel::PeakResidentBytes();
			CoarseHeap.ResidentPlot.push_back(static_cast<float>(CoarseHeap.ResidentBytes) / MIB);
			keep(CoarseHeap.ResidentPlot);
			CoarseHeap.Worlds.clear();
			if (Universe != nullptr) {
				for (const WorldId world : Universe->Worlds()) {
					if (Universe->IsRemote(world)) continue;
					CoarseHeapView::World row;
					row.Name = std::string(Universe->NameOf(world).Text());
					Universe->Enter(world, [&row](engine::ecs::Store &store) {
						row.Entities = store.EntityCount();
						row.ResidentBytes = store.ResidentStorageBytes();
					});
					CoarseHeap.Worlds.push_back(std::move(row));
				}
			}
		}

		GpuHeapView &gpu = GpuHeapState;
		if (GpuHeapVisible && gpu.Enabled && now >= gpu.NextSample) {
			gpu.NextSample = now + 1.0;
			gpu.Totals = Renderer.MemoryStatistics();
			gpu.LivePlot.push_back(static_cast<float>(gpu.Totals.LiveBytes) / MIB);
			gpu.BufferPlot.push_back(static_cast<float>(gpu.Totals.BufferBytes) / MIB);
			gpu.TexturePlot.push_back(static_cast<float>(gpu.Totals.TextureBytes) / MIB);
			keep(gpu.LivePlot);
			keep(gpu.BufferPlot);
			keep(gpu.TexturePlot);
			if (gpu.Precise) {
				gpu.Tags = Renderer.MemoryByTag();
			} else {
				gpu.Tags.clear();
			}
		}
	}

	void Editor::DrawGpuHeap() {
		GpuHeapVisible = false;
		if (!ShowGpuHeap) {
			return;
		}
		if (!BeginPanel("GPU Heap", &ShowGpuHeap)) {
			ImGui::End();
			return;
		}
		GpuHeapVisible = true;
		GpuHeapView &view = GpuHeapState;
		ImGui::Checkbox("enabled", &view.Enabled);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Take a reading once a second while this panel is open.");
		}
		ImGui::SameLine();
		ImGui::Checkbox("precise", &view.Precise);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Precise: live GPU bytes per CPU heap tag open when each resource was made.\n"
				"Coarse: buffer, transfer and texture totals."
			);
		}
		if (!view.Enabled) {
			ImGui::TextDisabled("disabled - nothing is recorded");
			ImGui::End();
			return;
		}

		// Logical payload bytes of the renderer's buffers and textures, not
		// VRAM: driver-private allocations are not portable through SDL.
		const engine::render::GpuMemoryStatistics &totals = view.Totals;
		ImGui::Text(
			"logical %s   peak %s",
			FormatBytes(static_cast<double>(totals.LiveBytes)).c_str(),
			FormatBytes(static_cast<double>(totals.PeakBytes)).c_str()
		);
		if (ImGui::BeginTable(
				"gpu families",
				4,
				ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV
			)) {
			ImGui::TableSetupColumn("family", ImGuiTableColumnFlags_WidthStretch, 1.5f);
			ImGui::TableSetupColumn("live");
			ImGui::TableSetupColumn("bytes");
			ImGui::TableSetupColumn("created");
			ImGui::TableHeadersRow();
			const auto row = [](const char *name, uint64_t live, uint64_t bytes, uint64_t created) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(name);
				ImGui::TableNextColumn();
				ImGui::Text("%" PRIu64, live);
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(FormatBytes(static_cast<double>(bytes)).c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%" PRIu64, created);
			};
			row("buffers", totals.Buffers, totals.BufferBytes, totals.BufferAllocations);
			row("transfers",
				totals.TransferBuffers,
				totals.TransferBufferBytes,
				totals.TransferBufferAllocations);
			row("textures", totals.Textures, totals.TextureBytes, totals.TextureAllocations);
			ImGui::EndTable();
		}
		ImGui::Text(
			"churn %s allocated   %s released",
			FormatBytes(static_cast<double>(totals.AllocatedBytes)).c_str(),
			FormatBytes(static_cast<double>(totals.ReleasedBytes)).c_str()
		);
		const auto plot = [](const char *id, const std::vector<float> &values, const char *label) {
			if (values.size() < 2) return;
			ImGui::PlotLines(
				id,
				values.data(),
				static_cast<int>(values.size()),
				0,
				nullptr,
				0.0f,
				FLT_MAX,
				ImVec2(-1.0f, ImGui::GetTextLineHeight() * 3.0f)
			);
			ImGui::TextDisabled("%s", label);
		};
		if (view.LivePlot.size() < 2) {
			ImGui::TextDisabled("collecting - the plots need a second reading");
		}
		plot("##gpulive", view.LivePlot, "logical live MiB, one reading a second");
		plot("##gpubuffers", view.BufferPlot, "buffer MiB");
		plot("##gputextures", view.TexturePlot, "texture MiB");

		if (view.Precise) {
			ImGui::Separator();
			if (!engine::core::HeapProfile::IsCompiledIn()) {
				ImGui::TextDisabled(
					"tags need the allocator hooks (dev build); every resource is on the root tag"
				);
			}
			if (ImGui::BeginTable(
					"gpu tags",
					3,
					ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY |
						ImGuiTableFlags_BordersInnerV,
					ImVec2(0.0f, ImGui::GetTextLineHeight() * 14.0f)
				)) {
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn("made under", ImGuiTableColumnFlags_WidthStretch, 3.0f);
				ImGui::TableSetupColumn("resources");
				ImGui::TableSetupColumn("bytes");
				ImGui::TableHeadersRow();
				for (const engine::render::GpuMemoryTag &tag : view.Tags) {
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					const std::string path = tag.Tag == engine::core::HeapProfile::ROOT
												 ? std::string("(untagged)")
												 : engine::core::HeapProfile::Path(tag.Tag);
					ImGui::TextUnformatted(path.c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%" PRIu64, tag.Resources);
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(FormatBytes(static_cast<double>(tag.Bytes)).c_str());
				}
				ImGui::EndTable();
			}
		}
		ImGui::End();
	}

	// --- GPU traffic ----------------------------------------------------------

	namespace {
		enum GpuTrafficColumn : ImGuiID {
			TRAFFIC_SOURCE,
			TRAFFIC_UP,
			TRAFFIC_DOWN,
			TRAFFIC_TRANSFERS,
			TRAFFIC_WAITS,
			TRAFFIC_WAIT_MILLISECONDS,
			TRAFFIC_STREAK,
			TRAFFIC_LONGEST,
			TRAFFIC_ACTIVE,
			TRAFFIC_TOTAL,
		};

		// The figure a column sorts by. Per-frame columns read the newest
		// closed frame.
		double GpuTrafficKey(const engine::core::GpuTrafficSource &source, ImGuiID column) {
			switch (column) {
			case TRAFFIC_UP:
				return static_cast<double>(source.Last.UploadBytes);
			case TRAFFIC_DOWN:
				return static_cast<double>(source.Last.DownloadBytes);
			case TRAFFIC_TRANSFERS:
				return static_cast<double>(source.Last.Uploads + source.Last.Downloads);
			case TRAFFIC_WAITS:
				return static_cast<double>(source.Last.Waits);
			case TRAFFIC_WAIT_MILLISECONDS:
				return static_cast<double>(source.Last.WaitMicroseconds);
			case TRAFFIC_STREAK:
				return static_cast<double>(source.Streak);
			case TRAFFIC_LONGEST:
				return static_cast<double>(source.LongestStreak);
			case TRAFFIC_ACTIVE:
				return static_cast<double>(source.ActiveFrames);
			case TRAFFIC_TOTAL:
				return static_cast<double>(source.Total.UploadBytes + source.Total.DownloadBytes);
			default:
				return 0.0;
			}
		}

		// Up bars above a centre line, down bars below it, both on one scale,
		// and a tick along the top of every frame in which the CPU waited on
		// the device. Newest frame on the right.
		void DrawGpuTrafficGraph(const std::vector<engine::core::GpuTrafficFrame> &frames) {
			const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
			const float height = engine::ui::Scaled(96.0f);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			ImGui::InvisibleButton("##gpu traffic graph", ImVec2(width, height));
			const bool hovered = ImGui::IsItemHovered();

			const float barWidth =
				std::max(width / static_cast<float>(engine::core::GpuTraffic::HISTORY), 1.0f);
			const size_t shown = std::min(frames.size(), static_cast<size_t>(width / barWidth));
			const size_t first = frames.size() - shown;
			uint64_t peak = 1;
			for (size_t index = first; index < frames.size(); index++) {
				peak = std::max({peak, frames[index].UploadBytes, frames[index].DownloadBytes});
			}

			ImDrawList *draw = ImGui::GetWindowDrawList();
			const float tick = engine::ui::Scaled(3.0f);
			const float middle = origin.y + tick + (height - tick) * 0.5f;
			const float half = (height - tick) * 0.5f;
			const ImU32 up = engine::ui::AccentColour();
			const ImU32 down = engine::ui::WarningColour();
			const ImU32 wait = engine::ui::ErrorColour();
			draw->AddLine(
				ImVec2(origin.x, middle), ImVec2(origin.x + width, middle), engine::ui::MutedColour()
			);
			const float right = origin.x + width;
			size_t hoveredIndex = SIZE_MAX;
			for (size_t index = first; index < frames.size(); index++) {
				const engine::core::GpuTrafficFrame &frame = frames[index];
				const float left = right - static_cast<float>(frames.size() - index) * barWidth;
				const float upHeight =
					half * static_cast<float>(frame.UploadBytes) / static_cast<float>(peak);
				const float downHeight =
					half * static_cast<float>(frame.DownloadBytes) / static_cast<float>(peak);
				if (frame.UploadBytes > 0) {
					draw->AddRectFilled(
						ImVec2(left, middle - std::max(upHeight, 1.0f)), ImVec2(left + barWidth, middle), up
					);
				}
				if (frame.DownloadBytes > 0) {
					draw->AddRectFilled(
						ImVec2(left, middle),
						ImVec2(left + barWidth, middle + std::max(downHeight, 1.0f)),
						down
					);
				}
				if (frame.Waits > 0) {
					draw->AddRectFilled(
						ImVec2(left, origin.y), ImVec2(left + barWidth, origin.y + tick), wait
					);
				}
				const float mouse = ImGui::GetIO().MousePos.x;
				if (hovered && mouse >= left && mouse < left + barWidth) hoveredIndex = index;
			}
			if (hoveredIndex != SIZE_MAX) {
				const engine::core::GpuTrafficFrame &frame = frames[hoveredIndex];
				ImGui::SetTooltip(
					"%zu frames ago\nup %s in %u\ndown %s in %u\nwaits %u, %.2f ms",
					frames.size() - 1 - hoveredIndex,
					FormatBytes(static_cast<double>(frame.UploadBytes)).c_str(),
					frame.Uploads,
					FormatBytes(static_cast<double>(frame.DownloadBytes)).c_str(),
					frame.Downloads,
					frame.Waits,
					static_cast<double>(frame.WaitMicroseconds) / 1000.0
				);
			}
			ImGui::TextDisabled(
				"peak %s/frame   up above, down below, red tick: CPU waited on the GPU",
				FormatBytes(static_cast<double>(peak)).c_str()
			);
		}
	}

	void Editor::DrawGpuTraffic() {
		GpuTrafficVisible = false;
		if (!ShowGpuTraffic) {
			return;
		}
		if (!BeginPanel("GPU Traffic", &ShowGpuTraffic)) {
			ImGui::End();
			return;
		}
		GpuTrafficVisible = true;

		engine::core::GpuTrafficSample &sample = State->GpuTraffic;
		ImGui::Checkbox("pause", &GpuTrafficPaused);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Hold what is shown. Recording carries on.");
		}
		ImGui::SameLine();
		if (ImGui::Button("reset")) {
			engine::core::GpuTraffic::Reset();
		}
		if (!GpuTrafficPaused) {
			engine::core::GpuTraffic::Read(sample);
		}
		if (sample.Frames.empty()) {
			ImGui::TextDisabled("collecting - no frame has closed yet");
			ImGui::End();
			return;
		}

		const engine::core::GpuTrafficFrame &last = sample.Frames.back();
		engine::core::GpuTrafficFrame window;
		for (const engine::core::GpuTrafficFrame &frame : sample.Frames) {
			window.UploadBytes += frame.UploadBytes;
			window.DownloadBytes += frame.DownloadBytes;
			window.Waits += frame.Waits;
		}
		const double frames = static_cast<double>(sample.Frames.size());
		ImGui::SameLine();
		ImGui::Text(
			"last up %s in %u, down %s in %u, waits %u (%.2f ms)",
			FormatBytes(static_cast<double>(last.UploadBytes)).c_str(),
			last.Uploads,
			FormatBytes(static_cast<double>(last.DownloadBytes)).c_str(),
			last.Downloads,
			last.Waits,
			static_cast<double>(last.WaitMicroseconds) / 1000.0
		);
		ImGui::TextDisabled(
			"mean over %zu frames: up %s, down %s, waits %.2f",
			sample.Frames.size(),
			FormatBytes(static_cast<double>(window.UploadBytes) / frames).c_str(),
			FormatBytes(static_cast<double>(window.DownloadBytes) / frames).c_str(),
			static_cast<double>(window.Waits) / frames
		);
		DrawGpuTrafficGraph(sample.Frames);

		const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
									  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Sortable |
									  ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
		if (!ImGui::BeginTable("gpu traffic sources", 10, flags, ImVec2(0.0f, 0.0f))) {
			ImGui::End();
			return;
		}
		ImGui::TableSetupScrollFreeze(1, 1);
		ImGui::TableSetupColumn("source", ImGuiTableColumnFlags_WidthStretch, 3.0f, TRAFFIC_SOURCE);
		ImGui::TableSetupColumn("up", 0, 1.0f, TRAFFIC_UP);
		ImGui::TableSetupColumn("down", 0, 1.0f, TRAFFIC_DOWN);
		ImGui::TableSetupColumn("copies", 0, 0.7f, TRAFFIC_TRANSFERS);
		ImGui::TableSetupColumn("waits", 0, 0.6f, TRAFFIC_WAITS);
		ImGui::TableSetupColumn("wait ms", 0, 0.8f, TRAFFIC_WAIT_MILLISECONDS);
		ImGui::TableSetupColumn(
			"streak",
			ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending,
			0.7f,
			TRAFFIC_STREAK
		);
		ImGui::TableSetupColumn("longest", 0, 0.7f, TRAFFIC_LONGEST);
		ImGui::TableSetupColumn("active", 0, 0.7f, TRAFFIC_ACTIVE);
		ImGui::TableSetupColumn("total", 0, 1.0f, TRAFFIC_TOTAL);
		ImGui::TableHeadersRow();

		// Sorted on every draw rather than when the specs change: the figures
		// move every frame, and a stale order is a wrong order.
		std::vector<engine::core::GpuTrafficSource> &rows = sample.Sources;
		if (const ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsCount > 0) {
			const ImGuiTableColumnSortSpecs &spec = specs->Specs[0];
			const bool ascending = spec.SortDirection == ImGuiSortDirection_Ascending;
			std::stable_sort(rows.begin(), rows.end(), [&](const auto &a, const auto &b) {
				if (spec.ColumnUserID == TRAFFIC_SOURCE) return ascending ? a.Name < b.Name : b.Name < a.Name;
				const double left = GpuTrafficKey(a, spec.ColumnUserID);
				const double right = GpuTrafficKey(b, spec.ColumnUserID);
				return ascending ? left < right : right < left;
			});
		}

		const ImVec4 everyFrame = ImGui::ColorConvertU32ToFloat4(engine::ui::WarningColour());
		const ImVec4 stalled = ImGui::ColorConvertU32ToFloat4(engine::ui::ErrorColour());
		const double closed = static_cast<double>(std::max<uint64_t>(sample.ClosedFrames, 1));
		for (const engine::core::GpuTrafficSource &source : rows) {
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			// A source that has moved data on every frame since the reset is
			// the "always copying" case this panel exists to find.
			const bool always = sample.ClosedFrames >= 2 && source.Streak >= sample.ClosedFrames;
			if (always) {
				ImGui::TextColored(
					everyFrame, "%.*s", static_cast<int>(source.Name.size()), source.Name.data()
				);
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("Moved data on every frame since the reset.");
			} else {
				ImGui::TextUnformatted(source.Name.data(), source.Name.data() + source.Name.size());
			}
			ImGui::TableNextColumn();
			if (source.Last.UploadBytes > 0)
				ImGui::TextUnformatted(FormatBytes(static_cast<double>(source.Last.UploadBytes)).c_str());
			ImGui::TableNextColumn();
			if (source.Last.DownloadBytes > 0)
				ImGui::TextUnformatted(FormatBytes(static_cast<double>(source.Last.DownloadBytes)).c_str());
			ImGui::TableNextColumn();
			if (source.Last.Uploads + source.Last.Downloads > 0)
				ImGui::Text("%u", source.Last.Uploads + source.Last.Downloads);
			ImGui::TableNextColumn();
			if (source.Last.Waits > 0) ImGui::TextColored(stalled, "%u", source.Last.Waits);
			ImGui::TableNextColumn();
			if (source.Last.Waits > 0)
				ImGui::TextColored(
					stalled, "%.2f", static_cast<double>(source.Last.WaitMicroseconds) / 1000.0
				);
			ImGui::TableNextColumn();
			ImGui::Text("%u", source.Streak);
			ImGui::TableNextColumn();
			ImGui::Text("%u", source.LongestStreak);
			ImGui::TableNextColumn();
			ImGui::Text("%.0f%%", 100.0 * static_cast<double>(source.ActiveFrames) / closed);
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(
				FormatBytes(static_cast<double>(source.Total.UploadBytes + source.Total.DownloadBytes))
					.c_str()
			);
		}
		ImGui::EndTable();
		ImGui::End();
	}
}
