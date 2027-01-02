#include <engine/core/Clock.hpp>
#include <engine/script/Debugger.hpp>

#include <algorithm>
#include <atomic>
#include <string_view>
#include <utility>

namespace engine::script {

	namespace {
		// Whether a chunk name ends with what somebody typed.
		//
		// **A suffix rather than an exact compare.** Luau reports a chunk by the
		// name it was loaded under, which here is the asset-relative path; a
		// person setting a breakpoint thinks in file names and types
		// `enemy.luau` rather than `scripts/ai/enemy.luau`. Matching on the tail
		// makes both work and keeps the stored form the one the VM will report.
		bool SourceMatches(std::string_view reported, std::string_view wanted) {
			if (wanted.empty()) {
				return false;
			}
			if (wanted.size() > reported.size()) {
				return false;
			}
			return reported.compare(reported.size() - wanted.size(), wanted.size(), wanted) == 0;
		}
	}

	std::string_view BreakpointsRefused(std::string_view source) {
		// Longest first, so `.mjs` is not read as a name ending in `s`.
		static const struct {
			std::string_view Extension;
			std::string_view Reason;
		} REFUSED[] = {
			{".tsx",
			 "TypeScript is turned into JavaScript before it runs, and the JavaScript runtime "
			 "has no debug hook - see D00106"},
			{".ts",
			 "TypeScript is turned into JavaScript before it runs, and the JavaScript runtime "
			 "has no debug hook - see D00106"},
			{".mjs", "the JavaScript runtime has no debug hook - see D00106"},
			{".cjs", "the JavaScript runtime has no debug hook - see D00106"},
			{".js", "the JavaScript runtime has no debug hook - see D00106"},
		};

		for (const auto &refused : REFUSED) {
			if (source.size() >= refused.Extension.size() &&
				source.compare(
					source.size() - refused.Extension.size(), refused.Extension.size(), refused.Extension
				) == 0) {
				return refused.Reason;
			}
		}
		return {};
	}

	bool HitFilter::Accepts(uint64_t hit) const {
		if (hit <= Skip) return false;
		const uint64_t step = Every == 0 ? 1 : Every;
		const uint64_t past = hit - Skip - 1;
		return past % step == 0 && (Limit == 0 || past / step < Limit);
	}

	namespace {
		size_t BytesOf(const std::string &text) {
			// A short string lives inside the object that holds it.
			return text.capacity() > 15 ? text.capacity() + 1 : 0;
		}

		size_t BytesOf(const std::vector<DebugLocal> &values) {
			size_t bytes = values.capacity() * sizeof(DebugLocal);
			for (const DebugLocal &value : values)
				bytes += BytesOf(value.Name) + BytesOf(value.Value) + BytesOf(value.Entries);
			return bytes;
		}

		size_t BytesOf(const ProfiledIteration &iteration) {
			return sizeof(iteration) + iteration.Flame.Bytes();
		}

		// Never reuses an identity, including after a debugger is cleared or copied.
		uint64_t NextIdentity() {
			static std::atomic<uint64_t> next{1};
			return next.fetch_add(1, std::memory_order_relaxed);
		}
	}

	size_t DebugHit::Bytes() const {
		size_t bytes = sizeof(DebugHit) + BytesOf(Source) + Frames.capacity() * sizeof(DebugFrame);
		for (const DebugFrame &frame : Frames)
			bytes += BytesOf(frame.Source) + BytesOf(frame.Function) + BytesOf(frame.Locals) +
					 BytesOf(frame.Upvalues);
		return bytes;
	}

	bool Debugger::Add(Breakpoint point) {
		// **Refused here rather than at every caller**, so a dead breakpoint
		// cannot reach the list through any path - including `Adopt`, which
		// copies a list somebody else built.
		if (!BreakpointsRefused(point.Source).empty()) return false;
		if (point.Line < 1 || point.EndLine < 0 || point.EndLine == point.Line) return false;

		if (point.IsSpan()) point.Action = point.Action | BreakAction::Profile;
		if (point.Action == BreakAction::None) point.Action = BreakAction::Capture;

		if (Breakpoint *held = FindPlace(point.Source, point.Line, point.EndLine); held != nullptr) {
			// Replaced in place, so the hit count, the history and the position
			// in the list survive somebody changing what it does.
			if (held->Action != point.Action || held->Enabled != point.Enabled) Changes++;
			held->Action = point.Action;
			held->Filter = point.Filter;
			held->Enabled = point.Enabled;
			return true;
		}
		if (Points.size() >= MAXIMUM_BREAKPOINTS) return false;

		point.Hits = 0;
		point.Places = 0;
		point.Id = NextIdentity();
		Points.push_back(std::move(point));
		Changes++;
		return true;
	}

