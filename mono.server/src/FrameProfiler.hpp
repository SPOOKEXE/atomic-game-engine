#pragma once

// A server's frame graph: the last ten ticks as raw, q50, q90 and max.
//
// The client and Studio draw this. A server prints it to its terminal when one
// is attached, answers for it over the control port, and saves the same Markdown
// report as they do. It covers this process alone: a world held by a child host
// or another machine is that process's to report.
//
// @tier server
// @since v0.28

#include "ProfilerKeys.hpp"

#include <engine/core/FrameWindow.hpp>
#include <engine/world/Universe.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace server {
	class FrameProfiler {
	  public:
		// @param folder Where F1 saves. The programs' own profiles folder when empty.
		explicit FrameProfiler(std::filesystem::path folder = {}) : Folder(std::move(folder)) {}

		// Starts collecting. Asking again changes nothing.
		//
		// @param keys Whether to read Q, E and F1 from the terminal.
		void Start(bool keys);

		bool IsRunning() const {
			return Running;
		}

		// Keeps a finished tick's system times and counters, and does what was
		// typed. Call after `FrameGraph::EndFrame`.
		void AfterTick(engine::world::Universe &worlds);

		// Keeps a heap reading. Call when `HeapProfile` took one.
		void AfterHeapSample();

		// Whichever Q and E chose last.
		engine::core::FrameStatistic Statistic() const {
			return Shown;
		}

		// Saves all four statistics.
		//
		// @param saved   Where it went.
		// @param failure Why not, when it returns false.
		bool Save(std::filesystem::path &saved, std::string &failure) const;

		// Acts on typed bytes, and keeps the start of an unfinished sequence.
		void Type(std::string_view bytes);

	  private:
		void Print() const;

		std::filesystem::path Folder;
		bool Running = false;
		std::unique_ptr<TerminalKeys> Keys;
		std::string Typed;
		engine::core::FrameStatistic Shown = engine::core::FrameStatistic::Raw;
		engine::core::FrameRowWindow Systems;
		engine::core::FrameRowWindow Counters;
		engine::core::HeapWindow Heap;
	};
}
