#include "pipeline/PipelineRecorder.hpp"

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/render/View.hpp>

#include <algorithm>
#include <utility>

namespace engine::render {

	namespace {
		struct KindStage {
			core::Name Kind;
			RenderBoundary Boundary;
		};

		// The stage a node kind's time and commands belong to. A kind that is not
		// here has only its own node record.
		std::optional<RenderBoundary> StageOf(core::Name kind) {
			static const std::array KINDS{
				KindStage{core::Name("shadow"), RenderBoundary::Shadow},
				KindStage{core::Name("local-shadows"), RenderBoundary::Shadow},
				KindStage{core::Name("mirror-capture"), RenderBoundary::SurfaceCapture},
				KindStage{core::Name("surface-capture"), RenderBoundary::SurfaceCapture},
				KindStage{core::Name("mirror-overlay"), RenderBoundary::SurfaceCapture},
				KindStage{core::Name("wormholes"), RenderBoundary::Wormholes},
				KindStage{core::Name("water-simulate"), RenderBoundary::Water},
				KindStage{core::Name("water-surface"), RenderBoundary::Water},
				KindStage{core::Name("water-underwater"), RenderBoundary::Water},
				KindStage{core::Name("weather-residency"), RenderBoundary::Weather},
				KindStage{core::Name("weather-field"), RenderBoundary::Weather},
				KindStage{core::Name("weather-summary"), RenderBoundary::Weather},
				KindStage{core::Name("weather-integrate"), RenderBoundary::Weather},
				KindStage{core::Name("weather-history"), RenderBoundary::Weather},
				KindStage{core::Name("weather-reconstruct"), RenderBoundary::Weather},
				KindStage{core::Name("clouds-compute"), RenderBoundary::Weather},
				KindStage{core::Name("rain-exposure"), RenderBoundary::Weather},
				KindStage{core::Name("surface-wetness"), RenderBoundary::Weather},
				KindStage{core::Name("weather-shadow-map"), RenderBoundary::WeatherShadow},
				KindStage{core::Name("capture"), RenderBoundary::Capture},
				KindStage{core::Name("viewer"), RenderBoundary::Capture},
			};
			for (const KindStage &entry : KINDS)
				if (entry.Kind == kind) return entry.Boundary;
			return std::nullopt;
		}

		constexpr size_t SlotOf(RenderBoundary boundary) {
			return static_cast<size_t>(boundary);
		}

		// The boundaries that get a record of their own when a stage did work.
		constexpr std::array STAGES{
			RenderBoundary::ScenePlan,
			RenderBoundary::Shadow,
			RenderBoundary::SurfaceCapture,
			RenderBoundary::Wormholes,
			RenderBoundary::Water,
			RenderBoundary::Weather,
			RenderBoundary::WeatherShadow,
			RenderBoundary::WeatherSimulation,
			RenderBoundary::Particles,
			RenderBoundary::Composite,
			RenderBoundary::Capture,
		};

		// The newest records of a ring, after a sequence the reader already has.
		template <class Ring, class Record, class SequenceOf>
		void CopyNewer(const Ring &ring, uint64_t after, SequenceOf sequence, std::vector<Record> &out) {
			size_t first = ring.Size();
			while (first > 0 && sequence(ring.At(first - 1)) > after)
				--first;
			for (size_t index = first; index < ring.Size(); index++)
				out.push_back(ring.At(index));
		}
	}

	void PipelineRecorder::Ask(core::HookConsumer consumer, core::HookMask families) {
		Switch.Ask(consumer, families);
		if (Switch.Has(core::HookFamily::Render)) return;
		Open = false;
		Worlds = {};
		ImageReleases.Clear();
		Evicted = 0;
	}

	void PipelineRecorder::Continue(PipelineRecorder &ended) {
		for (size_t index = 0; index < core::HOOK_CONSUMER_COUNT; index++) {
			const auto consumer = static_cast<core::HookConsumer>(index);
			Switch.Ask(consumer, ended.Switch.AskedBy(consumer));
		}
		Worlds = std::move(ended.Worlds);
		ImageReleases = std::move(ended.ImageReleases);
		Sequence = ended.Sequence;
		Frames = ended.Frames;
		Evicted = ended.Evicted;
	}

