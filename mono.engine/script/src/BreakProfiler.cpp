#include <engine/script/BreakProfiler.hpp>

#include <algorithm>
#include <utility>

namespace engine::script {

	namespace {
		// Adds what the meter moved by between two readings.
		void AddDifference(IterationCost &into, const IterationCost &now, const IterationCost &since) {
			into.ComputeNanoseconds += now.ComputeNanoseconds - since.ComputeNanoseconds;
			into.ProfilerNanoseconds += now.ProfilerNanoseconds - since.ProfilerNanoseconds;
			into.Steps += now.Steps - since.Steps;
			into.AllocatedBytes += now.AllocatedBytes - since.AllocatedBytes;
			into.Allocations += now.Allocations - since.Allocations;
			into.ReleasedBytes += now.ReleasedBytes - since.ReleasedBytes;
			into.Releases += now.Releases - since.Releases;
			into.CollectorNanoseconds += now.CollectorNanoseconds - since.CollectorNanoseconds;
			into.CollectorSteps += now.CollectorSteps - since.CollectorSteps;
			into.EngineAllocatedBytes += now.EngineAllocatedBytes - since.EngineAllocatedBytes;
			into.EngineAllocations += now.EngineAllocations - since.EngineAllocations;
			into.EngineReleasedBytes += now.EngineReleasedBytes - since.EngineReleasedBytes;
			into.EngineReleases += now.EngineReleases - since.EngineReleases;
			for (size_t kind = 0; kind < into.AllocatedByKind.size(); kind++)
				into.AllocatedByKind[kind] += now.AllocatedByKind[kind] - since.AllocatedByKind[kind];
		}
	}

	bool BreakProfiler::OnStack(const void *thread) const {
		return std::find(Threads.begin(), Threads.end(), thread) != Threads.end();
	}

	void BreakProfiler::Enter(const ProbeReading &reading) {
		EnteredNanoseconds = reading.Nanoseconds;
		Now.LiveBytes = reading.LiveBytes;
		Now.EngineMeasured = reading.EngineMeasured;
		if (!Started || !Measured) {
			Growth = 0;
			return;
		}
		const uint64_t passed =
			reading.Nanoseconds > Left.Nanoseconds ? reading.Nanoseconds - Left.Nanoseconds : 0;
		const uint64_t reads = std::min(passed, Latency);
		const uint64_t elapsed = passed - reads;
		Now.ProfilerNanoseconds += reads;
		Now.ComputeNanoseconds += elapsed;
		Pending += elapsed;

		// Freed bytes are the growth the heap does not show. Taken from hook to
		// hook, so nothing a hook allocates or frees is counted.
		const uint64_t expected = Left.LiveBytes + Growth;
		if (expected > reading.LiveBytes) Now.ReleasedBytes += expected - reading.LiveBytes;
		Growth = 0;

		Now.EngineAllocatedBytes += reading.EngineAllocatedBytes - Left.EngineAllocatedBytes;
		Now.EngineAllocations += reading.EngineAllocations - Left.EngineAllocations;
		Now.EngineReleasedBytes += reading.EngineReleasedBytes - Left.EngineReleasedBytes;
		Now.EngineReleases += reading.EngineReleases - Left.EngineReleases;
	}

	void BreakProfiler::Leave(const ProbeReading &reading) {
		// Time nobody was running for is nobody's.
		Pending = 0;
		Growth = 0;
		const bool running =
			std::any_of(Open.begin(), Open.end(), [](const Interval &interval) { return interval.Running; });
		if (Measured || running) Now.ProfilerNanoseconds += reading.Nanoseconds - EnteredNanoseconds;
		Measured = running;
		Left = reading;
		Started = true;
	}

