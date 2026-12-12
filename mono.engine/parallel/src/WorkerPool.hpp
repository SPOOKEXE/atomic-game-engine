#pragma once

// What the worker threads in `Jobs.cpp` and the task queue in `Tasks.cpp` know
// about each other. A batch always goes first: a worker looks at side work only
// when no `Jobs::For` or `Jobs::ForWorkers` named it.

#include <atomic>
#include <cstdint>

namespace engine::parallel::pool {

	// Counts a worker reads before it sleeps. Each is raised before anybody is
	// woken and lowered by whoever takes the work, all sequentially consistent,
	// so a worker either sees the count or is seen asleep.
	struct alignas(64) SideWork {
		// Open batches that still have ranges to hand out.
		std::atomic<uint32_t> Batches{0};
		// Ready tasks by lane.
		std::atomic<uint32_t> Frame{0};
		std::atomic<uint32_t> Background{0};
		// Paused tasks with nobody watching the clock for them.
		std::atomic<uint32_t> UnwatchedPauses{0};
	};

	// Never destroyed: a worker may read it until the process ends.
	SideWork &Side();

	// --- what the task queue asks of the workers ---

	// Whether a worker can be expected to run a task. False with no pool and
	// under `SetForceSerialCompute`, when whoever joins or polls runs it.
	bool WorkersTakeTasks();

	// Wakes one sleeping worker that can run the lane, if there is one.
	void WakeForFrameTask();
	void WakeForBackgroundTask();

	// --- what a worker asks of the task queue ---

	// Runs one slice of one ready task, frame lane first. With `background` and
	// nothing ready it watches the clock for paused tasks instead, until one is
	// due or `stopping` is set. Returns false when there was nothing to do.
	bool RunReadyTask(bool background, const std::atomic<bool> &stopping);

	// Ends the clock watch so its worker can stop or take other work.
	void InterruptClockWatch();
}
