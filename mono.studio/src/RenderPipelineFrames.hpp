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
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace studio {

	// Keeps the renderer's `render` records on while any panel that joined still
	// reads. Panels close in any order, and a hook scope each would only nest.
	class RenderPipelineRecording {
	  public:
		explicit RenderPipelineRecording(engine::render::Renderer &renderer) : Renderer(renderer) {}

		// Turns the records on, until the last holder lets go.
		std::shared_ptr<engine::render::RenderHookScope> Join();

	  private:
		engine::render::Renderer &Renderer;
		std::weak_ptr<engine::render::RenderHookScope> Held;
	};

	// The nodes the last frame of one pipeline ran, and their times.
	class RenderPipelineFrames {
	  public:
		explicit RenderPipelineFrames(engine::render::Renderer &renderer)
			: Renderer(renderer), Own(renderer), Recording(Own) {}
		// Reads beside other panels, all with the same `recording`.
		RenderPipelineFrames(engine::render::Renderer &renderer, RenderPipelineRecording &recording)
			: Renderer(renderer), Own(renderer), Recording(recording) {}

		RenderPipelineFrames(const RenderPipelineFrames &) = delete;
		RenderPipelineFrames &operator=(const RenderPipelineFrames &) = delete;

		// One viewport panel out of `Panels`, whose slots come first. Two panels may
		// draw one pipeline, in a frame each. Slots past the panels belong to mirrors
		// and portals and are read with any of them.
		struct PanelView {
			size_t Slot = 0;
			size_t Panels = 0;

			bool operator==(const PanelView &) const = default;
		};

		// Reads the frames drawn since the last call. A visible panel calls this
		// before it draws. Changing `pipeline` or `view` forgets the frame held.
		//
		// @param view The viewport whose frames count, or nothing for all of them.
		void Read(engine::core::Name pipeline, std::optional<PanelView> view = {});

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
		// Whether a record is of the pipeline and the viewport read.
		bool Reads(const engine::render::RenderRecordSource &source) const;

		engine::render::Renderer &Renderer;
		RenderPipelineRecording Own;
		RenderPipelineRecording &Recording;
		std::shared_ptr<engine::render::RenderHookScope> Scope;
		engine::core::Name Pipeline;
		std::optional<PanelView> View;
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
