#pragma once

// Builds the `render` hook family's records on the renderer's owning thread.
//
// `FrameBatch` opens a frame and its views, `ViewRecording` reports nodes and
// passes, and `Count` (RenderCounters.hpp) reports stage work into the frame
// that is open. While the family is off no frame opens, and each boundary pays
// the `Recording` test.

#include "pipeline/RenderCounters.hpp"

#include <engine/core/HookRing.hpp>
#include <engine/graph/RenderGraph.hpp>

#include <SDL3/SDL_gpu.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::render {

	struct View;

	class PipelineRecorder {
	  public:
		// A frame's worth of nodes and passes is about a hundred records a view.
		static constexpr size_t NODE_CAPACITY = 4096;
		static constexpr size_t STAGE_CAPACITY = 1024;
		static constexpr size_t RELEASE_CAPACITY = 1024;
		// Worlds with their own rings. The least recently drawn one gives way.
		static constexpr size_t MAX_WORLDS = 16;

		// What the renderer holds for one world after a frame.
		struct WorldLevels {
			uint64_t World = 0;
			uint64_t WeatherGenerations = 0;
			uint64_t UnsettledWeatherGenerations = 0;
		};

		// What `EndFrame` is told about the frame that finished.
		struct FrameEnd {
			RenderOutcome Outcome = RenderOutcome::Skipped;
			uint32_t FramesInFlight = 0;
			uint32_t FrameLimit = 0;
			uint64_t WeatherOwners = 0;
			std::span<const WorldLevels> Worlds{};
		};

		void Ask(core::HookConsumer consumer, core::HookMask families);
		// Takes over from the recorder of a renderer that shut down: who reads it,
		// what it still holds and where its sequence stopped.
		void Continue(PipelineRecorder &ended);
		const core::HookSwitch &Families() const {
			return Switch;
		}

		// Whether a frame is being recorded.
		bool Recording() const {
			return Open;
		}

		// Opens a frame when the family is on and some view is drawn.
		void BeginFrame(SDL_GPUDevice *device, std::span<const View> views);
		// Appends the frame's records and closes it. Harmless when none is open.
		void EndFrame(const FrameEnd &end);

		// Opens the view whose commands `result` counts.
		void BeginView(const View &view, core::Name pipeline, const FrameResult &result);
		// Closes the scene plan, the part of a view before it records commands.
		void EndScenePlan(uint32_t visible, uint32_t culled);
		// Brackets stage work that runs outside a graph node.
		//@{
		void BeginStage();
		void EndStage(RenderBoundary boundary);
		//@}
		void EndView();

		void BeginNode(core::Name name, core::Name kind);
		// Adds time the open node spent before the graph reached it.
		void AddNodeTime(double milliseconds);
		void EndNode(bool accepted);

		void BeginPass(core::Name name);
		void EndPass();

		// Where work recorded now belongs, for a device time that arrives later.
		std::optional<RenderRecordSource> Source() const;
		// Appends one completed pass timing, if the family is still on.
		void AddGpuPass(const RenderRecordSource &source, core::Name name, double milliseconds);

		void AddRelease(RenderRelease release, uint64_t token, bool applied);

		std::vector<RenderNodeRecord> Nodes(uint64_t after) const;
		std::vector<RenderStageRecord> Stages(uint64_t after) const;
		std::vector<RenderReleaseRecord> Releases(uint64_t after) const;
		uint64_t Latest() const {
			return Sequence;
		}
		uint64_t Overwritten() const;

		// The counts of the open frame, or null. `CountScope` installs them.
		RenderCounts *Counts() {
			return Open ? &Counted : nullptr;
		}

	  private:
		// A point in the frame that later work is measured from.
		struct Mark {
			double Milliseconds = 0.0;
			RenderWork Work;
		};
		struct Stage {
			bool Ran = false;
			double Begin = 0.0;
			double Milliseconds = 0.0;
			RenderWork Work;
		};
		struct Drawn {
			uint64_t World = 0;
			core::Name Name;
			core::Name Pipeline;
			RenderWork Work{};
			uint32_t Visible = 0;
			uint32_t Culled = 0;
		};
		struct WorldRecords {
			uint64_t World = 0;
			uint64_t LastFrame = 0;
			core::HookRing<RenderNodeRecord, NODE_CAPACITY> Nodes{};
			core::HookRing<RenderStageRecord, STAGE_CAPACITY> Stages{};
		};

		Mark Now() const;
		static RenderWork Between(const RenderWork &from, const RenderWork &to);
		WorldRecords &RecordsOf(uint64_t world);
		void Append(RenderNodeRecord record);
		void Append(RenderStageRecord record);
		void AddToStage(RenderBoundary boundary, const Mark &from, const Mark &to, double extra);

		core::HookSwitch Switch;
		std::vector<WorldRecords> Worlds;
		core::HookRing<RenderReleaseRecord, RELEASE_CAPACITY> ImageReleases;
		uint64_t Sequence = 0;
		// Frames opened. The renderer's own frame number repeats after a failed batch
		// and starts again with a new device.
		uint64_t Frames = 0;
		// Records that left with an evicted world.
		uint64_t Evicted = 0;

		bool Open = false;
		SDL_GPUDevice *Device = nullptr;
		const FrameResult *Result = nullptr;
		std::chrono::steady_clock::time_point Started;
		RenderCounts Counted;
		// Counts no view record carries: work outside a view, and the frame's own.
		RenderCounts Outside;
		std::vector<Drawn> Draws;
		std::array<Stage, RENDER_BOUNDARY_COUNT> StageWork;
		RenderRecordSource Current;
		size_t CurrentWorld = 0;
		Mark FrameStart;
		Mark ViewStart;
		Mark StageStart;
		Mark NodeStart;
		Mark PassStart;
		core::Name NodeName;
		core::Name NodeKind;
		double NodeEarlier = 0.0;
		core::Name PassName;
		uint32_t PlanVisible = 0;
		uint32_t PlanCulled = 0;
	};

	// Reports every node `Inner` runs to a recorder.
	class RecordingNodeRunner final : public graph::NodeRunner {
	  public:
		RecordingNodeRunner(graph::NodeRunner &inner, PipelineRecorder &recorder)
			: Inner(inner), Recorder(recorder) {}

		bool Run(const graph::RunContext &context) override {
			Recorder.BeginNode(context.Name, context.Kind);
			const bool accepted = Inner.Run(context);
			Recorder.EndNode(accepted);
			return accepted;
		}

	  private:
		graph::NodeRunner &Inner;
		PipelineRecorder &Recorder;
	};
}
