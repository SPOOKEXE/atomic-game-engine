#include <studio/RenderPipelineFrames.hpp>
#include <utility>

namespace studio {

	namespace render = engine::render;

	void RenderPipelineFrames::Read(engine::core::Name pipeline) {
		WasRead = true;
		if (pipeline != Pipeline) {
			Forget();
			Pipeline = pipeline;
		}
		if (!Scope) {
			Scope.emplace(Renderer, engine::core::HookConsumer::Panel);
			Last = render::LatestRenderRecord(Renderer);
		}
		Add(render::RenderNodeRecords(Renderer, Last));
	}

	void RenderPipelineFrames::EndPanels() {
		if (std::exchange(WasRead, false) || !Scope) return;
		Scope.reset();
		Forget();
	}

	void RenderPipelineFrames::Add(std::span<const render::RenderNodeRecord> records) {
		for (const render::RenderNodeRecord &record : records) {
			Last = record.Source.Sequence;
			if (record.Source.Pipeline != Pipeline) continue;
			const uint64_t frame = record.Source.Frame;
			if (record.Boundary == render::RenderBoundary::Node) {
				if (frame != std::exchange(NodeFrame, frame)) Ran.clear();
				Ran.push_back(record);
			} else if (record.Boundary == render::RenderBoundary::PassGpu && frame >= GpuFrame) {
				if (frame != std::exchange(GpuFrame, frame)) Gpu.clear();
				Gpu[record.Name.Id()] += record.GpuMilliseconds;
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
		NodeFrame = 0;
		GpuFrame = 0;
	}
}
