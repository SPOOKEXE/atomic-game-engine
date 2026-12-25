#pragma once

// What the render pipeline panels know about the frames a renderer drew: the
// nodes the last frame of one pipeline ran, and how long each one took.
//
// The numbers come from the renderer's `render` hook records. The family is on
// only while a panel reads, so a closed or hidden panel costs nothing.
//
// @tier L13 · client

#include <engine/core/Name.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace studio {

	// The nodes the last frame of one pipeline ran, and their times.
	class RenderPipelineFrames {
	  public:
		explicit RenderPipelineFrames(engine::render::Renderer &renderer) : Renderer(renderer) {}

		// Reads the frames drawn since the last call. A visible panel calls this
		// before it draws. Changing `pipeline` forgets the frame held.
		void Read(engine::core::Name pipeline);

		// Ends a pass over the panels. The records stop when none of them read.
		void EndPanels();

		// Takes records in order, oldest first. `Read` is the usual caller.
		void Add(std::span<const engine::render::RenderNodeRecord> records);

		// The nodes of the last frame, in execution order. A node that runs for
		// each view is here once per view.
		std::span<const engine::render::RenderNodeRecord> Nodes() const {
			return Ran;
		}

		// Fills each pass's `Elapsed` from the device time of its name or kind, and
		// `Wall` from its node's CPU time. A pass nothing timed keeps zero.
		void Time(engine::graph::PipelineProfile &profile) const;
		void Time(engine::graph::ProfilePass &pass) const;

		// The mirror captures of the last frame that drew any, by how many mirrors
		// they were seen through, over every view of the pipeline.
		struct CaptureDepth {
			uint64_t Views = 0;
			uint64_t Pixels = 0;
			// Device milliseconds, or zero until the frame is timed.
			double Gpu = 0.0;
		};
		using CaptureDepths = std::array<CaptureDepth, engine::render::MAX_PORTAL_DEPTH>;
		//
		// @param node The capture node, whose own time is what the deeper ones leave.
		CaptureDepths Captures(engine::core::Name node) const;
		// Takes stage records in order, oldest first, as `Add` does node records.
		void Add(std::span<const engine::render::RenderStageRecord> records);

	  private:
		void Forget();
		void TimeDepth(const engine::render::RenderNodeRecord &record);

		engine::render::Renderer &Renderer;
		std::optional<engine::render::RenderHookScope> Scope;
		engine::core::Name Pipeline;
		uint64_t Last = 0;
		uint64_t NodeFrame = 0;
		uint64_t GpuFrame = 0;
		bool WasRead = false;
		std::vector<engine::render::RenderNodeRecord> Ran;
		// Device milliseconds by pass name.
		std::unordered_map<uint32_t, double> Gpu;
		CaptureDepths Depths{};
		uint64_t LastStage = 0;
		uint64_t CaptureFrame = 0;
	};
}
