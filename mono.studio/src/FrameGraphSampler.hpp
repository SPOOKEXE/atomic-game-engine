#pragma once

#include <engine/core/FrameGraph.hpp>
#include <engine/core/FrameWindow.hpp>

#include <mutex>
#include <optional>
#include <studio/Diagnostics.hpp>

namespace studio {
	// Gathers finished frames into the readings the frame-graph panel shows.
	//
	// `Add` runs on whichever thread finishes a frame: the frame graph's own when
	// background analysis is on, so the copying, averaging and layout cost the
	// application's frame nothing. Everything else is for the panel's thread,
	// which holds the lock only to swap a finished reading in.
	class FrameGraphSampler {
	  public:
		struct Controls {
			// Frames are ignored while false.
			bool Active = false;
			// Seconds between readings, or zero for every frame.
			double Interval = 0.0;
			DiagnosticAggregation Mode = DiagnosticAggregation::Latest;
			engine::core::ProfileOwner OwnerFilter = engine::core::ProfileOwner::All;
			engine::core::ProfileDomain DomainFilter = engine::core::ProfileDomain::All;
			uint32_t HiddenCategories = 0;
			bool Precise = true;
		};

		void Configure(const Controls &controls);

		// Drops the window so far and any reading not yet taken. With `publish`
		// the next frame is shown at once, and otherwise after a whole interval.
		void Restart(bool publish);

		void Add(const engine::core::AnalysedFrame &frame);

		// Swaps the newest reading into `shown`, which keeps its filters if they
		// changed since the reading was built; then `dirty` is set and it has to be
		// built again. `fired` is set for a frame a rule stopped the graph on, after
		// which frames are ignored until `Restart`.
		//
		// @return Whether there was one.
		bool Take(FrameGraphDisplay &shown, bool &dirty, std::optional<engine::core::FrameTriggerHit> &fired);

		// Fills `shown` with one statistic of the last ten frames, which are kept
		// while sampling is paused. `BuildFrameGraphDisplay` has to follow.
		//
		// @return Whether there was a frame.
		bool ReadRecent(engine::core::FrameStatistic statistic, FrameGraphDisplay &shown);

		// A copy of those frames, for a report.
		engine::core::FrameWindow CopyRecent();

		// Seconds between readings of the last ten frames, at the least. Merging
		// them for every frame would put the analysis behind on a big tree.
		static constexpr double RECENT_INTERVAL = 0.05;

	  private:
		void Publish(std::optional<engine::core::FrameTriggerHit> fired);
		static void Copy(const engine::core::AnalysedFrame &frame, FrameGraphDisplay &into);

		std::mutex Guard;
		// Under `Guard`.
		//@{
		Controls Wanted;
		uint64_t Generation = 0;
		bool PublishNext = true;
		bool Ready = false;
		std::optional<engine::core::FrameTriggerHit> Fired;
		FrameGraphDisplay Published;
		//@}

		std::mutex RecentGuard;
		// Under `RecentGuard`, which is not held while waiting for `Guard`.
		engine::core::FrameWindow Recent;

		// Touched only by the thread calling `Add`.
		//@{
		Controls Used;
		uint64_t Window = 0;
		bool Due = true;
		bool Stopped = false;
		double Started = 0.0;
		uint32_t Frames = 0;
		FrameGraphDisplay Building;
		//@}
	};
}
