#pragma once

// arch-waiver public-header: forward studio API. Debugger tooling and the panel
// tests read the breakpoint panels' rules here without drawing them.
//
// What the breakpoint panels do, apart from drawing it.
//
// @tier L13 · client

#include <engine/script/BreakpointHost.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace studio {

	// Takes the breakpoint on a line away, or adds one with `action`. A span that
	// starts there is left alone.
	//
	// @return Why the script cannot carry one, or an empty view.
	// @since v0.28
	std::string_view ToggleBreakpoint(
		engine::script::BreakpointHost &host,
		const std::string &source,
		int line,
		engine::script::BreakAction action
	);

	// The debuggers of runs that are over, so a history can be read after Stop.
	//
	// One per world name, and the newest few worlds. A run that recorded nothing
	// is not kept, so it does not take an earlier history away.
	//
	// @since v0.28
	class EndedRuns {
	  public:
		static constexpr size_t MAXIMUM_RUNS = 4;

		// Keeps what a run saw.
		//
		// @param world    The world's name, with its side.
		// @param identity The runtime's identity.
		void Keep(std::string world, uint64_t identity, engine::script::Debugger seen);

		// The kept runs, newest first, marked as ended.
		std::vector<engine::script::DebugRun> Runs() const;

	  private:
		struct Entry {
			std::string World;
			uint64_t Identity = 0;
			engine::script::Debugger Seen;
		};
		// Each on its own, so a borrowed debugger stays where it is.
		std::vector<std::unique_ptr<Entry>> Kept;
	};

	// One script's breakpoints, by line.
	//
	// @since v0.28
	struct BreakpointGroup {
		std::string_view Source;
		std::vector<const engine::script::Breakpoint *> Points;
	};

	// The breakpoints by script, in the order of their names.
	//
	// @param points Borrowed.
	// @param filter Part of a script's path, in any case. Empty keeps them all.
	// @since v0.28
	std::vector<BreakpointGroup>
	GroupBreakpoints(std::span<const engine::script::Breakpoint> points, std::string_view filter);

	// A captured value as a narrow cell shows it. A long fraction is rounded to
	// nine digits, and everything else is as it was captured.
	//
	// @since v0.28
	std::string ShortValue(const engine::script::DebugLocal &value);

	// Which cost a flame graph's widths stand for.
	enum class FlameValue : uint8_t { Time, Allocated };

	// One bar of a flame graph, in fractions of the graph's width.
	//
	// @since v0.28
	struct FlameBar {
		// Index into the tree it came from.
		uint32_t Node = 0;
		uint32_t Depth = 0;
		float Left = 0.0f;
		float Width = 0.0f;
	};

	// Lays a flame tree out, parents before children. Children fill their
	// parent from its left in the order they first ran, and what is left of it is
	// its own cost.
	//
	// @param tree    The tree.
	// @param value   What a width stands for.
	// @param minimum Bars narrower than this are left out, with all under them.
	// @return Nothing when the tree costs nothing.
	// @since v0.28
	std::vector<FlameBar>
	LayoutFlame(const engine::script::FlameTree &tree, FlameValue value, float minimum = 0.0005f);
}
