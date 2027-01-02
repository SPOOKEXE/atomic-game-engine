#pragma once

// What a program holds in memory, as a tree of systems and what is inside them.
//
// Whoever holds memory writes `MemoryRow`s: what is held, how much, and for which system.
// `BuildMemoryReading` turns them into the tree a memory graph draws, where a bar is as wide
// as what it and everything below it holds. It works on rows alone, so the CPU's heap and
// the graphics card's resources make the same kind of tree.
//
// @tier L0 · shared

#include <engine/core/FrameGraph.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::core {
	// One thing that holds memory, or a name that others stand under.
	//
	// @since v0.28
	struct MemoryRow {
		static constexpr uint32_t NO_PARENT = UINT32_MAX;

		std::string Name;
		// An earlier row this one stands under. A row under one of another system stands
		// under the nearest of its own instead.
		uint32_t Parent = NO_PARENT;
		// Whose memory it is.
		ProfileCategory System = ProfileCategory::Engine;
		// What it holds itself, without the rows below it.
		//@{
		uint64_t Bytes = 0;
		uint64_t Count = 0;
		//@}
	};

	// One bar of a memory graph.
	//
	// @since v0.28
	struct MemoryNode {
		std::string Name;
		// An earlier node, or `MemoryRow::NO_PARENT` for the whole.
		uint32_t Parent = MemoryRow::NO_PARENT;
		// 0 for the whole, 1 for a system.
		uint32_t Depth = 0;
		ProfileCategory System = ProfileCategory::Engine;
		// With and without the nodes below it.
		//@{
		uint64_t Bytes = 0;
		uint64_t SelfBytes = 0;
		//@}
		// Blocks or resources, those below it included.
		uint64_t Count = 0;
		// Whether anybody said what this is. False for the rest of a process that no row
		// accounts for.
		bool Counted = true;
	};

	// The tree at one moment, parents before children and the largest child first.
	//
	// @since v0.28
	struct MemoryReading {
		// Empty before the first reading. Otherwise the first node is the whole.
		std::vector<MemoryNode> Nodes;
		// Whether there is more than one bar to a system.
		bool Precise = false;

		uint64_t TotalBytes() const {
			return Nodes.empty() ? 0 : Nodes.front().Bytes;
		}
		// Without what no row accounts for.
		uint64_t CountedBytes() const;
		// What each system holds.
		uint64_t SystemBytes(ProfileCategory system) const;
	};

	// The name of the bar for what no row accounts for.
	inline constexpr std::string_view UNCOUNTED_MEMORY = "not counted";

	// @param whole   What the first bar is called.
	// @param total   What the program holds in all, if that is known from elsewhere, or 0. What
	//                is more than the rows becomes a bar of its own.
	// @param precise Whether systems are broken down. Otherwise each is one bar.
	// @param rest    Names and bytes of what is known to be in `total` and in no row. In a
	//                precise reading they stand under the bar for what is not counted.
	// @since v0.28
	MemoryReading BuildMemoryReading(
		std::string_view whole,
		uint64_t total,
		std::span<const MemoryRow> rows,
		bool precise,
		std::span<const MemoryRow> rest = {}
	);

	// Adds rows for heap tags, with the tags they were opened in above them.
	//
	// @since v0.28
	class HeapTagRows {
	  public:
		explicit HeapTagRows(std::vector<MemoryRow> &rows) : Rows(rows) {}

		// The row of a tag, added with zero bytes when it is new. The root is `NO_PARENT`.
		uint32_t RowOf(uint32_t tag);

	  private:
		std::vector<MemoryRow> &Rows;
		std::unordered_map<uint32_t, uint32_t> Known;
	};

	// Adds what every heap tag holds now, and what the profiler's own headers take. Nothing
	// without the allocator hooks.
	//
	// @since v0.28
	void AddHeapMemory(std::vector<MemoryRow> &rows);

	// "12.3 MiB".
	//
	// @since v0.28
	std::string FormatMemory(uint64_t bytes);
}
