#include "Machine.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace engine::dashboard {
	namespace {
		// The name of a thread, and the core it last ran on.
		//
		// `stat` is one line, and the name in it stands in brackets and may hold any byte, so
		// everything is counted from the last closing one.
		void ReadThreadLine(const std::string &path, ThreadLoad &thread) {
			std::ifstream file(path);
			std::string line;
			if (!std::getline(file, line)) return;
			const size_t opened = line.find('(');
			const size_t closed = line.rfind(')');
			if (opened == std::string::npos || closed == std::string::npos || closed < opened) return;
			thread.Name = line.substr(opened + 1, closed - opened - 1);
			std::istringstream rest(line.substr(closed + 1));
			// The core is field 39, and the first after the name is field 3.
			constexpr int FIELDS_BEFORE_CORE = 36;
			std::string skipped;
			for (int field = 0; field < FIELDS_BEFORE_CORE; field++)
				rest >> skipped;
			if (int core = 0; rest >> core) thread.Core = core;
		}
	}

	MachineLoad Machine::Read(double seconds) {
		MachineLoad load;
		const double elapsed = seconds - LastSeconds;
		const bool compares = LastSeconds > 0.0 && elapsed > 0.0;
		LastSeconds = seconds;

		std::ifstream machine(Root + "/stat");
		std::string line;
		size_t core = 0;
		// The first line is all cores together, one for each core follows.
		for (bool whole = true; std::getline(machine, line) && line.starts_with("cpu"); whole = false) {
			std::istringstream fields(line);
			std::string name;
			fields >> name;
			CoreTimes now;
			// user, nice, system, idle, iowait, irq, softirq, steal. What follows is counted
			// in the first two already.
			for (int field = 0; field < 8; field++) {
				uint64_t ticks = 0;
				if (!(fields >> ticks)) break;
				now.All += ticks;
				if (field != 3 && field != 4) now.Busy += ticks;
			}
			if (!whole && LastCores.size() <= core) LastCores.resize(core + 1);
			CoreTimes &before = whole ? LastWhole : LastCores[core];
			// The kernel's idle figures can step back a little.
			const uint64_t all = now.All > before.All ? now.All - before.All : 0;
			const uint64_t busy = now.Busy > before.Busy ? now.Busy - before.Busy : 0;
			const float share =
				all > 0 ? std::min(1.0f, static_cast<float>(busy) / static_cast<float>(all)) : 0.0f;
			before = now;
			if (whole) {
				if (compares) load.Whole = share;
				continue;
			}
			load.Cores.push_back(compares ? share : 0.0f);
			core++;
		}

		std::error_code failure;
		std::filesystem::directory_iterator threads(Root + "/self/task", failure);
		if (failure) return load;
		std::unordered_map<uint32_t, ThreadTimes> seen;
		double running = 0.0;
		const double nanoseconds = elapsed * 1e9;
		for (const std::filesystem::directory_iterator end; threads != end; threads.increment(failure)) {
			const std::string folder = threads->path().string();
			const std::string number = threads->path().filename().string();
			ThreadLoad thread;
			const char *last = number.data() + number.size();
			if (std::from_chars(number.data(), last, thread.Id).ptr != last) continue;
			ThreadTimes now;
			// A thread may end between the listing and here.
			std::ifstream times(folder + "/schedstat");
			if (!(times >> now.Running >> now.Waiting >> now.Wakes)) continue;
			ReadThreadLine(folder + "/stat", thread);
			const auto before = LastThreads.find(thread.Id);
			if (compares && before != LastThreads.end()) {
				const ThreadTimes &then = before->second;
				const auto share = [&](uint64_t from, uint64_t to) {
					return to > from ? static_cast<float>(static_cast<double>(to - from) / nanoseconds)
									 : 0.0f;
				};
				thread.Running = share(then.Running, now.Running);
				thread.Waiting = share(then.Waiting, now.Waiting);
				thread.WakesPerSecond =
					static_cast<float>(static_cast<double>(now.Wakes - then.Wakes) / elapsed);
				running += thread.Running;
			}
			seen.emplace(thread.Id, now);
			load.Threads.push_back(std::move(thread));
			if (failure) break;
		}
		LastThreads = std::move(seen);
		if (compares && !load.Threads.empty()) load.ProcessCores = static_cast<float>(running);
		return load;
	}
}
