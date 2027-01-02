#include <engine/script/BreakProfile.hpp>

#include <algorithm>
#include <functional>

namespace engine::script {

	std::string_view AllocationKindName(ScriptAllocationKind kind) {
		switch (kind) {
		case ScriptAllocationKind::Table:
			return "table";
		case ScriptAllocationKind::String:
			return "string";
		case ScriptAllocationKind::Function:
			return "function";
		case ScriptAllocationKind::Userdata:
			return "userdata";
		case ScriptAllocationKind::Thread:
			return "thread";
		case ScriptAllocationKind::Buffer:
			return "buffer";
		case ScriptAllocationKind::Parts:
		case ScriptAllocationKind::Count:
			break;
		}
		return "parts";
	}

	const CostMetricInfo &DescribeMetric(CostMetric metric) {
		static constexpr std::array<CostMetricInfo, static_cast<size_t>(CostMetric::Count)> METRICS{{
			{"ComputeNanoseconds", "compute", CostUnit::Nanoseconds, false},
			{"WallNanoseconds", "wall", CostUnit::Nanoseconds, false},
			{"ProfilerNanoseconds", "profiler", CostUnit::Nanoseconds, false},
			{"CollectorNanoseconds", "collector", CostUnit::Nanoseconds, false},
			{"Steps", "steps", CostUnit::Number, false},
			{"AllocatedBytes", "allocated", CostUnit::Bytes, false},
			{"Allocations", "allocations", CostUnit::Number, false},
			{"ReleasedBytes", "released", CostUnit::Bytes, false},
			{"Releases", "releases", CostUnit::Number, false},
			{"NetBytes", "net", CostUnit::Bytes, false},
			{"LiveBytes", "live", CostUnit::Bytes, false},
			{"EngineAllocatedBytes", "engine allocated", CostUnit::Bytes, true},
			{"EngineAllocations", "engine allocations", CostUnit::Number, true},
			{"EngineReleasedBytes", "engine released", CostUnit::Bytes, true},
			{"EngineReleases", "engine releases", CostUnit::Number, true},
		}};
		const auto index = static_cast<size_t>(metric);
		return METRICS[index < METRICS.size() ? index : 0];
	}

	double CostOf(const IterationCost &cost, CostMetric metric) {
		switch (metric) {
		case CostMetric::Compute:
			return static_cast<double>(cost.ComputeNanoseconds);
		case CostMetric::Wall:
			return static_cast<double>(cost.WallNanoseconds);
		case CostMetric::Profiler:
			return static_cast<double>(cost.ProfilerNanoseconds);
		case CostMetric::Collector:
			return static_cast<double>(cost.CollectorNanoseconds);
		case CostMetric::Steps:
			return static_cast<double>(cost.Steps);
		case CostMetric::Allocated:
			return static_cast<double>(cost.AllocatedBytes);
		case CostMetric::Allocations:
			return static_cast<double>(cost.Allocations);
		case CostMetric::Released:
			return static_cast<double>(cost.ReleasedBytes);
		case CostMetric::Releases:
			return static_cast<double>(cost.Releases);
		case CostMetric::Net:
			return static_cast<double>(cost.AllocatedBytes) - static_cast<double>(cost.ReleasedBytes);
		case CostMetric::Live:
			return static_cast<double>(cost.LiveBytes);
		case CostMetric::EngineAllocated:
			return static_cast<double>(cost.EngineAllocatedBytes);
		case CostMetric::EngineAllocations:
			return static_cast<double>(cost.EngineAllocations);
		case CostMetric::EngineReleased:
			return static_cast<double>(cost.EngineReleasedBytes);
		case CostMetric::EngineReleases:
			return static_cast<double>(cost.EngineReleases);
		case CostMetric::Count:
			break;
		}
		return 0.0;
	}

	bool CostMeasured(const IterationCost &cost, CostMetric metric) {
		return cost.EngineMeasured || !DescribeMetric(metric).Engine;
	}

	std::string_view IterationEndName(IterationEnd end) {
		switch (end) {
		case IterationEnd::NextHit:
			return "next hit";
		case IterationEnd::SpanEnd:
			return "span end";
		case IterationEnd::Returned:
			return "returned";
		case IterationEnd::Failed:
			return "failed";
		case IterationEnd::Closed:
			break;
		}
		return "closed";
	}

