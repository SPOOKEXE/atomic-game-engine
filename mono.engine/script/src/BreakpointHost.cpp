#include <engine/script/BreakpointHost.hpp>

namespace engine::script {

	bool BreakpointHost::Add(const Breakpoint &point) {
		if (!List().Add(point)) return false;
		for (const DebugRun &run : Runs()) {
			if (!run.Ended) (void)run.Debug->Add(point);
		}
		return true;
	}

	bool BreakpointHost::Remove(std::string_view source, int line, int endLine) {
		// The caller may have read the name from the entry that goes.
		const std::string name(source);
		const bool found = List().Remove(name, line, endLine);
		for (const DebugRun &run : Runs()) {
			if (!run.Ended) (void)run.Debug->Remove(name, line, endLine);
		}
		return found;
	}

	bool BreakpointHost::Enable(std::string_view source, int line, bool enabled, int endLine) {
		const bool found = List().Enable(source, line, enabled, endLine);
		for (const DebugRun &run : Runs()) {
			if (!run.Ended) (void)run.Debug->Enable(source, line, enabled, endLine);
		}
		return found;
	}

	void BreakpointHost::Clear() {
		List().Clear();
		for (const DebugRun &run : Runs()) {
			if (!run.Ended) run.Debug->Clear();
		}
	}

	void BreakpointHost::ClearHits() {
		for (const DebugRun &run : Runs())
			run.Debug->ClearHits();
	}

	uint64_t BreakpointHost::HitsOf(const Breakpoint &point) const {
		uint64_t hits = 0;
		for (const DebugRun &run : Runs()) {
			if (run.Ended) continue;
			const Breakpoint *live = run.Debug->Find(point.Source, point.Line, point.EndLine);
			if (live != nullptr) hits += live->Hits;
		}
		return hits;
	}
}
