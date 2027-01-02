#pragma once

// Breakpoints, and what each one saw every time it was reached.
//
// ## What this is, and what it deliberately is not
//
// **It captures, it does not pause.** A breakpoint here records the call stack
// and every local in scope at the moment the line ran, and then execution
// carries on - or stops that one script, if that is what the breakpoint asked
// for. What it never does is hold the VM inside the line while somebody looks.
//
// Two reasons, and both are load-bearing rather than temporary:
//
//   - **A paused world is not a replayable one.** Rule 5 is that work inside a
//     tick may be parallel and work across ticks may not; a tick held open for
//     four minutes while somebody reads a variable is the largest possible
//     violation of it. A recording made through a debugging session would not
//     replay, and `just replay-check` would fail a long way from the cause.
//   - **The editor's frame loop is this thread.** Blocking inside the hook
//     blocks the loop that would draw the panel showing what was hit, so a
//     stop-the-world breakpoint in a single-threaded editor is a frozen window
//     with the answer trapped inside it.
//
// ## History
//
// Every breakpoint keeps its own ring of iterations, so a line that runs ten
// thousand times a tick cannot push out what a quiet one saw. The rings share
// one byte limit, and the breakpoint holding the most gives up its oldest
// iteration first. `BreakHistory.hpp` reads change over time out of a ring.
//
// ## What it costs when nothing is armed
//
// Nothing. The VM patches the instruction a breakpoint stands on and restores
// it when the breakpoint goes, so a runtime nobody is debugging runs exactly as
// it did before this file existed. That is the property worth protecting in any
// change here - a debugger that costs something when unused is one that gets
// compiled out and then rots.
//
// @tier L9 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/script/BreakProfile.hpp>

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// What a breakpoint does when its line runs. The values combine with `|`.
	//
	// @since v0.10
	enum class BreakAction : uint8_t {
		// Nothing. `Debugger::Add` reads it as `Capture`.
		None = 0,

		// Record the stack and carry on. The script finishes; the panel shows
		// what was true as it went past.
		Capture = 1,

		// Record the stack and raise, which ends this script's run.
		//
		// **An ordinary script error, not a special state.** The host already
		// knows what to do with one - it is logged, the remaining scripts still
		// run, and `LastError` names it - so stopping needs no new path through
		// the runtime and cannot leave the VM somewhere nothing expects.
		Stop = 2,

		// Measure what runs from this hit to the next one, or to the end line of
		// a span. Alone it records no stack, which keeps a hot line cheap.
		//
		// @since v0.28
		Profile = 4,
	};

	// Joins two actions.
	constexpr BreakAction operator|(BreakAction left, BreakAction right) {
		return static_cast<BreakAction>(static_cast<uint8_t>(left) | static_cast<uint8_t>(right));
	}

	// Whether an action holds every bit of `wanted`.
	constexpr bool Has(BreakAction action, BreakAction wanted) {
		return (static_cast<uint8_t>(action) & static_cast<uint8_t>(wanted)) == static_cast<uint8_t>(wanted);
	}

	// Which of a line's hits a breakpoint acts on. Every hit is still counted.
	//
	// @since v0.28
	struct HitFilter {
		// Hits to ignore before the first one acted on.
		uint64_t Skip = 0;
		// Act on every Nth hit after that. Zero reads as one.
		uint64_t Every = 1;
		// Stop acting after this many. Zero means no limit.
		uint64_t Limit = 0;

		bool operator==(const HitFilter &) const = default;

		// Whether the `hit`th hit, counted from one, is acted on.
		bool Accepts(uint64_t hit) const;
	};

	// A place execution should be reported from.
	//
	// @since v0.10
	struct Breakpoint {
		// The chunk name, which is the script's asset-relative path.
		//
		// Matched as a suffix rather than exactly, because Luau reports a chunk
		// by the name it was loaded under and a caller thinks in file names.
		std::string Source;

		// The 1-based line.
		int Line = 0;

		// The line that ends a span, or zero for a breakpoint. The end line
		// itself is not measured. Both lines should be reached by one call.
		//
		// @since v0.28
		int EndLine = 0;

		// What happens when it is reached.
		BreakAction Action = BreakAction::Capture;

		// Which hits it acts on.
		HitFilter Filter{};

		// Whether it is armed. Kept rather than removed when switched off, so
		// somebody narrowing down a problem does not retype the line number.
		bool Enabled = true;

		// How many times it has been reached since it was added.
		uint64_t Hits = 0;

		// How many loaded functions carry it. Zero while its script is loaded
		// means the line holds no code. An editor's master list leaves this zero.
		//
		// @since v0.28
		uint32_t Places = 0;

		// Process-local identity, given by `Debugger::Add` and never serialized.
		//
		// @since v0.28
		uint64_t Id = 0;

		// Whether this measures a pair of lines.
		bool IsSpan() const {
			return EndLine != 0;
		}

		// Whether it stands at a place. A breakpoint and a span may share a line.
		bool At(std::string_view source, int line, int endLine) const {
			return Line == line && EndLine == endLine && Source == source;
		}
	};

	// What a captured value is, for comparing and plotting it.
	//
	// @since v0.28
	enum class DebugValueKind : uint8_t {
		Nil,
		Boolean,
		Number,
		String,
		Table,
		Function,
		// A vector, an instance or any other engine value, as its text.
		Other,
	};

	// One named value in scope at a captured frame.
	//
	// @since v0.10
	struct DebugLocal {
		// What the script calls it.
		std::string Name;

		// Its value, rendered the way `print` would render it - so an instance
		// reads as its name and a Vector3 as its components rather than as an
		// address. A table reads as its first entries. At most
		// `MAXIMUM_TEXT` bytes.
		std::string Value;

		// What it is.
		DebugValueKind Kind = DebugValueKind::Other;

		// The value of a number.
		double Number = 0.0;

		// Whether text or entries were left out.
		bool Truncated = false;

		// A table's entries, sorted by key, to a bounded depth.
		std::vector<DebugLocal> Entries;

		// Longest text kept for one value.
		static constexpr size_t MAXIMUM_TEXT = 256;
		// Most entries kept for one table.
		static constexpr size_t MAXIMUM_ENTRIES = 16;
		// How deep nested tables are expanded.
		static constexpr int MAXIMUM_DEPTH = 2;
	};

	// One activation record, innermost first.
	//
	// @since v0.10
	struct DebugFrame {
		// The chunk this frame is executing.
		std::string Source;

		// The function's name, or empty for a chunk's top level.
		std::string Function;

		// The line it is on.
		int Line = 0;

		// Every local and argument in scope.
		std::vector<DebugLocal> Locals;

		// Every upvalue the running function closed over.
		//
		// **Kept apart from the locals rather than merged into them**, and the
		// separation is what makes the capture worth reading. A local is a value
		// this frame made; an upvalue is one it *captured* from an enclosing
		// scope, so it is shared with whoever else closed over the same
		// variable - and "why did this change when nothing in this function
		// touched it" is the question upvalues answer and locals cannot.
		//
		// **Empty for a chunk's own top level, and that is Luau rather than a
		// gap here.** Lua 5.2 gives every chunk an `_ENV` upvalue; Luau keeps a
		// closure's environment beside the upvalue array instead, so a main
		// chunk closes over nothing and reports nothing. The same variable read
		// from an enclosing function *is* an upvalue there - which is what makes
		// the two lists disagree usefully, and `engine.script.debugger` pins
		// both halves.
		//
		// @since v0.12
		std::vector<DebugLocal> Upvalues;

		// Most locals, and most upvalues, one frame keeps.
		static constexpr size_t MAXIMUM_VALUES = 32;
	};

	// What was true when a breakpoint was reached: one iteration of its line.
	//
	// @since v0.10
	struct DebugHit {
		// Where it stopped.
		std::string Source;

		// The line.
		int Line = 0;

		// The script instance that was running, when one is known.
		ecs::Entity Instance;

		// The stack, innermost frame first.
		std::vector<DebugFrame> Frames;

		// Frames beyond `MAXIMUM_FRAMES`, which are left out.
		uint32_t FramesDropped = 0;

		// Process-local capture identity, assigned by Debugger::Record and never serialized.
		uint64_t CaptureId = 0;

		// Which hit of the breakpoint this is, counted from one with the hits a
		// filter ignored.
		//
		// @since v0.28
		uint64_t HitIndex = 0;

		// The world's tick.
		//
		// @since v0.28
		uint64_t Tick = 0;

		// Clock seconds since the debugger's first record. For reading only: no
		// simulation sees it.
		//
		// @since v0.28
		double Seconds = 0.0;

		// Which script thread ran the line, numbered from one in the order the
		// debugger met them.
		//
		// @since v0.28
		uint32_t Thread = 0;

		// Most frames one hit keeps.
		static constexpr size_t MAXIMUM_FRAMES = 32;

		// Measures the memory this hit holds.
		size_t Bytes() const;

		// What `Debugger::Record` counted against the byte limit for it.
		size_t HeldBytes = 0;
	};

	// Why this engine cannot break inside a chunk, or empty when it can.
	//
	// **Only Luau has breakpoints, and a chunk that cannot carry one has to say
	// so where somebody asks for it.** The alternative is a breakpoint that sits
	// in the list looking armed and never fires, which reads as the debugger
	// being broken rather than as the language not being supported - and the
	// person who set it has no way to tell those apart.
	//
	// **Decided by the chunk's name, because that is what a caller has.** A
	// breakpoint is asked for before anything runs, so there is no runtime to
	// ask which VM will get it; the extension is what the loader itself uses to
	// choose one - see `LanguageOf` in the studio's plugin host.
	//
	// **A name with no extension is allowed.** `Runtime::Run(source, "probe")`
	// names a chunk that way and it is always Luau, so refusing it would refuse
	// the one form a test and an in-editor evaluation both use.
	//
	// `.ts` is refused as well as `.js`, and it is the likelier thing somebody
	// types: TypeScript never reaches a runtime at all - `tsc` turns it into
	// JavaScript first - so a breakpoint on one is two steps from anything that
	// could fire.
	//
	// @param source The chunk name.
	// @return A sentence naming the reason, or an empty view.
	// @since v0.12
	std::string_view BreakpointsRefused(std::string_view source);

	// Everything one breakpoint has seen in one runtime.
	//
	// @since v0.28
	struct BreakHistory {
		// Captured iterations, oldest first.
		std::deque<DebugHit> Captures;
		// Captures the limits pushed out.
		uint64_t CapturesDropped = 0;
		// Hits past `Debugger::MAXIMUM_CAPTURES_PER_BEAT`, counted and not captured.
		uint64_t CapturesSkipped = 0;

		// Measured iterations, oldest first.
		std::deque<ProfiledIteration> Profiles;
		// Measured iterations the limits pushed out. `Totals` still holds them.
		uint64_t ProfilesDropped = 0;
		// Every iteration's costs, dropped ones included.
		ProfileTotals Totals;
		// Every iteration's flame tree in one.
		FlameTree Merged;
		// The iteration with the most compute time, kept after the ring drops it.
		std::optional<ProfiledIteration> Worst;

		// Memory the two rings hold.
		size_t Bytes = 0;
	};

	// The breakpoints a runtime honours, and what they caught.
	//
	// **One per runtime, reached through `Runtime::Debug`.** Not a global: two
	// runtimes over two worlds must not share breakpoints for the same reason
	// they must not share a store, and a file-static would have made that
	// mistake available.
	//
	// @since v0.10
	class Debugger {
	  public:
		// Most breakpoints and spans one debugger holds. Each may also keep a
		// merged tree and a worst iteration outside `MAXIMUM_BYTES`, about
		// 30 KiB between them.
		static constexpr size_t MAXIMUM_BREAKPOINTS = 1024;

		// Most captures one breakpoint keeps.
		static constexpr size_t MAXIMUM_CAPTURES = 256;

		// Most measured iterations one breakpoint keeps.
		static constexpr size_t MAXIMUM_PROFILES = 512;

		// Most bytes every history of one debugger holds together.
		static constexpr size_t MAXIMUM_BYTES = 16u * 1024u * 1024u;

		// Most captures one breakpoint makes in one beat, or in one chunk run. A
		// capture costs far more than the line it stands on, and a loop of a
		// million turns would otherwise hold the tick for seconds to keep its
		// last few hundred.
		static constexpr uint64_t MAXIMUM_CAPTURES_PER_BEAT = 4096;

		// Adds a breakpoint, replacing any at the same place.
		//
		// Replacing rather than appending, because two breakpoints on one line
		// is two reports of one event and no way to tell which is which. The
		// hit count and the history stay.
		//
		// **Refused for a chunk this engine cannot break inside**, which is
		// what stops a dead breakpoint reaching the list through any path at
		// all - the service, the gutter, the panel and `Adopt` all arrive here.
		// A caller wanting to say *why* asks `BreakpointsRefused`.
		//
		// @param point The place, action, filter and enabled flag. A span
		//              always profiles. The counts and identity are ignored.
		// @return `false` when the chunk cannot carry one, a line is below one,
		//         a span ends where it starts or the list is full.
		bool Add(Breakpoint point);

		// Adds a breakpoint on one line.
		//
		// @param source The chunk name, matched as a suffix.
		// @param line   The 1-based line.
		// @param action What to do when it is reached.
		// @return `false` when the chunk cannot carry one.
		bool Add(std::string source, int line, BreakAction action = BreakAction::Capture);

		// Removes the breakpoint at a place, and its history.
		//
		// @param source  The chunk name.
		// @param line    The line.
		// @param endLine The end line of a span, or zero.
		// @return `true` when one was there.
		bool Remove(std::string_view source, int line, int endLine = 0);

		// Switches one on or off without forgetting it.
		//
		// @param source  The chunk name.
		// @param line    The line.
		// @param enabled Whether it should fire.
		// @param endLine The end line of a span, or zero.
		// @return `true` when one was there.
		bool Enable(std::string_view source, int line, bool enabled, int endLine = 0);

		// Forgets every breakpoint and every history.
		void Clear();

		// Takes another debugger's breakpoints, keeping none of its hits.
		//
		// **What a fresh runtime is given at the start of a run.** Breakpoints
		// belong to the person debugging, not to the VM that happens to be
		// alive - a Stop destroys the runtime, and re-typing every line number
		// afterwards is how a debugger stops being used. Hits are deliberately
		// not carried: they describe a run that is over, and showing them
		// against a new one would be a lie about when they happened.
		//
		// Existing breakpoints are kept and matching ones replaced, so this can
		// be applied to a runtime that already has some.
		//
		// @param other The list to take.
		void Adopt(const Debugger &other);

		// Every breakpoint, in the order they were added.
		//
		// @return The list, valid until the next `Add` or `Clear`.
		std::span<const Breakpoint> Breakpoints() const {
			return Points;
		}

		// The breakpoint at exactly this place, or null.
		const Breakpoint *Find(std::string_view source, int line, int endLine = 0) const;

		// The breakpoint with an identity, or null.
		//@{
		const Breakpoint *Find(uint64_t id) const;
		Breakpoint *FindMutable(uint64_t id);
		//@}

		// Whether anything would fire.
		//
		// @return `true` when at least one breakpoint is enabled.
		bool Armed() const;

		// How a chunk has to be compiled for its breakpoints to hold.
		//
		// @since v0.28
		enum class ChunkNeeds : uint8_t {
			// No enabled breakpoint names this chunk.
			Nothing,
			// Only measured, so it keeps the shipped optimisation level and its
			// numbers stay close to a run nobody is debugging.
			Lines,
			// Captured, so every line and every local has to survive the
			// compiler.
			EveryLine,
		};

		// What the enabled breakpoints need of a chunk.
		//
		// @param source The chunk name the VM will report, without a role suffix.
		ChunkNeeds NeedsOf(std::string_view source) const;

		// Whether an enabled breakpoint names a chunk.
		//
		// @param point  The breakpoint.
		// @param source The chunk name reported by the VM.
		static bool Names(const Breakpoint &point, std::string_view source);

		// Moves whenever the set of places to break at may have changed, so a VM
		// knows when to patch its code again.
		//
		// @since v0.28
		uint64_t Revision() const {
			return Changes;
		}

		// Records how many functions carry each breakpoint. For the VM adapter.
		void SetPlaces(uint64_t id, uint32_t places);

		// Every history by its breakpoint's identity, which is the order they were
		// added in.
		//
		// @since v0.28
		const std::map<uint64_t, BreakHistory> &Histories() const {
			return Seen;
		}

		// What one breakpoint has seen, or null when it has seen nothing.
		//
		// @since v0.28
		const BreakHistory *HistoryOf(uint64_t id) const;

		// The newest captures of every breakpoint, oldest first.
		//
		// @param limit The most to return.
		// @return Borrowed captures, valid until the next record or clear.
		// @since v0.28
		std::vector<const DebugHit *> Latest(size_t limit = 64) const;

		// Whether anything has been captured.
		bool HasCaptures() const;

		// Records a captured hit, dropping older ones past the limits.
		//
		// @param id  The breakpoint that was reached. Unknown ones are ignored.
		// @param hit What was true.
		void Record(uint64_t id, DebugHit hit);

		// Counts a hit that was reached and not captured, to keep the beat short.
		void SkipCapture(uint64_t id);

		// Records a measured iteration, dropping older ones past the limits.
		void Record(uint64_t id, ProfiledIteration iteration);

		// Counts an iteration that could not be measured.
		void RefuseProfile(uint64_t id);

		// Forgets every history, leaving the breakpoints alone.
		void ClearHits();

		// Forgets one breakpoint's history.
		//
		// @since v0.28
		void ClearHits(uint64_t id);

		// The places every flame tree here names.
		//
		// @since v0.28
		//@{
		const FlameSymbols &Symbols() const {
			return Places;
		}
		FlameSymbols &Symbols() {
			return Places;
		}
		//@}

		// Bytes every history holds, never above `MAXIMUM_BYTES` for long: a
		// single record is kept whole.
		size_t HistoryBytes() const {
			return Held;
		}

		// Clock seconds since this was first asked.
		double RunSeconds();

	  private:
		Breakpoint *FindPlace(std::string_view source, int line, int endLine);
		// The history of a breakpoint, made on first use, or null for an identity
		// this list does not hold.
		BreakHistory *Recording(uint64_t id);
		void DropOldest(BreakHistory &history);
		void Trim();

		std::vector<Breakpoint> Points;
		// A map, so a record that somebody reads stays where it is.
		std::map<uint64_t, BreakHistory> Seen;
		FlameSymbols Places;
		size_t Held = 0;
		uint64_t Changes = 0;
		double Started = -1.0;
	};
}
