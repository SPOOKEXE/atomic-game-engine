#include "RenderPipelineFrames.hpp"

#include <algorithm>
#include <charconv>
#include <string_view>
#include <utility>

namespace studio {

	namespace render = engine::render;

	std::shared_ptr<render::RenderHookScope> RenderPipelineRecording::Join() {
		std::shared_ptr<render::RenderHookScope> scope = Held.lock();
		if (scope == nullptr) {
			scope = std::make_shared<render::RenderHookScope>(Renderer, engine::core::HookConsumer::Panel);
			Held = scope;
		}
		return scope;
	}

	bool RenderPipelineFrames::Reads(const render::RenderRecordSource &source) const {
		if (source.Pipeline != Pipeline) return false;
		return !View || source.ViewSlot == View->Slot || source.ViewSlot >= View->Panels;
	}

	void RenderPipelineFrames::Read(engine::core::Name pipeline, std::optional<PanelView> view) {
		WasRead = true;
		if (pipeline != Pipeline || view != View) {
			Forget();
			Pipeline = pipeline;
			View = view;
		}
		if (!Scope) {
			Scope = Recording.Join();
			LastStage = Last = render::LatestRenderRecord(Renderer);
		}
		Add(render::RenderNodeRecords(Renderer, Last));
		Add(render::RenderStageRecords(Renderer, LastStage));
	}

	void RenderPipelineFrames::EndPanels() {
		if (std::exchange(WasRead, false) || !Scope) return;
		Scope.reset();
		Forget();
	}

	void RenderPipelineFrames::Add(std::span<const render::RenderNodeRecord> records) {
		for (const render::RenderNodeRecord &record : records) {
			Last = record.Source.Sequence;
			if (!Reads(record.Source)) continue;
			const uint64_t frame = record.Source.Frame;
			if (record.Boundary == render::RenderBoundary::Node) {
				if (frame != std::exchange(NodeFrame, frame)) Ran.clear();
				Ran.push_back(record);
			} else if (record.Boundary == render::RenderBoundary::PassGpu && frame >= GpuFrame) {
				if (frame != std::exchange(GpuFrame, frame)) {
					Gpu.clear();
					for (CaptureDepth &depth : Depths)
						depth.Gpu = 0.0;
				}
				Gpu[record.Name.Id()] += record.GpuMilliseconds;
				TimeDepth(record);
			}
		}
	}

	// A capture node times what lies deeper than its first level under names of
	// their own. They stay part of the node's time.
	void RenderPipelineFrames::TimeDepth(const render::RenderNodeRecord &record) {
		const std::string_view name = record.Name.Text();
		const size_t join = name.rfind(render::CAPTURE_DEPTH_PASS);
		if (join == std::string_view::npos) return;
		const std::string_view digits = name.substr(join + render::CAPTURE_DEPTH_PASS.size());
		size_t level = 0;
		if (std::from_chars(digits.data(), digits.data() + digits.size(), level).ec != std::errc{}) return;
		Gpu[engine::core::Name(name.substr(0, join)).Id()] += record.GpuMilliseconds;
		if (level >= 1 && level <= Depths.size()) Depths[level - 1].Gpu += record.GpuMilliseconds;
	}

	RenderPipelineFrames::CaptureDepths RenderPipelineFrames::Captures(engine::core::Name node) const {
		CaptureDepths depths = Depths;
		const auto whole = Gpu.find(node.Id());
		if (whole == Gpu.end()) return depths;
		depths.front().Gpu = whole->second;
		for (size_t level = 1; level < depths.size(); level++)
			depths.front().Gpu -= depths[level].Gpu;
		depths.front().Gpu = std::max(depths.front().Gpu, 0.0);
		return depths;
	}

	void RenderPipelineFrames::Add(std::span<const render::RenderStageRecord> records) {
		for (const render::RenderStageRecord &record : records) {
			LastStage = record.Source.Sequence;
			if (!Reads(record.Source) || record.Boundary != render::RenderBoundary::SurfaceCapture) continue;
			if (record.Source.Frame != std::exchange(CaptureFrame, record.Source.Frame))
				for (CaptureDepth &depth : Depths)
					depth.Views = depth.Pixels = 0;
			for (size_t level = 0; level < Depths.size(); level++) {
				const auto count = [&](render::RenderCounter first) {
					return record
						.Count(static_cast<render::RenderCounter>(static_cast<size_t>(first) + level))
						.value_or(0);
				};
				Depths[level].Views += count(render::RenderCounter::SurfaceCapturesDepth1);
				Depths[level].Pixels += count(render::RenderCounter::SurfacePixelsDepth1);
			}
		}
	}

	void RenderPipelineFrames::Time(engine::graph::PipelineProfile &profile) const {
		for (engine::graph::ProfilePass &pass : profile.Passes)
			Time(pass);
	}

	void RenderPipelineFrames::Time(engine::graph::ProfilePass &pass) const {
		auto found = Gpu.find(pass.Name.Id());
		if (found == Gpu.end()) found = Gpu.find(pass.Kind.Id());
		if (found != Gpu.end()) pass.Elapsed = found->second * 1000.0;
		for (const render::RenderNodeRecord &node : Ran)
			if (node.Name == pass.Name) pass.Wall += node.CpuMilliseconds * 1000.0;
	}

	void RenderPipelineFrames::Forget() {
		Ran.clear();
		Gpu.clear();
		Depths = {};
		CaptureFrame = 0;
		NodeFrame = 0;
		GpuFrame = 0;
	}
}
