#include <engine/core/HeapProfile.hpp>
#include <engine/core/MemoryGraph.hpp>
#include <engine/core/SystemScope.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <map>
#include <utility>

namespace engine::core {
	uint64_t MemoryReading::CountedBytes() const {
		uint64_t bytes = TotalBytes();
		for (const MemoryNode &node : Nodes)
			if (node.Depth == 1 && !node.Counted) bytes -= std::min(bytes, node.Bytes);
		return bytes;
	}

	uint64_t MemoryReading::SystemBytes(ProfileCategory system) const {
		for (const MemoryNode &node : Nodes)
			if (node.Depth == 1 && node.Counted && node.System == system) return node.Bytes;
		return 0;
	}

	MemoryReading BuildMemoryReading(
		std::string_view whole,
		uint64_t total,
		std::span<const MemoryRow> rows,
		bool precise,
		std::span<const MemoryRow> rest
	) {
		// In the order they were first named. Parents come first here as well.
		std::vector<MemoryNode> made(1);
		made.front().Name = whole;
		std::array<uint32_t, static_cast<size_t>(ProfileCategory::Count)> systems{};
		const auto systemNode = [&](ProfileCategory system) {
			uint32_t &index = systems[static_cast<size_t>(system)];
			if (index == 0) {
				index = static_cast<uint32_t>(made.size());
				made.push_back(
					{.Name = std::string(GetCategoryName(system)), .Parent = 0, .Depth = 1, .System = system}
				);
			}
			return index;
		};

		// The same name twice under one parent is one bar: a system that runs in two phases
		// opened its tags under both.
		std::map<std::pair<uint32_t, std::string_view>, uint32_t> named;
		std::vector<uint32_t> placed(rows.size(), 0);
		for (size_t index = 0; index < rows.size(); index++) {
			const MemoryRow &row = rows[index];
			const ProfileCategory system =
				row.System < ProfileCategory::Count ? row.System : ProfileCategory::Engine;
			uint32_t at = 0;
			if (precise) {
				uint32_t above = row.Parent;
				while (above < index && rows[above].System != row.System)
					above = rows[above].Parent;
				const uint32_t parent = above < index ? placed[above] : systemNode(system);
				const auto [found, added] =
					named.try_emplace({parent, row.Name}, static_cast<uint32_t>(made.size()));
				if (added)
					made.push_back(
						{.Name = row.Name,
						 .Parent = parent,
						 .Depth = made[parent].Depth + 1,
						 .System = system}
					);
				at = found->second;
			} else {
				at = systemNode(system);
			}
			placed[index] = at;
			made[at].SelfBytes += row.Bytes;
			made[at].Count += row.Count;
		}
		for (size_t index = made.size(); index-- > 0;) {
			MemoryNode &node = made[index];
			node.Bytes += node.SelfBytes;
			if (index == 0) break;
			made[node.Parent].Bytes += node.Bytes;
			made[node.Parent].Count += node.Count;
		}
		if (total > made.front().Bytes) {
			const uint64_t uncounted = total - made.front().Bytes;
			const auto bar = static_cast<uint32_t>(made.size());
			made.push_back(
				{.Name = std::string(UNCOUNTED_MEMORY),
				 .Parent = 0,
				 .Depth = 1,
				 .Bytes = uncounted,
				 .SelfBytes = uncounted,
				 .Counted = false}
			);
			for (const MemoryRow &row : rest) {
				if (!precise) break;
				// Read at another moment than the total, so they can be a little more than it.
				const uint64_t bytes = std::min(row.Bytes, made[bar].SelfBytes);
				made[bar].SelfBytes -= bytes;
				made.push_back(
					{.Name = row.Name,
					 .Parent = bar,
					 .Depth = 2,
					 .Bytes = bytes,
					 .SelfBytes = bytes,
					 .Counted = false}
				);
			}
			made.front().Bytes = total;
		}

		// Parents before children, the largest child first and the uncounted rest last.
		std::vector<std::vector<uint32_t>> below(made.size());
		for (uint32_t index = 1; index < made.size(); index++)
			if (made[index].Bytes > 0) below[made[index].Parent].push_back(index);
		MemoryReading reading;
		reading.Precise = precise;
		reading.Nodes.reserve(made.size());
		// Each with the place of its parent in the reading.
		std::vector<std::pair<uint32_t, uint32_t>> open{{0, MemoryRow::NO_PARENT}};
		while (!open.empty()) {
			const auto [from, parent] = open.back();
			open.pop_back();
			const auto at = static_cast<uint32_t>(reading.Nodes.size());
			reading.Nodes.push_back(std::move(made[from]));
			reading.Nodes.back().Parent = parent;
			std::vector<uint32_t> &children = below[from];
			std::sort(children.begin(), children.end(), [&](uint32_t left, uint32_t right) {
				const MemoryNode &a = made[left];
				const MemoryNode &b = made[right];
				if (a.Counted != b.Counted) return a.Counted;
				return a.Bytes != b.Bytes ? a.Bytes > b.Bytes : a.Name < b.Name;
			});
			for (size_t child = children.size(); child-- > 0;)
				open.emplace_back(children[child], at);
		}
		return reading;
	}

	uint32_t HeapTagRows::RowOf(uint32_t tag) {
		if (tag == HeapProfile::ROOT) return MemoryRow::NO_PARENT;
		if (const auto known = Known.find(tag); known != Known.end()) return known->second;
		const HeapNodeView node = HeapProfile::Node(tag);
		// No deeper than `HeapProfile::MAXIMUM_DEPTH`.
		const uint32_t parent = RowOf(node.Parent);
		const auto row = static_cast<uint32_t>(Rows.size());
		Rows.push_back({.Name = std::string(node.Name), .Parent = parent, .System = SystemOfHeapTag(tag)});
		Known.emplace(tag, row);
		return row;
	}

	void AddHeapMemory(std::vector<MemoryRow> &rows) {
		if (!HeapProfile::IsCompiledIn()) return;
		// Read before any row is made, which would be counted into the very figures.
		const HeapTotals totals = HeapProfile::Totals();
		HeapTagRows tags(rows);
		const uint32_t nodes = HeapProfile::NodeCount();
		for (uint32_t tag = 0; tag < nodes; tag++) {
			const HeapNodeView node = HeapProfile::Node(tag);
			if (node.LiveBytes <= 0) continue;
			const auto bytes = static_cast<uint64_t>(node.LiveBytes);
			const auto count = static_cast<uint64_t>(std::max<int64_t>(node.LiveBlocks, 0));
			if (tag == HeapProfile::ROOT) {
				rows.push_back({.Name = "untagged", .Bytes = bytes, .Count = count});
				continue;
			}
			const uint32_t row = tags.RowOf(tag);
			rows[row].Bytes = bytes;
			rows[row].Count = count;
		}
		if (totals.OverheadBytes > 0)
			rows.push_back(
				{.Name = "heap profiler headers", .Bytes = static_cast<uint64_t>(totals.OverheadBytes)}
			);
	}

	std::string FormatMemory(uint64_t bytes) {
		constexpr const char *UNITS[] = {"B", "KiB", "MiB", "GiB", "TiB"};
		auto amount = static_cast<double>(bytes);
		size_t unit = 0;
		while (amount >= 1024.0 && unit + 1 < std::size(UNITS)) {
			amount /= 1024.0;
			unit++;
		}
		char text[32];
		std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.1f %s", amount, UNITS[unit]);
		return text;
	}
}
