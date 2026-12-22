#pragma once

// Readers over the `render` hook family, for a consumer that wants totals rather
// than records: tests and benchmarks that check how much a stage did, and panels
// that show the latest time of each pass.
//
//     RenderCounterReader work(renderer);
//     ...render some frames...
//     CHECK(work[RenderCounter::WeatherFieldDispatches] == 1);
//
// Each one keeps the family on while it lives, and reads what was recorded since
// it was made. The records are bounded, so read at least once every few dozen
// frames; `MissedFrames` says when that was too late.
//
// @tier L12 · client

#include <engine/core/Hooks.hpp>
#include <engine/core/Name.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>

#include <array>
#include <cstdint>
#include <unordered_map>

namespace engine::render {

	class Renderer;

	// Keeps the `render` family on for one consumer while it lives. Scopes of one
	// consumer nest, and the last one puts back what the consumer asked before.
	class RenderHookScope {
	  public:
		explicit RenderHookScope(Renderer &renderer, core::HookConsumer consumer = core::HookConsumer::Host);
		~RenderHookScope();
		RenderHookScope(const RenderHookScope &) = delete;
		RenderHookScope &operator=(const RenderHookScope &) = delete;

		// The renderer whose family this keeps on.
		Renderer &Owner() const {
			return Target;
		}

	  private:
		Renderer &Target;
		core::HookConsumer Consumer;
		core::HookMask Before;
	};

	// How much work each stage did since a point in time.
	class RenderCounterReader {
	  public:
		explicit RenderCounterReader(Renderer &renderer);

		// The total of a counter since this reader was made or `Reset`. A level
		// (`IsLevel`) is not a sum: it is what the last frame left.
		uint64_t operator[](RenderCounter counter);

		// Reads what is new. The other members do this first; a long loop that reads
		// its totals at the end calls it each frame.
		void Update();

		// Work recorded by the frames read so far.
		const RenderWork &Work();

		// How many `Render` calls recorded commands or tried to.
		uint64_t Frames();

		// Starts again from zero, from the next record.
		void Reset();

		// Frames whose records were replaced before this reader saw them.
		uint64_t MissedFrames() const {
			return Missed;
		}

	  private:
		RenderHookScope Scope;
		uint64_t Last = 0;
		uint64_t LastFrame = 0;
		uint64_t Seen = 0;
		uint64_t Missed = 0;
		std::array<uint64_t, RENDER_COUNTER_COUNT> Totals{};
		RenderWork Total;
	};

	// The latest CPU and device time of each pass, summed over the views of a
	// frame, in milliseconds and keyed by `Name::Id`.
	class RenderPassTimes {
	  public:
		explicit RenderPassTimes(Renderer &renderer, core::HookConsumer consumer = core::HookConsumer::Host);

		// Reads what is new.
		//
		// @return Whether the device times of a newer frame arrived, so a caller
		//   can take each timed frame once.
		bool Update();

		// From the last frame whose commands were recorded, and the last one whose
		// timestamps completed. The second lags, and stays empty on a device that
		// cannot time.
		//@{
		const std::unordered_map<uint32_t, double> &Cpu() const {
			return CpuTimes;
		}
		const std::unordered_map<uint32_t, double> &Gpu() const {
			return GpuTimes;
		}
		//@}

		// One pass's time, or zero when that frame did not run or time it.
		//@{
		double Cpu(core::Name pass) const;
		double Gpu(core::Name pass) const;
		//@}

	  private:
		RenderHookScope Scope;
		uint64_t Last = 0;
		uint64_t CpuFrame = 0;
		uint64_t GpuFrame = 0;
		std::unordered_map<uint32_t, double> CpuTimes;
		std::unordered_map<uint32_t, double> GpuTimes;
	};
}
