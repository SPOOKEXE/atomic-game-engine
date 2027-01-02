#pragma once

// What one pass over a profiled breakpoint cost, and where that cost went.
//
// Data only. `BreakProfiler.hpp` fills it in from a VM's events, and
// `Debugger` keeps it. Nothing here names a VM.
//
// **Compute time leaves the profiler's own time out.** Every hook reads the
// clock as it starts and as it ends, and what lies between is
// `ProfilerNanoseconds`, and so is the time the readings take. What stays in is
// the VM's way into a hook and out of it. `WallNanoseconds` is the plain clock.
// It holds both, with whatever else ran while the thread was suspended.
//
// @tier L9 · shared

#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::script {

	// What kind of VM object an allocation made.
	//
	// @since v0.28
	enum class ScriptAllocationKind : uint8_t {
		Table,
		String,
		Function,
		Userdata,
		Thread,
		Buffer,
		// Memory an object owns beside itself: table slots and thread stacks.
		Parts,
		Count,
	};

	// The name a report prints for a kind.
	std::string_view AllocationKindName(ScriptAllocationKind kind);

	// What one iteration cost.
	//
	// @since v0.28
	struct IterationCost {
		// Time the VM ran on behalf of this iteration, without the profiler.
		uint64_t ComputeNanoseconds = 0;
		// Clock time from start to end, with suspension and the profiler in it.
		uint64_t WallNanoseconds = 0;
		// Time the profiler and any capture took while this iteration ran.
		uint64_t ProfilerNanoseconds = 0;
		// Calls, returns and loop turns passed. The same on every machine.
		uint64_t Steps = 0;

		// The VM's own heap. Released bytes are whatever the collector freed
		// while this ran, which is often garbage an earlier iteration made.
		//@{
		uint64_t AllocatedBytes = 0;
		uint64_t Allocations = 0;
		uint64_t ReleasedBytes = 0;
		uint64_t Releases = 0;
		// Bytes the VM held as the iteration ended.
		uint64_t LiveBytes = 0;
		std::array<uint64_t, static_cast<size_t>(ScriptAllocationKind::Count)> AllocatedByKind{};
		//@}

		// Collector steps this iteration's allocations paid for. Part of compute.
		//@{
		uint64_t CollectorNanoseconds = 0;
		uint64_t CollectorSteps = 0;
		//@}

		// The engine's heap on this thread, or all zero with `EngineMeasured`
		// false in a build without the heap profiler.
		//@{
		bool EngineMeasured = false;
		uint64_t EngineAllocatedBytes = 0;
		uint64_t EngineAllocations = 0;
		uint64_t EngineReleasedBytes = 0;
		uint64_t EngineReleases = 0;
		//@}
	};

	// One number of an `IterationCost`, named so a table, a chart, an export and
	// a script all list the same ones.
	//
	// @since v0.28
	enum class CostMetric : uint8_t {
		Compute,
		Wall,
		Profiler,
		Collector,
		Steps,
		Allocated,
		Allocations,
		Released,
		Releases,
		Net,
		Live,
		EngineAllocated,
		EngineAllocations,
		EngineReleased,
		EngineReleases,
		Count,
	};

	// How a metric is measured.
	enum class CostUnit : uint8_t { Nanoseconds, Bytes, Number };

	// A metric's names and unit.
	struct CostMetricInfo {
		// Script and export name, such as `AllocatedBytes`.
		std::string_view Name;
		// Column title, such as `allocated`.
		std::string_view Label;
		CostUnit Unit = CostUnit::Number;
		// Whether it needs the engine heap profiler compiled in.
		bool Engine = false;
	};

	// The description of one metric.
	const CostMetricInfo &DescribeMetric(CostMetric metric);

	// One metric of a cost. `Net` may be negative.
	double CostOf(const IterationCost &cost, CostMetric metric);

	// Whether a build measured this metric at all, so a reader prints n/a
	// rather than zero.
	bool CostMeasured(const IterationCost &cost, CostMetric metric);

	// Why an iteration stopped being measured.
	//
	// @since v0.28
	enum class IterationEnd : uint8_t {
		// The line was reached again by the same call.
		NextHit,
		// The span's end line was reached.
		SpanEnd,
		// The function returned first. The last turn of a loop ends this way,
		// so it also holds whatever followed the loop.
		Returned,
		// An error left the function.
		Failed,
		// The breakpoint was removed, the thread was dropped or the run ended.
		Closed,
	};

	// A lower-case word for an end, such as `returned`.
	std::string_view IterationEndName(IterationEnd end);

	// What a flame node stands for.
	enum class FlameNodeKind : uint8_t {
		// A script function.
		Function,
		// An engine or library function a script called.
		Binding,
		// A `debug.profilebegin` label.
		Span,
	};

	// The place a flame node names, shared by every tree of one debugger.
	struct FlameSymbol {
		std::string Source;
		std::string Function;
		// Where the function is defined, or zero.
		int Line = 0;
		FlameNodeKind Kind = FlameNodeKind::Function;

		bool operator==(const FlameSymbol &) const = default;
	};

	// One call path in a flame tree.
	struct FlameNode {
		uint32_t Parent = UINT32_MAX;
		uint32_t FirstChild = UINT32_MAX;
		uint32_t NextSibling = UINT32_MAX;
		// Index into `Debugger::Symbols`.
		uint32_t Symbol = 0;
		uint32_t Calls = 0;
		uint64_t SelfNanoseconds = 0;
		uint64_t SelfAllocatedBytes = 0;
		uint64_t SelfAllocations = 0;
	};

	// The call tree of one iteration, with self time and self allocation on
	// every path. Children stand in the order they were first called.
	//
	// @since v0.28
	class FlameTree {
	  public:
		// Most paths one tree holds. Work below a refused path is charged to
		// the path above it and counted in `Dropped`.
		static constexpr size_t MAXIMUM_NODES = 256;

		// The child of `parent` for a symbol, made on first use.
		//
		// @param parent The node above, or `UINT32_MAX` for a root.
		// @return The child, or `parent` when the tree is full.
		uint32_t Child(uint32_t parent, uint32_t symbol);

		// Adds another tree's costs path by path.
		void Merge(const FlameTree &other);

		// Self plus everything below, per node.
		std::vector<uint64_t> InclusiveNanoseconds() const;
		std::vector<uint64_t> InclusiveBytes() const;

		// Memory this tree holds.
		size_t Bytes() const {
			return Nodes.capacity() * sizeof(FlameNode);
		}

		std::vector<FlameNode> Nodes;
		// Paths refused because the tree was full.
		uint64_t Dropped = 0;
	};

	// The interned places of one debugger's flame trees.
	//
	// @since v0.28
	class FlameSymbols {
	  public:
		// Most places kept. The rest share symbol zero, which is named so.
		static constexpr size_t MAXIMUM_SYMBOLS = 4096;

		FlameSymbols();

		// The index of a place, added when new.
		uint32_t Intern(FlameSymbol symbol);

		// The place at an index.
		const FlameSymbol &At(uint32_t index) const {
			return Places[index < Places.size() ? index : 0];
		}

		size_t Size() const {
			return Places.size();
		}

	  private:
		std::vector<FlameSymbol> Places;
		std::unordered_multimap<size_t, uint32_t> Found;
	};

	// One finished iteration of a profiled breakpoint or span.
	//
	// @since v0.28
	struct ProfiledIteration {
		// Counts finished iterations of this breakpoint from one.
		uint64_t Index = 0;
		// The hit that started it, which names the same capture in the history.
		uint64_t HitIndex = 0;
		// World tick at the start.
		uint64_t Tick = 0;
		// Clock seconds since the debugger's first record.
		double Seconds = 0.0;
		// Which script thread ran it. See `DebugHit::Thread`.
		uint32_t Thread = 0;
		ecs::Entity Instance;
		IterationEnd End = IterationEnd::NextHit;
		// Whether it ran inside another iteration of the same breakpoint, as a
		// recursive call does. Totals leave these out, or they count twice.
		bool Nested = false;
		IterationCost Cost;
		FlameTree Flame;
		// What `Debugger::Record` counted against the byte limit for it.
		size_t HeldBytes = 0;
	};

	// Running sum and range of one metric.
	struct CostStatistic {
		double Total = 0.0;
		double Minimum = std::numeric_limits<double>::infinity();
		double Maximum = -std::numeric_limits<double>::infinity();

		void Add(double value, bool counted) {
			if (counted) Total += value;
			if (value < Minimum) Minimum = value;
			if (value > Maximum) Maximum = value;
		}
	};

	// Everything a breakpoint's iterations have cost, dropped ones included.
	//
	// `Total` leaves nested iterations out. The range covers all of them.
	//
	// @since v0.28
	struct ProfileTotals {
		uint64_t Iterations = 0;
		uint64_t Nested = 0;
		// Iterations never measured, because too many were already open.
		uint64_t Refused = 0;
		std::array<CostStatistic, static_cast<size_t>(CostMetric::Count)> Metrics{};

		void Add(const ProfiledIteration &iteration);
		const CostStatistic &Of(CostMetric metric) const {
			return Metrics[static_cast<size_t>(metric)];
		}
		// Mean of what `Total` sums, or zero.
		double Mean(CostMetric metric) const;
	};
}
