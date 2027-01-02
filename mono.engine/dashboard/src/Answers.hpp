#pragma once

// What each address under `api/` answers, as JSON text.
//
// Numbers are rounded to four decimals, and one that nobody knows is `null`. Long lists of
// rows are arrays in a fixed order, which is written beside each function.

#include "History.hpp"
#include "Machine.hpp"
#include "Recorder.hpp"

#include <engine/core/MemoryGraph.hpp>
#include <engine/dashboard/Dashboard.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::dashboard {
	// Who the program is and what it can measure.
	std::string AnswerInfo(const Settings &settings, double upSeconds);

	// `points` holds the columns of `COLUMN_NAMES` after an id.
	std::string AnswerLive(const LiveHistory &live, uint64_t after, const MachineLoad &machine);

	// `frames` holds id, milliseconds, idle, core wait and the card's milliseconds or null.
	std::string AnswerFrames(std::span<const FrameFigures> frames);

	// One frame. `names` holds name and category, `spans` holds name, parent or -1, start,
	// milliseconds, self and flags (1 reported, 2 concurrent). `gpu` is the same for the card.
	std::string AnswerFrame(const RecordedFrame &frame, std::span<const Site> sites, double now);

	// `nodes` holds name, parent or -1, lane, total, self, longest and calls.
	std::string AnswerTree(const MergedTree &tree, std::span<const Site> sites);

	std::string AnswerWorst(
		std::span<const std::shared_ptr<const RecordedFrame>> frames, std::span<const Site> sites, double now
	);

	std::string AnswerThreads(const MachineLoad &machine);

	// @param details The world whose components and systems are wanted, or empty.
	std::string
	AnswerWorlds(std::span<const WorldRow> worlds, const WorldHistory &history, const std::string &details);

	struct MemoryAnswer {
		core::MemoryReading Cpu;
		core::MemoryReading Gpu;
		// Whether the program has a graphics card, and whether its rows are there yet.
		//@{
		bool HasGpu = false;
		bool GpuKnown = false;
		//@}
		GpuFigures Figures;
	};
	// `nodes` holds name, parent or -1, system, bytes, own bytes, count and whether it is counted.
	std::string AnswerMemory(const MemoryAnswer &memory);

	// `sources` holds name, then last, total: uploads, upload bytes, downloads, download bytes,
	// waits, microseconds, then active frames, streak and longest streak.
	std::string AnswerTraffic();

	// `sources` holds name, verdict, hits, visited, changed, active frames, changed frames,
	// streak, longest gap and whether it counts rows.
	std::string AnswerUpdates();

	std::string AnswerCounters(const CounterHistory &counters, double now, double window);
	std::string AnswerLinks(std::span<const LinkRow> links, const LinkHistory &history);
}
