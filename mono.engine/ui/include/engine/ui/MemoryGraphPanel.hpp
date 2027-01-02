#pragma once

// The memory graphs of the profilers: who holds how much, as a flame graph and a table.
//
// Studio and the client's debug panel draw the same one, for the CPU and for the graphics
// card. The host takes the readings, since only it knows its worlds and scripts, and asks
// `Due` when to.
//
// @tier L12 · client

#include <engine/core/MemoryGraph.hpp>
#include <engine/ui/FlameBars.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ui {
	// What the table is sorted by.
	enum class MemoryOrder : uint8_t { Place, Name, Bytes, SelfBytes, Count };

	// What a memory graph shows, apart from drawing it.
	//
	// @since v0.28
	class MemoryGraphModel {
	  public:
		// Readings kept for the line over time.
		static constexpr size_t HISTORY = 240;

		// Shows a new reading. What was zoomed into stays so, if it is still there.
		void Take(core::MemoryReading reading);

		const core::MemoryReading &Reading() const {
			return Shown;
		}

		// Whether systems are broken down. A reading taken without cannot be, so switching
		// this on shows systems until the next one.
		//@{
		void SetPrecise(bool precise);
		bool IsPrecise() const {
			return Precise;
		}
		//@}

		// Keeps the lines of the table whose name holds this, in any case.
		void SetFilter(std::string filter);
		void SetOrder(MemoryOrder order, bool descending);

		// Makes one node the whole width. The first node is everything.
		void ZoomTo(uint32_t node);
		void ZoomOut();
		uint32_t Zoomed() const {
			return Focus;
		}

		// Laid out for the width: what the zoomed node stands in above it, and its share below.
		const std::vector<FlameBar> &Bars() const {
			return Layout;
		}
		// The nodes the table lists, in order.
		const std::vector<uint32_t> &Lines() const {
			return Table;
		}
		// Whether the lines are in the order of the tree, to be indented by depth.
		bool IsTree() const {
			return Order == MemoryOrder::Place;
		}

		// "Physics / solver", from the system down.
		std::string PathOf(uint32_t node) const;

		// MiB in all at each reading, the oldest first.
		const std::vector<float> &Totals() const {
			return History;
		}
		uint64_t PeakBytes() const {
			return Peak;
		}

	  private:
		void Arrange();
		bool IsShown(uint32_t node) const;

		core::MemoryReading Shown;
		std::vector<std::string> FocusPath;
		std::vector<FlameBar> Layout;
		std::vector<uint32_t> Table;
		std::vector<float> History;
		std::string Filter;
		uint64_t Peak = 0;
		uint32_t Focus = 0;
		MemoryOrder Order = MemoryOrder::Place;
		bool Descending = false;
		bool Precise = false;
	};

	// The wording of one graph. Literals.
	//
	// @since v0.28
	struct MemoryGraphText {
		// What the figures are of.
		const char *Meaning = "";
		// What may be in the part nobody accounts for.
		const char *Uncounted = "";
	};

	// The controls, the bars and the table.
	//
	// @since v0.28
	class MemoryGraphPanel {
	  public:
		// Between two readings.
		static constexpr double INTERVAL_SECONDS = 0.5;

		explicit MemoryGraphPanel(MemoryGraphText text) : Text(text) {}

		// Whether the host should take a reading now. Ask once a frame: it is only ever true
		// after a frame that drew the panel.
		//
		// @param now Seconds on any clock that does not go back.
		bool Due(double now);

		// With what to take it.
		bool IsPrecise() const {
			return Model.IsPrecise();
		}

		// Draws into the open window or tab.
		void Draw();

		MemoryGraphModel Model;
		// Holds what is shown. No reading is due then.
		bool Paused = false;

	  private:
		void DrawBars();
		void DrawTable();
		void DrawHint(uint32_t node) const;

		MemoryGraphText Text;
		std::string FilterText;
		double Next = 0.0;
		bool Drawn = false;
	};
}
