#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>

#include <algorithm>

namespace engine::render {

	RenderHookScope::RenderHookScope(Renderer &renderer, core::HookConsumer consumer)
		: Target(renderer), Consumer(consumer), Before(RenderHooks(renderer).AskedBy(consumer)) {
		AskRenderHooks(Target, Consumer, Before | core::HookMask(core::HookFamily::Render));
	}

	RenderHookScope::~RenderHookScope() {
		AskRenderHooks(Target, Consumer, Before);
	}

	RenderCounterReader::RenderCounterReader(Renderer &renderer)
		: Scope(renderer), Last(LatestRenderRecord(renderer)) {}

	void RenderCounterReader::Update() {
		for (const RenderStageRecord &record : RenderStageRecords(Scope.Owner(), Last)) {
			Last = record.Source.Sequence;
			if (record.Source.Frame != LastFrame) {
				if (LastFrame != 0 && record.Source.Frame > LastFrame + 1)
					Missed += record.Source.Frame - LastFrame - 1;
				LastFrame = record.Source.Frame;
				// A level nobody reports is nothing left, not the value before.
				for (size_t index = 0; index < RENDER_COUNTER_COUNT; index++)
					if (IsLevel(static_cast<RenderCounter>(index))) Totals[index] = 0;
			}
			for (size_t index = 0; index < RENDER_COUNTER_COUNT; index++)
				Totals[index] += record.Count(static_cast<RenderCounter>(index)).value_or(0);
			if (record.Boundary != RenderBoundary::Frame) continue;
			Total += record.Work;
			Seen++;
		}
	}

	uint64_t RenderCounterReader::operator[](RenderCounter counter) {
		Update();
		return Totals[static_cast<size_t>(counter)];
	}

	const RenderWork &RenderCounterReader::Work() {
		Update();
		return Total;
	}

	uint64_t RenderCounterReader::Frames() {
		Update();
		return Seen;
	}

	void RenderCounterReader::Reset() {
		Last = LatestRenderRecord(Scope.Owner());
		LastFrame = 0;
		Seen = 0;
		Missed = 0;
		Totals = {};
		Total = {};
	}

	RenderPassTimes::RenderPassTimes(Renderer &renderer, core::HookConsumer consumer)
		: Scope(renderer, consumer), Last(LatestRenderRecord(renderer)) {}

	bool RenderPassTimes::Update() {
		bool timed = false;
		// A frame before the one held is dropped, so a late result cannot mix two
		// frames' times.
		const auto add =
			[](const RenderNodeRecord &record, double milliseconds, uint64_t &held, auto &times) {
				if (record.Source.Frame < held) return false;
				const bool newer = record.Source.Frame > held;
				if (newer) {
					held = record.Source.Frame;
					times.clear();
				}
				times[record.Name.Id()] += milliseconds;
				return newer;
			};
		for (const RenderNodeRecord &record : RenderNodeRecords(Scope.Owner(), Last)) {
			Last = record.Source.Sequence;
			if (record.Boundary == RenderBoundary::Pass)
				add(record, record.CpuMilliseconds, CpuFrame, CpuTimes);
			else if (record.Boundary == RenderBoundary::PassGpu)
				timed = add(record, record.GpuMilliseconds, GpuFrame, GpuTimes) || timed;
		}
		return timed;
	}

	namespace {
		double TimeOf(const std::unordered_map<uint32_t, double> &times, core::Name pass) {
			const auto found = times.find(pass.Id());
			return found == times.end() ? 0.0 : found->second;
		}
	}

	double RenderPassTimes::Cpu(core::Name pass) const {
		return TimeOf(CpuTimes, pass);
	}

	double RenderPassTimes::Gpu(core::Name pass) const {
		return TimeOf(GpuTimes, pass);
	}
}
