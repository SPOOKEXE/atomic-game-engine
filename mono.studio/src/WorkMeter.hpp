#pragma once

// How far a Roblox analysis or import has come, told to its caller.

#include <engine/bake/RobloxModel.hpp>

#include <algorithm>
#include <cstddef>
#include <studio/RobloxImport.hpp>
#include <vector>

namespace studio {

	// Counts the work one call has done and passes the fraction to a
	// `RobloxProgress`. It looks at the count and never at a clock, so a step
	// costs an addition. It belongs to the thread that does the work.
	class WorkMeter {
	  public:
		// @param report What to tell. May be empty, and then nothing ever stops.
		// @param total  The work expected, in the steps the caller will count.
		WorkMeter(const RobloxProgress &report, size_t total)
			: Report(report), Total(std::max<size_t>(total, 1)),
			  Every(std::clamp<size_t>(Total / 256, 1, 1024)) {
			Tell();
		}

		// Counts `steps` more, once they are done.
		// @return `false` once the caller asked to stop.
		bool Step(size_t steps = 1) {
			Done += steps;
			if (Done >= Next) Tell();
			return !Stop;
		}

		// Moves to `steps` when the count is still below it: for a stage whose
		// steps were an estimate, or that skipped some of them.
		bool Reach(size_t steps) {
			return Step(steps > Done ? steps - Done : 0);
		}

		// Reports the end of the work.
		bool Finish() {
			Done = Total;
			Tell();
			return !Stop;
		}

		[[nodiscard]] bool Stopped() const {
			return Stop;
		}

	  private:
		void Tell() {
			Next = Done + Every;
			if (Report && !Stop)
				Stop = !Report(
					static_cast<float>(
						static_cast<double>(std::min(Done, Total)) / static_cast<double>(Total)
					)
				);
		}

		const RobloxProgress &Report;
		size_t Total = 1;
		size_t Every = 1;
		size_t Done = 0;
		size_t Next = 0;
		bool Stop = false;
	};

	// The steps `LintRobloxScripts` counts for these scripts.
	size_t LintSteps(const engine::bake::RobloxModel &model);

	// `LintRobloxScripts`, counted on `meter`. The findings are incomplete once
	// it was stopped.
	std::vector<RobloxScriptFinding>
	LintRobloxScripts(const engine::bake::RobloxModel &model, WorkMeter &meter);
}