	void BreakProfiler::Discount(const ProbeReading &before, const ProbeReading &after) {
		if (!Measured) return;
		const uint64_t spent = after.Nanoseconds - before.Nanoseconds + Latency;
		Now.ProfilerNanoseconds += spent;
		Left.Nanoseconds += spent;
		Left.EngineAllocatedBytes += after.EngineAllocatedBytes - before.EngineAllocatedBytes;
		Left.EngineAllocations += after.EngineAllocations - before.EngineAllocations;
		Left.EngineReleasedBytes += after.EngineReleasedBytes - before.EngineReleasedBytes;
		Left.EngineReleases += after.EngineReleases - before.EngineReleases;
	}

	void BreakProfiler::Start(Interval &interval) {
		if (interval.Running) return;
		interval.Running = true;
		interval.Since = Now;
	}

	void BreakProfiler::Stop(Interval &interval) {
		if (!interval.Running) return;
		interval.Running = false;
		AddDifference(interval.Cost, Now, interval.Since);
	}

	uint32_t BreakProfiler::SymbolOf(const ProbeStack &stack, uint32_t level) {
		const void *key = stack.Key(stack.Frames, level);
		if (const auto found = Known.find(key); found != Known.end()) return found->second;
		const uint32_t symbol = Results.Symbols().Intern(stack.Describe(stack.Frames, level));
		Known.emplace(key, symbol);
		return symbol;
	}

	bool BreakProfiler::Holds(const Interval &interval, const ProbeStack &stack) {
		return interval.Level < stack.Depth && stack.Mark(stack.Frames, interval.Level) == interval.Mark;
	}

	void BreakProfiler::SettleOne(Interval &interval, const ProbeStack &stack) {
		if (stack.Depth == 0) return;
		const void *top = stack.Key(stack.Frames, stack.Depth - 1);
		if (interval.SettledThread == stack.Thread && interval.SettledDepth == stack.Depth &&
			interval.SettledKey == top) {
			return;
		}
		interval.SettledThread = stack.Thread;
		interval.SettledDepth = stack.Depth;
		interval.SettledKey = top;

		std::vector<Step> &path = interval.Path;
		const bool own = stack.Thread == interval.Thread;
		uint32_t level = own ? interval.Level : 0;
		// Another thread's frames follow the ones that started it.
		size_t at = 0;
		if (!own) {
			while (at < path.size() && path[at].Thread != stack.Thread)
				at++;
		}

		for (; level < stack.Depth && at < MAXIMUM_PATH; level++) {
			// A label belongs to the function that opened it, one level up.
			while (at < path.size() && path[at].Key == nullptr && path[at].Thread == stack.Thread)
				at++;
			const void *key = stack.Key(stack.Frames, level);
			if (at < path.size() && path[at].Thread == stack.Thread && path[at].Level == level &&
				path[at].Key == key) {
				at++;
				continue;
			}
			path.resize(at);
			const uint32_t parent = path.empty() ? UINT32_MAX : path.back().Node;
			const uint32_t node = interval.Flame.Child(parent, SymbolOf(stack, level));
			interval.Flame.Nodes[node].Calls++;
			path.push_back({stack.Thread, key, level, node});
			at++;
		}
		// Labels the innermost function holds open stay.
		while (at < path.size() && path[at].Key == nullptr && path[at].Thread == stack.Thread &&
			   path[at].Level + 1 == stack.Depth) {
			at++;
		}
		path.resize(std::min(at, path.size()));
	}

	void BreakProfiler::Settle(const ProbeStack &stack) {
		for (Interval &interval : Open) {
			if (interval.Running) SettleOne(interval, stack);
		}
	}

	void BreakProfiler::ChargeAll() {
		if (Pending == 0) return;
		for (Interval &interval : Open) {
			if (interval.Running && !interval.Path.empty())
				interval.Flame.Nodes[interval.Path.back().Node].SelfNanoseconds += Pending;
		}
		Pending = 0;
	}

	void BreakProfiler::Allocated(uint64_t bytes, bool made, ScriptAllocationKind kind) {
		if (!Measured) return;
		Growth += bytes;
		Now.AllocatedBytes += bytes;
		Now.AllocatedByKind[static_cast<size_t>(kind)] += bytes;
		if (made) Now.Allocations++;
		for (Interval &interval : Open) {
			if (!interval.Running || interval.Path.empty()) continue;
			FlameNode &node = interval.Flame.Nodes[interval.Path.back().Node];
			node.SelfAllocatedBytes += bytes;
			if (made) node.SelfAllocations++;
		}
	}