	PipelineRecorder::Mark PipelineRecorder::Now() const {
		Mark mark;
		if (Result != nullptr) {
			mark.Work.DrawCalls = Result->DrawCalls;
			mark.Work.Dispatches = Result->ComputeDispatches;
			mark.Work.Triangles = Result->Triangles;
		}
		mark.Work.UploadedBytes = Counted.UploadedBytes;
		mark.Work.DownloadedBytes = Counted.DownloadedBytes;
		const GpuMemoryStatistics memory = gpu::MemoryStatistics(Device);
		mark.Work.AllocatedBytes = memory.AllocatedBytes;
		mark.Work.ReleasedBytes = memory.ReleasedBytes;
		mark.Milliseconds =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Started).count();
		return mark;
	}

	RenderWork PipelineRecorder::Between(const RenderWork &from, const RenderWork &to) {
		return {
			.DrawCalls = to.DrawCalls - from.DrawCalls,
			.Dispatches = to.Dispatches - from.Dispatches,
			.Triangles = to.Triangles - from.Triangles,
			.UploadedBytes = to.UploadedBytes - from.UploadedBytes,
			.DownloadedBytes = to.DownloadedBytes - from.DownloadedBytes,
			.AllocatedBytes = to.AllocatedBytes - from.AllocatedBytes,
			.ReleasedBytes = to.ReleasedBytes - from.ReleasedBytes,
		};
	}

	PipelineRecorder::WorldRecords &PipelineRecorder::RecordsOf(uint64_t world) {
		for (WorldRecords &records : Worlds)
			if (records.World == world) return records;
		if (Worlds.size() < MAX_WORLDS) return Worlds.emplace_back(WorldRecords{.World = world});
		WorldRecords &oldest = *std::min_element(
			Worlds.begin(), Worlds.end(), [](const WorldRecords &left, const WorldRecords &right) {
				return left.LastFrame < right.LastFrame;
			}
		);
		Evicted += oldest.Nodes.Overwritten() + oldest.Nodes.Size() + oldest.Stages.Overwritten() +
				   oldest.Stages.Size();
		oldest = WorldRecords{.World = world};
		return oldest;
	}

	void PipelineRecorder::Append(RenderNodeRecord record) {
		record.Source.Sequence = ++Sequence;
		RecordsOf(record.Source.World).Nodes.Append(std::move(record));
	}

	void PipelineRecorder::Append(RenderStageRecord record) {
		record.Source.Sequence = ++Sequence;
		RecordsOf(record.Source.World).Stages.Append(std::move(record));
	}

	void PipelineRecorder::BeginFrame(SDL_GPUDevice *device, std::span<const View> views) {
		Open = Switch.Has(core::HookFamily::Render) && !views.empty();
		if (!Open) return;
		Frames++;
		Device = device;
		Result = nullptr;
		Started = std::chrono::steady_clock::now();
		Counted = {};
		Outside = {};
		Draws.clear();
		for (const View &view : views) {
			const bool seen = std::any_of(Draws.begin(), Draws.end(), [&](const Drawn &drawn) {
				return drawn.World == view.World;
			});
			if (seen) continue;
			Draws.push_back({.World = view.World, .Name = view.WorldName, .Pipeline = view.Pipeline});
			RecordsOf(view.World).LastFrame = Frames;
		}
		Current = {.Frame = Frames, .World = Draws.front().World, .WorldName = Draws.front().Name};
		CurrentWorld = 0;
		FrameStart = Now();
	}

	void PipelineRecorder::BeginView(const View &view, core::Name pipeline, const FrameResult &result) {
		if (!Open) return;
		// Counts left since the last view belong to the frame, not to this view.
		for (size_t index = 0; index < RENDER_COUNTER_COUNT; index++)
			Outside.Values[index] += std::exchange(Counted.Values[index], 0);
		Result = &result;
		Current.World = view.World;
		Current.WorldName = view.WorldName;
		Current.ViewSlot = view.Slot;
		Current.Pipeline = pipeline;
		CurrentWorld = static_cast<size_t>(
			std::find_if(
				Draws.begin(), Draws.end(), [&](const Drawn &drawn) { return drawn.World == view.World; }
			) -
			Draws.begin()
		);
		StageWork.fill({});
		PlanVisible = 0;
		PlanCulled = 0;
		NodeName = {};
		PassName = {};
		ViewStart = Now();
		StageStart = ViewStart;
	}

	void
	PipelineRecorder::AddToStage(RenderBoundary boundary, const Mark &from, const Mark &to, double extra) {
		Stage &stage = StageWork[SlotOf(boundary)];
		if (!stage.Ran) stage.Begin = from.Milliseconds;
		stage.Ran = true;
		stage.Milliseconds += to.Milliseconds - from.Milliseconds + extra;
		stage.Work += Between(from.Work, to.Work);
	}

	void PipelineRecorder::BeginStage() {
		if (Open) StageStart = Now();
	}

	void PipelineRecorder::EndStage(RenderBoundary boundary) {
		if (Open) AddToStage(boundary, StageStart, Now(), 0.0);
	}

	void PipelineRecorder::EndScenePlan(uint32_t visible, uint32_t culled) {
		if (!Open) return;
		PlanVisible = visible;
		PlanCulled = culled;
		EndStage(RenderBoundary::ScenePlan);
	}

	void PipelineRecorder::EndView() {
		if (!Open || Result == nullptr) return;
		const Mark end = Now();
		const RenderWork work = Between(ViewStart.Work, end.Work);

		for (const RenderBoundary boundary : STAGES) {
			const Stage &stage = StageWork[SlotOf(boundary)];
			RenderStageRecord record{
				.Boundary = boundary, .Available = {RenderField::View}, .Source = Current
			};
			const bool counted = CopyCounts(Counted, record, false);
			if (!stage.Ran && !counted) continue;
			if (stage.Ran) {
				record.Available.Set(RenderField::CpuTime);
				record.Available.Set(RenderField::Work);
				record.BeginMilliseconds = stage.Begin;
				record.CpuMilliseconds = stage.Milliseconds;
				record.Work = stage.Work;
			}
			if (boundary == RenderBoundary::ScenePlan) {
				record.Available.Set(RenderField::Instances);
				record.Visible = PlanVisible;
				record.Culled = PlanCulled;
			}
			Append(std::move(record));
		}
		for (size_t index = 0; index < RENDER_COUNTER_COUNT; index++) {
			const uint64_t value = std::exchange(Counted.Values[index], 0);
			if (BoundaryOf(static_cast<RenderCounter>(index)) == RenderBoundary::Frame)
				Outside.Values[index] += value;
		}

		const bool planned = StageWork[SlotOf(RenderBoundary::ScenePlan)].Ran;
		RenderStageRecord record{
			.Boundary = RenderBoundary::View,
			.Available = {RenderField::View, RenderField::CpuTime, RenderField::Work},
			.Source = Current,
			.BeginMilliseconds = ViewStart.Milliseconds,
			.CpuMilliseconds = end.Milliseconds - ViewStart.Milliseconds,
			.Work = work,
			.Visible = PlanVisible,
			.Culled = PlanCulled,
		};
		if (planned) record.Available.Set(RenderField::Instances);
		Append(std::move(record));

		Drawn &drawn = Draws[CurrentWorld];
		drawn.Work += work;
		drawn.Visible += PlanVisible;
		drawn.Culled += PlanCulled;
		Result = nullptr;
	}

	void PipelineRecorder::EndFrame(const FrameEnd &end) {
		if (!Open) return;
		EndView();
		const Mark last = Now();
		for (size_t index = 0; index < RENDER_COUNTER_COUNT; index++)
			Outside.Values[index] += std::exchange(Counted.Values[index], 0);

		// Transfers and allocations between views belong to no world. They go on
		// the first one, so the frame records of a call add up to the call.
		RenderWork between = Between(FrameStart.Work, last.Work);
		for (const Drawn &drawn : Draws) {
			between.UploadedBytes -= drawn.Work.UploadedBytes;
			between.DownloadedBytes -= drawn.Work.DownloadedBytes;
			between.AllocatedBytes -= drawn.Work.AllocatedBytes;
			between.ReleasedBytes -= drawn.Work.ReleasedBytes;
		}
		const GpuMemoryStatistics memory = gpu::MemoryStatistics(Device);

		for (size_t index = 0; index < Draws.size(); index++) {
			Drawn &drawn = Draws[index];
			const bool first = index == 0;
			const RenderRecordSource source{
				.Frame = Current.Frame,
				.World = drawn.World,
				.WorldName = drawn.Name,
				.Pipeline = drawn.Pipeline,
			};

			RenderCounts counts = first ? Outside : RenderCounts{};
			const auto set = [&](RenderCounter counter, uint64_t value) {
				counts.Values[static_cast<size_t>(counter)] = value;
			};
			if (first) set(RenderCounter::WeatherStatefulPhysicalOwners, end.WeatherOwners);
			for (const WorldLevels &levels : end.Worlds) {
				if (levels.World != drawn.World) continue;
				set(RenderCounter::WeatherGenerations, levels.WeatherGenerations);
				set(RenderCounter::WeatherUnsettledGenerations, levels.UnsettledWeatherGenerations);
			}
			for (const RenderBoundary boundary : STAGES) {
				RenderStageRecord record{.Boundary = boundary, .Source = source};
				if (CopyCounts(counts, record, true)) Append(std::move(record));
			}

			RenderStageRecord record{
				.Boundary = RenderBoundary::Frame,
				.Available =
					{RenderField::CpuTime,
					 RenderField::Work,
					 RenderField::Instances,
					 RenderField::Memory,
					 RenderField::Flight,
					 RenderField::Outcome},
				.Outcome = end.Outcome,
				.Source = source,
				.CpuMilliseconds = last.Milliseconds,
				.Work = drawn.Work,
				.Visible = drawn.Visible,
				.Culled = drawn.Culled,
				.FramesInFlight = end.FramesInFlight,
				.FrameLimit = end.FrameLimit,
				.LiveBytes = memory.LiveBytes,
				.PeakBytes = memory.PeakBytes,
			};
			if (first) {
				between.DrawCalls = between.Dispatches = 0;
				between.Triangles = 0;
				record.Work += between;
				(void)CopyCounts(counts, record, true);
			}
			Append(std::move(record));
		}
		Open = false;
		Device = nullptr;
	}

	void PipelineRecorder::BeginNode(core::Name name, core::Name kind) {
		if (!Open) return;
		NodeName = name;
		NodeKind = kind;
		NodeEarlier = 0.0;
		NodeStart = Now();
	}

	void PipelineRecorder::AddNodeTime(double milliseconds) {
		NodeEarlier += milliseconds;
	}

	void PipelineRecorder::EndNode(bool accepted) {
		if (!Open || !NodeName.IsValid()) return;
		const Mark end = Now();
		Append(
			RenderNodeRecord{
				.Boundary = RenderBoundary::Node,
				.Available = {RenderField::View, RenderField::CpuTime, RenderField::Work},
				.Accepted = accepted,
				.Source = Current,
				.Name = NodeName,
				.BeginMilliseconds = NodeStart.Milliseconds,
				.CpuMilliseconds = end.Milliseconds - NodeStart.Milliseconds + NodeEarlier,
				.Work = Between(NodeStart.Work, end.Work),
			}
		);
		if (const std::optional<RenderBoundary> stage = StageOf(NodeKind))
			AddToStage(*stage, NodeStart, end, NodeEarlier);
		NodeName = {};
	}

	void PipelineRecorder::BeginPass(core::Name name) {
		if (!Open) return;
		PassName = name;
		PassStart = Now();
	}

	void PipelineRecorder::EndPass() {
		if (!Open || !PassName.IsValid()) return;
		const Mark end = Now();
		Append(
			RenderNodeRecord{
				.Boundary = RenderBoundary::Pass,
				.Available = {RenderField::View, RenderField::CpuTime, RenderField::Work},
				.Source = Current,
				.Name = PassName,
				.BeginMilliseconds = PassStart.Milliseconds,
				.CpuMilliseconds = end.Milliseconds - PassStart.Milliseconds,
				.Work = Between(PassStart.Work, end.Work),
			}
		);
		PassName = {};
	}

	std::optional<RenderRecordSource> PipelineRecorder::Source() const {
		if (!Open) return std::nullopt;
		return Current;
	}

	void
	PipelineRecorder::AddGpuPass(const RenderRecordSource &source, core::Name name, double milliseconds) {
		if (!Switch.Has(core::HookFamily::Render)) return;
		Append(
			RenderNodeRecord{
				.Boundary = RenderBoundary::PassGpu,
				.Available = {RenderField::View, RenderField::GpuTime},
				.Source = source,
				.Name = name,
				.GpuMilliseconds = milliseconds,
			}
		);
	}

	void PipelineRecorder::AddRelease(RenderRelease release, uint64_t token, bool applied) {
		if (!Switch.Has(core::HookFamily::Render)) return;
		ImageReleases.Append(
			{.Sequence = ++Sequence, .Release = release, .Token = token, .Applied = applied}
		);
	}

	std::vector<RenderNodeRecord> PipelineRecorder::Nodes(uint64_t after) const {
		const auto sequence = [](const RenderNodeRecord &record) { return record.Source.Sequence; };
		std::vector<RenderNodeRecord> records;
		for (const WorldRecords &world : Worlds)
			CopyNewer(world.Nodes, after, sequence, records);
		if (Worlds.size() > 1) std::ranges::sort(records, {}, sequence);
		return records;
	}

	std::vector<RenderStageRecord> PipelineRecorder::Stages(uint64_t after) const {
		const auto sequence = [](const RenderStageRecord &record) { return record.Source.Sequence; };
		std::vector<RenderStageRecord> records;
		for (const WorldRecords &world : Worlds)
			CopyNewer(world.Stages, after, sequence, records);
		if (Worlds.size() > 1) std::ranges::sort(records, {}, sequence);
		return records;
	}

	std::vector<RenderReleaseRecord> PipelineRecorder::Releases(uint64_t after) const {
		std::vector<RenderReleaseRecord> records;
		CopyNewer(
			ImageReleases, after, [](const RenderReleaseRecord &record) { return record.Sequence; }, records
		);
		return records;
	}

	uint64_t PipelineRecorder::Overwritten() const {
		uint64_t lost = Evicted + ImageReleases.Overwritten();
		for (const WorldRecords &world : Worlds)
			lost += world.Nodes.Overwritten() + world.Stages.Overwritten();
		return lost;
	}

	std::string_view Describe(RenderRelease release) {
		switch (release) {
		case RenderRelease::CancelResourceImage:
			return "cancel-resource-image";
		case RenderRelease::DropPortalImage:
			return "drop-portal-image";
		case RenderRelease::ReplacePortalImage:
			return "replace-portal-image";
		case RenderRelease::ReleasePortalImport:
			return "release-portal-import";
		case RenderRelease::DropCaptureTree:
			return "drop-capture-tree";
		case RenderRelease::ReleaseCaptureTreeLease:
			return "release-capture-tree-lease";
		}
		return {};
	}

	void AskRenderHooks(Renderer &renderer, core::HookConsumer consumer, core::HookMask families) {
		RendererAccess::RequireOwningThread(renderer, "AskRenderHooks");
		RendererAccess::State(renderer)->Recorder.Ask(consumer, families);
	}

	const core::HookSwitch &RenderHooks(const Renderer &renderer) {
		return RendererAccess::State(renderer)->Recorder.Families();
	}

	std::vector<RenderNodeRecord> RenderNodeRecords(const Renderer &renderer, uint64_t after) {
		RendererAccess::RequireOwningThread(renderer, "RenderNodeRecords");
		return RendererAccess::State(renderer)->Recorder.Nodes(after);
	}

	std::vector<RenderStageRecord> RenderStageRecords(const Renderer &renderer, uint64_t after) {
		RendererAccess::RequireOwningThread(renderer, "RenderStageRecords");
		return RendererAccess::State(renderer)->Recorder.Stages(after);
	}

	std::vector<RenderReleaseRecord> RenderReleaseRecords(const Renderer &renderer, uint64_t after) {
		RendererAccess::RequireOwningThread(renderer, "RenderReleaseRecords");
		return RendererAccess::State(renderer)->Recorder.Releases(after);
	}

	uint64_t LatestRenderRecord(const Renderer &renderer) {
		return RendererAccess::State(renderer)->Recorder.Latest();
	}

	uint64_t OverwrittenRenderRecords(const Renderer &renderer) {
		return RendererAccess::State(renderer)->Recorder.Overwritten();
	}
}
