#pragma once

// The page `/work` answers with: what processing content cost this origin.
//
// The writer and the reader are one file, because Studio reads what an origin
// writes and two spellings of a format drift apart. Times stay in the origin's
// own clock, and `now` on every page is what a reader measures them against.
//
//     work 1
//     run <hex>            another run means a restart, so a reader starts over
//     now <ns>
//     from <ns>            pieces that ended at or before this are not kept
//     next <sequence>      the cursor to ask with next
//     more                 only when there is more than this page holds
//     open <start> <stage> <name>
//     memory <sequence> <at> <bytes>
//     piece <sequence> <start> <end> <cpu> <gpu> <in> <out> <stage> <name>
//
// @tier shared

#include <engine/assets/WorkLog.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace cdn {

	// The most pieces and memory readings one page carries, for the writer and
	// for what the reader believes.
	//
	// @since v0.28
	inline constexpr size_t WORK_PAGE_ENTRIES = 1024;

	// Writes a page. A line break inside a name is written as `?`.
	//
	// @since v0.28
	std::string WriteWorkPage(const engine::assets::WorkPage &page);

	// Reads a page an origin sent, trusting none of it.
	//
	// @param text The body.
	// @return The page, or nothing when any line this version knows is damaged.
	//         A line of a newer origin is skipped, and a stage of one reads as
	//         `Unknown`.
	// @since v0.28
	std::optional<engine::assets::WorkPage> ReadWorkPage(std::string_view text);
}