	uint32_t FlameTree::Child(uint32_t parent, uint32_t symbol) {
		// The first root heads the list of the other roots.
		uint32_t last = UINT32_MAX;
		uint32_t child = parent == UINT32_MAX ? (Nodes.empty() ? UINT32_MAX : 0u) : Nodes[parent].FirstChild;
		while (child != UINT32_MAX) {
			if (Nodes[child].Symbol == symbol) return child;
			last = child;
			child = Nodes[child].NextSibling;
		}
		if (Nodes.size() >= MAXIMUM_NODES) {
			Dropped++;
			return parent == UINT32_MAX ? 0u : parent;
		}
		const auto made = static_cast<uint32_t>(Nodes.size());
		FlameNode node;
		node.Parent = parent;
		node.Symbol = symbol;
		Nodes.push_back(node);
		if (last != UINT32_MAX)
			Nodes[last].NextSibling = made;
		else if (parent != UINT32_MAX)
			Nodes[parent].FirstChild = made;
		return made;
	}

	void FlameTree::Merge(const FlameTree &other) {
		// A parent always stands before its children, so one pass maps them all.
		std::vector<uint32_t> mapped(other.Nodes.size(), UINT32_MAX);
		for (size_t index = 0; index < other.Nodes.size(); index++) {
			const FlameNode &from = other.Nodes[index];
			const uint32_t parent = from.Parent == UINT32_MAX ? UINT32_MAX : mapped[from.Parent];
			mapped[index] = Child(parent, from.Symbol);
			FlameNode &into = Nodes[mapped[index]];
			into.Calls += from.Calls;
			into.SelfNanoseconds += from.SelfNanoseconds;
			into.SelfAllocatedBytes += from.SelfAllocatedBytes;
			into.SelfAllocations += from.SelfAllocations;
		}
		Dropped += other.Dropped;
	}

	namespace {
		std::vector<uint64_t> Inclusive(const std::vector<FlameNode> &nodes, uint64_t FlameNode::*self) {
			std::vector<uint64_t> sums(nodes.size());
			for (size_t index = nodes.size(); index-- > 0;) {
				sums[index] += nodes[index].*self;
				if (nodes[index].Parent != UINT32_MAX) sums[nodes[index].Parent] += sums[index];
			}
			return sums;
		}
	}

	std::vector<uint64_t> FlameTree::InclusiveNanoseconds() const {
		return Inclusive(Nodes, &FlameNode::SelfNanoseconds);
	}

	std::vector<uint64_t> FlameTree::InclusiveBytes() const {
		return Inclusive(Nodes, &FlameNode::SelfAllocatedBytes);
	}

	FlameSymbols::FlameSymbols() {
		Places.push_back({"", "(other)", 0, FlameNodeKind::Function});
	}

	uint32_t FlameSymbols::Intern(FlameSymbol symbol) {
		const size_t hash = std::hash<std::string>{}(symbol.Source) * 31u +
							std::hash<std::string>{}(symbol.Function) * 7u + static_cast<size_t>(symbol.Line);
		const auto [first, last] = Found.equal_range(hash);
		for (auto at = first; at != last; ++at) {
			if (Places[at->second] == symbol) return at->second;
		}
		if (Places.size() >= MAXIMUM_SYMBOLS) return 0;
		const auto index = static_cast<uint32_t>(Places.size());
		Places.push_back(std::move(symbol));
		Found.emplace(hash, index);
		return index;
	}

	void ProfileTotals::Add(const ProfiledIteration &iteration) {
		Iterations++;
		if (iteration.Nested) Nested++;
		for (size_t index = 0; index < Metrics.size(); index++) {
			Metrics[index].Add(CostOf(iteration.Cost, static_cast<CostMetric>(index)), !iteration.Nested);
		}
	}

	double ProfileTotals::Mean(CostMetric metric) const {
		const uint64_t counted = Iterations - Nested;
		return counted == 0 ? 0.0 : Of(metric).Total / static_cast<double>(counted);
	}
}
