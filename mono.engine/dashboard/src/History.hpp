#pragma once

// What the page draws over time: the live graphs, the worlds, the links and the counters.
//
// Only the page's thread touches these, except `CounterHistory`, which the program's thread
// adds to.

#include "Machine.hpp"
#include "Recorder.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/dashboard/Dashboard.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::dashboard {
	// A figure nobody knows. The page leaves a gap for it.
	inline constexpr float UNKNOWN = std::numeric_limits<float>::quiet_NaN();

	// How fast a total grows, over the last second of readings.
	class Rate {
	  public:
		static constexpr double WINDOW_SECONDS = 1.0;

		// @return Units a second, or `UNKNOWN` before there are two readings. A total that
		//         falls was started again, and so is the rate.
		float Add(double seconds, double total);
		float Value() const {
			return Latest;
		}

	  private:
		struct Reading {
			double Seconds;
			double Total;
		};
		std::deque<Reading> Readings;
		float Latest = UNKNOWN;
	};

	enum class Column : uint8_t {
		Time,
		Fps,
		FrameMedian,
		FrameNinetyFifth,
		FrameLongest,
		Busy,
		Idle,
		CoreWait,
		Unmarked,
		Gpu,
		TickRate,
		TickTime,
		Worlds,
		Entities,
		Heap,
		Resident,
		GpuMemory,
		Allocated,
		WorldMemory,
		ProcessCores,
		MachineLoad,
		Upload,
		Download,
		GpuWait,
		NetworkOut,
		NetworkIn,
		DrawCalls,
		Triangles,
		Count
	};
	inline constexpr size_t COLUMN_COUNT = static_cast<size_t>(Column::Count);

	// What the page calls each column, in their order.
	inline constexpr std::array<std::string_view, COLUMN_COUNT> COLUMN_NAMES{
		"time",		"fps",		"frameMedian", "frame95",	 "frameLongest", "busy",		 "idle",
		"coreWait", "unmarked", "gpu",		   "tickRate",	 "tickTime",	 "worlds",		 "entities",
		"heap",		"resident", "gpuMemory",   "allocated",	 "worldMemory",	 "processCores", "machineLoad",
		"upload",	"download", "gpuWait",	   "networkOut", "networkIn",	 "drawCalls",	 "triangles",
	};

	struct LivePoint {
		LivePoint() {
			Values.fill(UNKNOWN);
		}
		float &operator[](Column column) {
			return Values[static_cast<size_t>(column)];
		}
		float operator[](Column column) const {
			return Values[static_cast<size_t>(column)];
		}

		uint64_t Id = 0;
		std::array<float, COLUMN_COUNT> Values;
	};

	// The last ten minutes, four points a second.
	class LiveHistory {
	  public:
		static constexpr size_t MAXIMUM_POINTS = 2400;

		void Add(LivePoint point);
		// The points after `id`, oldest first. An id from another run gives all of them.
		std::vector<LivePoint> After(uint64_t id) const;
		uint64_t Newest() const {
			return NextId - 1;
		}

	  private:
		std::deque<LivePoint> Points;
		uint64_t NextId = 1;
	};

	// How each world ran over the last minutes. A world that goes takes its history with it.
	class WorldHistory {
	  public:
		static constexpr size_t MAXIMUM_POINTS = 480;

		struct Point {
			float TickRate = UNKNOWN;
			float Milliseconds = 0.0f;
		};
		struct Entry {
			Rate Ticks;
			Rate Dropped;
			std::deque<Point> Points;
			// The newest details, which most samples come without.
			std::vector<ComponentRow> Components;
			std::vector<SystemRow> Systems;
			uint64_t Seen = 0;
		};

		void Add(double seconds, std::vector<WorldRow> &worlds);
		// Null for a world that is not there.
		const Entry *Find(const std::string &name) const;

	  private:
		std::unordered_map<std::string, Entry> Entries;
		uint64_t Round = 0;
	};

	// What each link carries a second.
	class LinkHistory {
	  public:
		struct Entry {
			Rate Sent;
			Rate Received;
			Rate PacketsSent;
			Rate PacketsReceived;
			Rate Lost;
			uint64_t Seen = 0;
		};

		void Add(double seconds, std::span<const LinkRow> links);
		const Entry *Find(const std::string &name) const;

	  private:
		std::unordered_map<std::string, Entry> Entries;
		uint64_t Round = 0;
	};

	// Counters as rates over any part of the last ten minutes.
	class CounterHistory {
	  public:
		static constexpr double SNAPSHOT_SECONDS = 5.0;
		static constexpr double KEPT_SECONDS = 600.0;

		struct Row {
			core::Name Name;
			bool IsTime = false;
			double Total = 0.0;
			uint64_t Samples = 0;
			double PerSecond = 0.0;
			double SamplesPerSecond = 0.0;
		};

		// Counters of one frame, from a program that empties `Metrics`.
		//
		// @threadsafe
		void Keep(std::span<const core::Counter> counters);
		// Remembers the totals when the last time is long enough ago.
		void Tick(double seconds);
		// @param window The part to take rates over, up to the oldest that is kept.
		std::vector<Row> Read(double seconds, double window) const;

	  private:
		struct Total {
			double Value = 0.0;
			uint64_t Samples = 0;
			bool IsTime = false;
		};
		using Totals = std::unordered_map<core::Name, Total>;
		struct Snapshot {
			double Seconds = 0.0;
			Totals Values;
		};

		Totals Now() const;

		mutable std::mutex Guard;
		bool IsKept = false;
		Totals Kept;
		std::deque<Snapshot> Snapshots;
	};
}