	bool BreakProfiler::Begin(const ProbeStart &start, const ProbeStack &stack) {
		if (Open.size() >= MAXIMUM_OPEN || stack.Depth == 0) {
			Results.RefuseProfile(start.Breakpoint);
			return false;
		}
		if (!OnStack(stack.Thread)) Threads.push_back(stack.Thread);

		Interval interval;
		interval.Start = start;
		interval.Thread = stack.Thread;
		interval.Level = stack.Depth - 1;
		interval.Mark = stack.Mark(stack.Frames, interval.Level);
		interval.Began = EnteredNanoseconds;
		interval.Nested = std::any_of(Open.begin(), Open.end(), [&](const Interval &other) {
			return other.Running && other.Start.Breakpoint == start.Breakpoint;
		});
		// Room up front, so following a call rarely allocates between two
		// readings of the engine's heap.
		interval.Flame.Nodes.reserve(16);
		interval.Path.reserve(16);
		SettleOne(interval, stack);
		Start(interval);
		Open.push_back(std::move(interval));
		return true;
	}

	void BreakProfiler::FinishAt(size_t index, IterationEnd end) {
		Interval interval = std::move(Open[index]);
		Open.erase(Open.begin() + static_cast<ptrdiff_t>(index));
		Stop(interval);

		ProfiledIteration iteration;
		iteration.HitIndex = interval.Start.HitIndex;
		iteration.Tick = interval.Start.Tick;
		iteration.Seconds = interval.Start.Seconds;
		iteration.Thread = interval.Start.Thread;
		iteration.Instance = interval.Start.Instance;
		iteration.End = end;
		iteration.Nested = interval.Nested;
		iteration.Cost = interval.Cost;
		iteration.Cost.WallNanoseconds = EnteredNanoseconds - interval.Began;
		iteration.Cost.LiveBytes = Now.LiveBytes;
		iteration.Cost.EngineMeasured = Now.EngineMeasured;
		iteration.Flame = std::move(interval.Flame);
		iteration.Flame.Nodes.shrink_to_fit();
		Results.Record(interval.Start.Breakpoint, std::move(iteration));
	}

	bool BreakProfiler::Finish(uint64_t breakpoint, const ProbeStack &stack, IterationEnd end) {
		// The newest interval this very call holds. A span whose end line sits in
		// another function ends the newest one this thread holds.
		size_t found = Open.size();
		for (size_t index = Open.size(); index-- > 0;) {
			const Interval &interval = Open[index];
			if (interval.Start.Breakpoint != breakpoint || interval.Thread != stack.Thread) continue;
			if (interval.Level + 1 == stack.Depth && Holds(interval, stack)) {
				found = index;
				break;
			}
			if (end == IterationEnd::SpanEnd && found == Open.size()) found = index;
		}
		if (found == Open.size()) return false;
		FinishAt(found, end);
		return true;
	}

	void BreakProfiler::Arrive(const ProbeStack &stack) {
		// A call that is gone without having returned was left by an error.
		for (size_t index = Open.size(); index-- > 0;) {
			if (Open[index].Thread == stack.Thread && !Holds(Open[index], stack)) {
				if (Open[index].Running && !Open[index].Path.empty())
					Open[index].Flame.Nodes[Open[index].Path.back().Node].SelfNanoseconds += Pending;
				FinishAt(index, IterationEnd::Failed);
			}
		}
		Settle(stack);
		ChargeAll();
	}

	void BreakProfiler::Safepoint(const ProbeStack &stack, bool returning) {
		Now.Steps++;
		if (returning)
			Leaving(stack);
		else
			Arrive(stack);
	}