	bool Debugger::Add(std::string source, int line, BreakAction action) {
		Breakpoint point;
		point.Source = std::move(source);
		point.Line = line;
		point.Action = action;
		return Add(std::move(point));
	}

	bool Debugger::Remove(std::string_view source, int line, int endLine) {
		const Breakpoint *found = FindPlace(source, line, endLine);
		if (found == nullptr) return false;

		const uint64_t id = found->Id;
		ClearHits(id);
		Points.erase(Points.begin() + (found - Points.data()));
		Changes++;
		return true;
	}

	bool Debugger::Enable(std::string_view source, int line, bool enabled, int endLine) {
		Breakpoint *point = FindPlace(source, line, endLine);
		if (point == nullptr) return false;
		if (point->Enabled != enabled) Changes++;
		point->Enabled = enabled;
		return true;
	}

	void Debugger::Clear() {
		if (!Points.empty()) Changes++;
		Points.clear();
		Seen.clear();
		Held = 0;
	}

	void Debugger::Adopt(const Debugger &other) {
		// Through `Add` rather than by copying the vector, so the
		// replace-in-place rule holds and a hit count from the other side
		// cannot arrive attached to a run that never produced it.
		for (const Breakpoint &point : other.Points)
			Add(point);
	}

	bool Debugger::Armed() const {
		return std::any_of(Points.begin(), Points.end(), [](const Breakpoint &point) {
			return point.Enabled;
		});
	}

	bool Debugger::Names(const Breakpoint &point, std::string_view source) {
		return point.Enabled && SourceMatches(source, point.Source);
	}

	Debugger::ChunkNeeds Debugger::NeedsOf(std::string_view source) const {
		ChunkNeeds needs = ChunkNeeds::Nothing;
		for (const Breakpoint &point : Points) {
			if (!Names(point, source)) continue;
			if (point.Action != BreakAction::Profile) return ChunkNeeds::EveryLine;
			needs = ChunkNeeds::Lines;
		}
		return needs;
	}

	Breakpoint *Debugger::FindPlace(std::string_view source, int line, int endLine) {
		const auto found = std::find_if(Points.begin(), Points.end(), [&](const Breakpoint &point) {
			return point.At(source, line, endLine);
		});
		return found == Points.end() ? nullptr : &*found;
	}

	const Breakpoint *Debugger::Find(std::string_view source, int line, int endLine) const {
		return const_cast<Debugger *>(this)->FindPlace(source, line, endLine);
	}

	Breakpoint *Debugger::FindMutable(uint64_t id) {
		// Identities only go up and points are only appended, so the list is
		// sorted by them.
		const auto found =
			std::lower_bound(Points.begin(), Points.end(), id, [](const Breakpoint &point, uint64_t wanted) {
				return point.Id < wanted;
			});
		return found == Points.end() || found->Id != id ? nullptr : &*found;
	}

	const Breakpoint *Debugger::Find(uint64_t id) const {
		return const_cast<Debugger *>(this)->FindMutable(id);
	}

	void Debugger::SetPlaces(uint64_t id, uint32_t places) {
		if (Breakpoint *point = FindMutable(id); point != nullptr) point->Places = places;
	}

	const BreakHistory *Debugger::HistoryOf(uint64_t id) const {
		const auto found = Seen.find(id);
		return found == Seen.end() ? nullptr : &found->second;
	}

	BreakHistory *Debugger::Recording(uint64_t id) {
		return Find(id) == nullptr ? nullptr : &Seen[id];
	}

	std::vector<const DebugHit *> Debugger::Latest(size_t limit) const {
		std::vector<const DebugHit *> latest;
		for (const auto &[id, history] : Seen) {
			const size_t kept = std::min(limit, history.Captures.size());
			for (size_t index = history.Captures.size() - kept; index < history.Captures.size(); index++)
				latest.push_back(&history.Captures[index]);
		}
		std::sort(latest.begin(), latest.end(), [](const DebugHit *left, const DebugHit *right) {
			return left->CaptureId < right->CaptureId;
		});
		if (latest.size() > limit) latest.erase(latest.begin(), latest.end() - static_cast<ptrdiff_t>(limit));
		return latest;
	}

