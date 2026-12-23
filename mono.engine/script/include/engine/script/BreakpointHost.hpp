#pragma once

// Who owns the breakpoints when it is not one runtime.
//
// An editor keeps one list for the person debugging, hands it to every world it
// runs and reads what each of them saw. A plugin runs in a runtime of its own, so
// `BreakpointService` there reaches the editor's list through this interface.
//
// @tier L9 · shared

#include <engine/script/Debugger.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// One world's debugger, as a list of runs shows it.
	//
	// @since v0.28
	struct DebugRun {
		// The world's name, with the side it runs on when there are two.
		std::string World;
		// Tells two runs of one world apart. Never zero.
		uint64_t Identity = 0;
		// Whether the run is over and only its history is left.
		bool Ended = false;
		// Borrowed until the run ends or the next run of its world replaces it.
		Debugger *Debug = nullptr;
	};

	// The editor's breakpoints and every run that carries them.
	//
	// Every edit goes to the list and to each live run, so a breakpoint added
	// during Play fires at once and is still there after Stop.
	//
	// @since v0.28
	class BreakpointHost {
	  public:
		virtual ~BreakpointHost() = default;

		// The list a person edits. It outlives every run and sees no hits.
		virtual Debugger &List() = 0;
		const Debugger &List() const {
			return const_cast<BreakpointHost *>(this)->List();
		}

		// Every run with a debugger, the live ones first.
		virtual std::vector<DebugRun> Runs() const = 0;

		// `Debugger::Add` for the list and every live run.
		bool Add(const Breakpoint &point);

		// `Debugger::Remove` for the list and every live run.
		bool Remove(std::string_view source, int line, int endLine = 0);

		// `Debugger::Enable` for the list and every live run.
		bool Enable(std::string_view source, int line, bool enabled, int endLine = 0);

		// Forgets every breakpoint. Histories of live runs go with them.
		void Clear();

		// Forgets what every run saw, ended ones included.
		void ClearHits();

		// How often a breakpoint was reached, over the live runs.
		uint64_t HitsOf(const Breakpoint &point) const;
	};
}
