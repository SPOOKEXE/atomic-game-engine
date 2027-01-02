#pragma once

// Turns a VM's events into measured iterations.
//
// The adapter tells this class what the VM is doing and this class keeps the
// intervals, the call paths and the arithmetic. It reads no clock and no heap:
// every reading arrives as an argument, so a test drives it with numbers it
// chose.
//
// ## How time is charged
//
// The VM reports a safepoint at each call, each return and each loop turn. What
// ran between two of them ran in the function that reached the second one, so
// that function is charged. Nothing samples and nothing steps by instruction.
// Two limits follow, and both are small. A function the VM starts by itself (a
// metamethod, a sort comparison) is also charged the few instructions its caller
// ran since the last safepoint. A library function that is not one of the
// engine's bindings is part of whoever called it.
//
// ## What an iteration is
//
// An interval belongs to one call on one script thread. It ends when that call
// reaches the line again, reaches the span's end line, returns or raises. While
// the thread is suspended the interval stands still, so work other scripts do
// in the meantime is never charged to it. A coroutine or a callback the thread
// runs before it carries on is part of it.
//
// @tier L9 · shared

#include <engine/script/BreakProfile.hpp>
#include <engine/script/Debugger.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::script {

	// The call stack of the running script thread, read in place.
	//
	// Level zero is the outermost function. The adapter fills in three readers
	// over its VM's own frames, so a deep stack is never copied.
	//
	// @since v0.28
	struct ProbeStack {
		// The thread, by address.
		const void *Thread = nullptr;
		// How many functions are on it.
		uint32_t Depth = 0;
		// What the readers below read.
		const void *Frames = nullptr;
		// An address that stands for the function at a level.
		const void *(*Key)(const void *frames, uint32_t level) = nullptr;
		// A number that differs between two calls at one level.
		uint32_t (*Mark)(const void *frames, uint32_t level) = nullptr;
		// The place to show for the function at a level.
		FlameSymbol (*Describe)(const void *frames, uint32_t level) = nullptr;
	};

	// Everything read from outside as a hook starts or ends.
	//
	// @since v0.28
	struct ProbeReading {
		// The monotonic clock.
		uint64_t Nanoseconds = 0;
		// Bytes the VM holds, without what captures made.
		uint64_t LiveBytes = 0;
		// The engine heap's running counters for this thread.
		//@{
		bool EngineMeasured = false;
		uint64_t EngineAllocatedBytes = 0;
		uint64_t EngineAllocations = 0;
		uint64_t EngineReleasedBytes = 0;
		uint64_t EngineReleases = 0;
		//@}
	};

	// What started an interval, copied into the finished iteration.
	struct ProbeStart {
		uint64_t Breakpoint = 0;
		uint64_t HitIndex = 0;
		uint64_t Tick = 0;
		double Seconds = 0.0;
		uint32_t Thread = 0;
		ecs::Entity Instance;
	};

	// The open intervals of one runtime.
	//
	// Every hook calls `Enter` first and `Leave` last. What the hook does
	// between them is the profiler's own time.
	//
	// @since v0.28
	class BreakProfiler {
	  public:
		// Most intervals open together. A line reached by many threads that all
		// wait would otherwise hold one each.
		static constexpr size_t MAXIMUM_OPEN = 64;

		// Deepest call path one interval follows. Deeper calls are charged to
		// the last function followed.
		static constexpr size_t MAXIMUM_PATH = 64;

		// @param results Where finished iterations go. Must outlive this.
		// @param latency Nanoseconds one clock reading takes. Between two hooks
		//                that much passes in the readings themselves, and it is
		//                counted as the profiler's.
		explicit BreakProfiler(Debugger &results, uint64_t latency = 0)
			: Results(results), Latency(latency) {}

		// Whether any interval is open, which is when the hooks are needed.
		bool Active() const {
			return !Open.empty();
		}

		// Whether an open interval's thread is running, so there is something to
		// charge.
		bool Metering() const {
			return Measured;
		}

		// Stops the measured clock as a hook starts.
		void Enter(const ProbeReading &reading);

		// Starts it again as the hook ends.
		void Leave(const ProbeReading &reading);

		// Takes a stretch of profiler work out of the measurement when it did
		// not run between `Enter` and `Leave`.
		void Discount(const ProbeReading &before, const ProbeReading &after);

		// Starts an interval at the innermost function of `stack`.
		//
		// @return `false` when `MAXIMUM_OPEN` are open.
		bool Begin(const ProbeStart &start, const ProbeStack &stack);

		// Ends the interval of a breakpoint that the running call holds.
		//
		// @param breakpoint The breakpoint.
		// @param stack      The running thread's stack.
		// @param end        Why.
		// @return Whether there was one.
		bool Finish(uint64_t breakpoint, const ProbeStack &stack, IterationEnd end);

		// Charges the time since the last hook to the function now running, and
		// ends the intervals of calls an error has left.
		void Arrive(const ProbeStack &stack);

		// `Arrive`, for a call, a return or a loop turn.
		//
		// @param stack     The running thread's stack.
		// @param returning Whether the innermost function is about to return.
		void Safepoint(const ProbeStack &stack, bool returning);

		// `Arrive`, for a function about to return: its interval ends, and what
		// runs next is charged to its caller.
		void Leaving(const ProbeStack &stack);

		// Charges the time since the last hook to the function already running,
		// then moves into the one now innermost. For a call the VM just made
		// into an engine binding.
		void Call(const ProbeStack &stack);

		// Moves to the running function without charging time, so that an
		// allocation lands on the function that made it.
		void Settle(const ProbeStack &stack);

		// Counts an allocation against the running function.
		//
		// @param bytes How much more memory is held.
		// @param made  Whether this is a new object rather than a larger one.
		void Allocated(uint64_t bytes, bool made, ScriptAllocationKind kind);

		// Counts a freed object. Its size arrives through `LiveBytes`.
		void Released() {
			Now.Releases++;
		}

		// Takes back the last `Released`: the object moved and lives on.
		void Moved() {
			Now.Releases--;
		}

		// Counts one collector step.
		void Collected(uint64_t nanoseconds) {
			Now.CollectorNanoseconds += nanoseconds;
			Now.CollectorSteps++;
		}

		// Opens or closes a `debug.profilebegin` label.
		//@{
		void LabelBegin(const ProbeStack &stack, std::string_view label);
		void LabelEnd(const ProbeStack &stack);
		//@}

		// A thread starts running, inside whichever was running before it.
		void Resumed(const void *thread);

		// A thread stops running.
		//
		// @param finished Whether it can never carry on: it returned or raised.
		// @param failed   Whether it raised.
		void Suspended(const void *thread, bool finished, bool failed);

		// A thread is gone, and its intervals with it.
		void Dropped(const void *thread);

		// Ends the intervals of breakpoints that were removed or switched off.
		void CloseStale();

		// Ends every interval.
		void CloseAll();

		// Forgets which function an address stands for. Call it whenever new
		// code is loaded, because the VM may reuse the address of old code.
		void ForgetKeys() {
			Known.clear();
		}

	  private:
		// One step of a call path.
		struct Step {
			const void *Thread = nullptr;
			// Null for a label.
			const void *Key = nullptr;
			uint32_t Level = 0;
			uint32_t Node = 0;
		};

		struct Interval {
			ProbeStart Start;
			const void *Thread = nullptr;
			// The level and the mark of the call that holds it.
			uint32_t Level = 0;
			uint32_t Mark = 0;
			uint64_t Began = 0;
			bool Nested = false;
			bool Running = false;
			// Costs up to the last suspension, and the meter as it last started.
			IterationCost Cost;
			IterationCost Since;
			FlameTree Flame;
			std::vector<Step> Path;
			// The last function settled on, so a loop turn compares three values.
			const void *SettledThread = nullptr;
			const void *SettledKey = nullptr;
			uint32_t SettledDepth = 0;
		};

		bool OnStack(const void *thread) const;
		// Whether the call that holds an interval is still on `stack`.
		static bool Holds(const Interval &interval, const ProbeStack &stack);
		void SettleOne(Interval &interval, const ProbeStack &stack);
		void ChargeAll();
		void Start(Interval &interval);
		void Stop(Interval &interval);
		void FinishAt(size_t index, IterationEnd end);
		uint32_t SymbolOf(const ProbeStack &stack, uint32_t level);

		Debugger &Results;
		uint64_t Latency = 0;
		std::vector<Interval> Open;
		// Threads that are running, outermost first.
		std::vector<const void *> Threads;
		std::unordered_map<const void *, uint32_t> Known;
		// The meter every interval measures against. Only ever goes up.
		IterationCost Now;
		ProbeReading Left;
		uint64_t EnteredNanoseconds = 0;
		// Bytes allocated since the last `Leave`.
		uint64_t Growth = 0;
		// Time since the last hook, not yet charged to a function.
		uint64_t Pending = 0;
		// Whether any open interval's thread is running.
		bool Measured = false;
		// Whether `Left` holds a reading to measure from.
		bool Started = false;
	};
}