	bool Debugger::HasCaptures() const {
		return std::any_of(Seen.begin(), Seen.end(), [](const auto &entry) {
			return !entry.second.Captures.empty();
		});
	}

	void Debugger::DropOldest(BreakHistory &history) {
		// The longer ring gives way, so a breakpoint that does both keeps some
		// of each.
		size_t bytes = 0;
		if (history.Captures.size() >= history.Profiles.size()) {
			bytes = history.Captures.front().HeldBytes;
			history.Captures.pop_front();
			history.CapturesDropped++;
		} else {
			bytes = history.Profiles.front().HeldBytes;
			history.Profiles.pop_front();
			history.ProfilesDropped++;
		}
		history.Bytes -= bytes;
		Held -= bytes;
	}

	void Debugger::Trim() {
		while (Held > MAXIMUM_BYTES) {
			// Whoever holds the most pays, so a noisy breakpoint never pushes
			// out what a quiet one saw.
			const auto largest =
				std::max_element(Seen.begin(), Seen.end(), [](const auto &left, const auto &right) {
					return left.second.Bytes < right.second.Bytes;
				});
			BreakHistory &history = largest->second;
			if (history.Captures.size() + history.Profiles.size() <= 1) return;
			DropOldest(history);
		}
	}

	void Debugger::Record(uint64_t id, DebugHit hit) {
		BreakHistory *const recording = Recording(id);
		if (recording == nullptr) return;
		BreakHistory &history = *recording;
		hit.CaptureId = NextIdentity();
		// **The oldest goes, not the newest.** A breakpoint in a loop produces
		// hits faster than anybody reads them, and somebody watching a loop
		// wants what just happened.
		if (history.Captures.size() >= MAXIMUM_CAPTURES) {
			const size_t bytes = history.Captures.front().HeldBytes;
			history.Captures.pop_front();
			history.CapturesDropped++;
			history.Bytes -= bytes;
			Held -= bytes;
		}
		// Measured where it is kept, because a move may change what a string or
		// a vector holds.
		history.Captures.push_back(std::move(hit));
		const size_t bytes = history.Captures.back().Bytes();
		history.Captures.back().HeldBytes = bytes;
		history.Bytes += bytes;
		Held += bytes;
		Trim();
	}

	void Debugger::SkipCapture(uint64_t id) {
		if (BreakHistory *history = Recording(id); history != nullptr) history->CapturesSkipped++;
	}

	void Debugger::RefuseProfile(uint64_t id) {
		if (BreakHistory *history = Recording(id); history != nullptr) history->Totals.Refused++;
	}

	void Debugger::Record(uint64_t id, ProfiledIteration iteration) {
		BreakHistory *const recording = Recording(id);
		if (recording == nullptr) return;
		BreakHistory &history = *recording;
		iteration.Index = history.Totals.Iterations + 1;
		history.Totals.Add(iteration);
		// A nested iteration's costs are already inside the one around it.
		if (!iteration.Nested) history.Merged.Merge(iteration.Flame);
		if (!history.Worst || iteration.Cost.ComputeNanoseconds > history.Worst->Cost.ComputeNanoseconds) {
			history.Worst = iteration;
		}

		if (history.Profiles.size() >= MAXIMUM_PROFILES) {
			const size_t bytes = history.Profiles.front().HeldBytes;
			history.Profiles.pop_front();
			history.ProfilesDropped++;
			history.Bytes -= bytes;
			Held -= bytes;
		}
		history.Profiles.push_back(std::move(iteration));
		const size_t bytes = BytesOf(history.Profiles.back());
		history.Profiles.back().HeldBytes = bytes;
		history.Bytes += bytes;
		Held += bytes;
		Trim();
	}

	void Debugger::ClearHits() {
		Seen.clear();
		Held = 0;
	}

	void Debugger::ClearHits(uint64_t id) {
		const auto found = Seen.find(id);
		if (found == Seen.end()) return;
		Held -= found->second.Bytes;
		Seen.erase(found);
	}

	double Debugger::RunSeconds() {
		const double now = core::Clock::Seconds();
		if (Started < 0.0) Started = now;
		return now - Started;
	}
}
