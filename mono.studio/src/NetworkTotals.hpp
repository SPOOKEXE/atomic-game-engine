#pragma once

// What the Network panel adds up: a stage's cost over many ticks, what the play
// clients' links carry, and the content no source had.
//
// @tier client

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <studio/Diagnostics.hpp>
#include <studio/Editor.hpp>
#include <vector>

namespace engine::replication {
	class LinkHistory;
}

namespace studio {
	// One stage of the network work, wherever in the captured frames it ran.
	struct StageRow {
		std::string Name;
		// The row it runs inside, or `core::FrameGraph::NO_PARENT`.
		uint32_t Parent = 0;
		uint32_t Depth = 0;
		// Time of a worker, told to the stage above it and not measured inside it.
		bool Reported = false;

		// The newest frame. Zero when the stage did not run in it.
		//@{
		float FrameMilliseconds = 0.0f;
		float FrameSelfMilliseconds = 0.0f;
		float FrameIdleMilliseconds = 0.0f;
		//@}

		// Every frame since `StageTotals::Clear`.
		//@{
		uint64_t Runs = 0;
		double TotalMilliseconds = 0.0;
		//@}

		// The mean of one run. What replication does runs once a tick.
		double MillisecondsPerRun() const {
			return Runs == 0 ? 0.0 : TotalMilliseconds / static_cast<double>(Runs);
		}
	};

	// Adds captured frames up by stage. Two spans are one stage when they have the
	// same name inside the same stage.
	class StageTotals {
	  public:
		// Span names can carry a world's name, so there is no end to them.
		static constexpr size_t MAXIMUM_ROWS = 1024;

		// Takes in one frame. Parents come before their children.
		void Observe(std::span<const DiagnosticSpan> spans, float frameMilliseconds);
		void Clear();

		// Every stage, each before those inside it.
		std::vector<const StageRow *> Rows() const;

		uint64_t Frames() const {
			return Observed;
		}
		// How long those frames took together.
		double Seconds() const {
			return Milliseconds / 1000.0;
		}

	  private:
		std::vector<StageRow> Held;
		// The rows inside each row and those inside none, in the order they came.
		std::vector<std::vector<uint32_t>> Inside;
		std::vector<uint32_t> Outermost;
		uint64_t Observed = 0;
		double Milliseconds = 0.0;
	};

	// What the links of a play carried over the last second, added up. `Down` is
	// what the clients got. The window is zero while no link has one yet.
	NetworkRates PlayTraffic(std::span<const engine::replication::LinkHistory *const> links);

	// Content that was asked for and that no source had.
	struct MissingContent {
		static constexpr size_t LISTED = 64;

		uint64_t Count = 0;
		// The first `LISTED` of them.
		std::vector<std::string> Names;

		void Note(std::string_view name);
	};
}
