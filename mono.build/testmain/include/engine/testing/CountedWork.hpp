#pragma once
// What one step of a test updated, by the marks of `core::DeltaProfile`.
//
// A test of work that must not happen asks for the mark of that work: run the step
// twice, and the second time nothing moved, so the mark is absent or found nothing new.
//
//     const auto still = engine::testing::CountWork([&] { Tick(store); });
//     CHECK(still["physics.broadphase.still.grid"].Hits == 0);

#include <engine/core/DeltaProfile.hpp>

#include <map>
#include <string>
#include <utility>

namespace engine::testing {
	// The marks of one step. A mark that was not hit reads as zeroes.
	struct CountedWork {
		std::map<std::string, core::DeltaCount, std::less<>> Marks;

		core::DeltaCount operator[](std::string_view name) const {
			const auto found = Marks.find(name);
			return found == Marks.end() ? core::DeltaCount{} : found->second;
		}
	};

	// Runs `step` with the profiler on and returns what it marked. Turns the profiler off
	// again, and drops what an earlier step left behind.
	template <class Step> CountedWork CountWork(Step &&step) {
		core::DeltaProfile::Reset();
		core::DeltaProfile::SetEnabled(true);
		std::forward<Step>(step)();
		core::DeltaProfile::EndFrame();
		core::DeltaSample sample;
		core::DeltaProfile::Read(sample);
		core::DeltaProfile::SetEnabled(false);
		CountedWork work;
		for (const core::DeltaSource &source : sample.Sources)
			if (source.Shown.Hits != 0) work.Marks.emplace(source.Name, source.Shown);
		return work;
	}
}