	void BreakProfiler::Leaving(const ProbeStack &stack) {
		Arrive(stack);

		for (size_t index = Open.size(); index-- > 0;) {
			Interval &interval = Open[index];
			if (interval.Thread == stack.Thread && interval.Level + 1 == stack.Depth) {
				FinishAt(index, IterationEnd::Returned);
				continue;
			}
			if (!interval.Running || stack.Depth == 0) continue;
			// What runs next belongs to whoever called this function.
			std::vector<Step> &path = interval.Path;
			while (path.size() > 1 && path.back().Thread == stack.Thread &&
				   path.back().Level + 1 >= stack.Depth) {
				path.pop_back();
			}
			interval.SettledThread = nullptr;
		}
	}

	void BreakProfiler::Call(const ProbeStack &stack) {
		ChargeAll();
		Settle(stack);
	}

	void BreakProfiler::LabelBegin(const ProbeStack &stack, std::string_view label) {
		if (stack.Depth == 0) return;
		Settle(stack);
		ChargeAll();
		const uint32_t symbol = Results.Symbols().Intern({"", std::string(label), 0, FlameNodeKind::Span});
		for (Interval &interval : Open) {
			if (!interval.Running || interval.Path.empty() || interval.Path.size() >= MAXIMUM_PATH) continue;
			const uint32_t node = interval.Flame.Child(interval.Path.back().Node, symbol);
			interval.Flame.Nodes[node].Calls++;
			interval.Path.push_back({stack.Thread, nullptr, stack.Depth - 1, node});
		}
	}

	void BreakProfiler::LabelEnd(const ProbeStack &stack) {
		Settle(stack);
		ChargeAll();
		for (Interval &interval : Open) {
			std::vector<Step> &path = interval.Path;
			for (size_t index = path.size(); index-- > 0;) {
				if (path[index].Key != nullptr || path[index].Thread != stack.Thread) continue;
				path.resize(index);
				interval.SettledThread = nullptr;
				break;
			}
		}
	}

	void BreakProfiler::Resumed(const void *thread) {
		ChargeAll();
		Threads.push_back(thread);
		for (Interval &interval : Open) {
			if (interval.Thread == thread) Start(interval);
		}
	}

	void BreakProfiler::Suspended(const void *thread, bool finished, bool failed) {
		ChargeAll();
		if (finished) {
			for (size_t index = Open.size(); index-- > 0;) {
				if (Open[index].Thread == thread)
					FinishAt(index, failed ? IterationEnd::Failed : IterationEnd::Returned);
			}
		}
		const auto found = std::find(Threads.rbegin(), Threads.rend(), thread);
		if (found != Threads.rend()) Threads.erase(std::prev(found.base()), Threads.end());

		for (Interval &interval : Open) {
			if (interval.Running && !OnStack(interval.Thread)) {
				Stop(interval);
				continue;
			}
			// The path back to whoever started this thread.
			std::vector<Step> &path = interval.Path;
			if (interval.Thread == thread) continue;
			const auto first = std::find_if(path.begin(), path.end(), [&](const Step &step) {
				return step.Thread == thread;
			});
			if (first != path.end()) {
				path.erase(first, path.end());
				interval.SettledThread = nullptr;
			}
		}
	}

	void BreakProfiler::Dropped(const void *thread) {
		for (size_t index = Open.size(); index-- > 0;) {
			if (Open[index].Thread == thread) FinishAt(index, IterationEnd::Closed);
		}
		std::erase(Threads, thread);
	}

	void BreakProfiler::CloseStale() {
		for (size_t index = Open.size(); index-- > 0;) {
			const Breakpoint *point = Results.Find(Open[index].Start.Breakpoint);
			if (point == nullptr || !point->Enabled || !Has(point->Action, BreakAction::Profile))
				FinishAt(index, IterationEnd::Closed);
		}
	}

	void BreakProfiler::CloseAll() {
		ChargeAll();
		while (!Open.empty())
			FinishAt(Open.size() - 1, IterationEnd::Closed);
		Threads.clear();
	}
}
