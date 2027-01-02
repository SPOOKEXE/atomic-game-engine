#include <algorithm>
#include <cctype>
#include <cstdio>
#include <studio/BreakpointView.hpp>
#include <utility>

namespace studio {

	using engine::script::BreakHistory;
	using engine::script::Breakpoint;
	using engine::script::BreakpointHost;
	using engine::script::Debugger;
	using engine::script::DebugRun;
	using engine::script::FlameNode;
	using engine::script::FlameTree;

	std::string_view ToggleBreakpoint(
		BreakpointHost &host, const std::string &source, int line, engine::script::BreakAction action
	) {
		if (host.Remove(source, line)) return {};
		if (const std::string_view refused = engine::script::BreakpointsRefused(source); !refused.empty())
			return refused;
		Breakpoint point;
		point.Source = source;
		point.Line = line;
		point.Action = action;
		if (!host.Add(point)) return "there are too many breakpoints";
		return {};
	}

	void EndedRuns::Keep(std::string world, uint64_t identity, Debugger seen) {
		const bool recorded = std::ranges::any_of(seen.Histories(), [](const auto &entry) {
			const BreakHistory &history = entry.second;
			return !history.Captures.empty() || history.Totals.Iterations > 0;
		});
		if (!recorded) return;
		std::erase_if(Kept, [&](const std::unique_ptr<Entry> &entry) { return entry->World == world; });
		if (Kept.size() >= MAXIMUM_RUNS) Kept.pop_back();
		Kept.insert(
			Kept.begin(), std::make_unique<Entry>(Entry{std::move(world), identity, std::move(seen)})
		);
	}

	std::vector<DebugRun> EndedRuns::Runs() const {
		std::vector<DebugRun> runs;
		for (const std::unique_ptr<Entry> &entry : Kept)
			runs.push_back({entry->World, entry->Identity, true, &entry->Seen});
		return runs;
	}

	std::vector<BreakpointGroup>
	GroupBreakpoints(std::span<const Breakpoint> points, std::string_view filter) {
		const auto lower = [](char letter) {
			return static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
		};
		const auto matches = [&](std::string_view source) {
			return std::search(
					   source.begin(),
					   source.end(),
					   filter.begin(),
					   filter.end(),
					   [&](char left, char right) { return lower(left) == lower(right); }
				   ) != source.end();
		};
		std::vector<const Breakpoint *> kept;
		for (const Breakpoint &point : points) {
			if (filter.empty() || matches(point.Source)) kept.push_back(&point);
		}
		std::ranges::sort(kept, [](const Breakpoint *left, const Breakpoint *right) {
			if (left->Source != right->Source) return left->Source < right->Source;
			if (left->Line != right->Line) return left->Line < right->Line;
			return left->EndLine < right->EndLine;
		});
		std::vector<BreakpointGroup> groups;
		for (const Breakpoint *point : kept) {
			if (groups.empty() || groups.back().Source != point->Source)
				groups.push_back({point->Source, {}});
			groups.back().Points.push_back(point);
		}
		return groups;
	}

	std::string ShortValue(const engine::script::DebugLocal &value) {
		constexpr size_t LONG = 12;
		if (value.Kind != engine::script::DebugValueKind::Number || value.Value.size() <= LONG ||
			value.Value.find('.') == std::string::npos) {
			return value.Value;
		}
		char text[32];
		std::snprintf(text, sizeof(text), "%.9g", value.Number);
		// A clock time would turn into an exponent and lose its seconds.
		const bool exponent = std::string_view(text).find('e') != std::string_view::npos;
		return exponent ? value.Value : text;
	}

	std::vector<FlameBar> LayoutFlame(const FlameTree &tree, FlameValue value, float minimum) {
		const std::vector<uint64_t> costs =
			value == FlameValue::Time ? tree.InclusiveNanoseconds() : tree.InclusiveBytes();
		uint64_t total = 0;
		for (size_t index = 0; index < costs.size(); index++) {
			if (tree.Nodes[index].Parent == UINT32_MAX) total += costs[index];
		}
		std::vector<FlameBar> bars;
		if (total == 0) return bars;

		// Where the next child of each node starts, and its row. A node that was
		// left out keeps a depth of `HIDDEN`, and so do its children.
		constexpr uint32_t HIDDEN = UINT32_MAX;
		std::vector<double> next(costs.size());
		std::vector<uint32_t> depth(costs.size(), HIDDEN);
		double nextRoot = 0.0;
		for (size_t index = 0; index < costs.size(); index++) {
			const uint32_t parent = tree.Nodes[index].Parent;
			if (parent != UINT32_MAX && depth[parent] == HIDDEN) continue;
			const double width = static_cast<double>(costs[index]) / static_cast<double>(total);
			double &left = parent == UINT32_MAX ? nextRoot : next[parent];
			next[index] = left;
			left += width;
			if (width < static_cast<double>(minimum)) continue;
			depth[index] = parent == UINT32_MAX ? 0 : depth[parent] + 1;
			bars.push_back(
				{static_cast<uint32_t>(index),
				 depth[index],
				 static_cast<float>(next[index]),
				 static_cast<float>(width)}
			);
		}
		return bars;
	}
}
