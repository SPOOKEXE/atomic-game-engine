#pragma once

// How busy the machine, this process and each of its threads are.
//
// Read from `/proc`, which only Linux has. Anywhere else the files are not there, every
// answer is empty and the page leaves those graphs out. That is one path for every platform
// and no operating system's name in the code.

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::dashboard {
	struct ThreadLoad {
		uint32_t Id = 0;
		std::string Name;
		int Core = -1;
		// Shares of the time since the reading before.
		//@{
		float Running = 0.0f;
		// Ready to run while every core was busy with others.
		float Waiting = 0.0f;
		//@}
		float WakesPerSecond = 0.0f;
	};

	struct MachineLoad {
		// Of each core, by all programs, 0 to 1.
		std::vector<float> Cores;
		// Of all cores together, or negative when nobody says.
		float Whole = -1.0f;
		// How many cores this process kept busy, or negative.
		float ProcessCores = -1.0f;
		std::vector<ThreadLoad> Threads;
	};

	// Turns counters that only grow into shares of the time between two readings.
	class Machine {
	  public:
		// @param root Where the files are, for a test.
		explicit Machine(std::string root = "/proc") : Root(std::move(root)) {}

		// @param seconds Now, on any clock that only goes forward.
		MachineLoad Read(double seconds);

	  private:
		struct CoreTimes {
			uint64_t Busy = 0;
			uint64_t All = 0;
		};
		struct ThreadTimes {
			uint64_t Running = 0;
			uint64_t Waiting = 0;
			uint64_t Wakes = 0;
		};

		std::string Root;
		double LastSeconds = 0.0;
		CoreTimes LastWhole;
		std::vector<CoreTimes> LastCores;
		std::unordered_map<uint32_t, ThreadTimes> LastThreads;
	};
}
