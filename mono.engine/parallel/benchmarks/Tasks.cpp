// What a resumable task costs, and what it buys when work has to wait.
//
// The first three rows are the price: starting a task, continuing one, and
// waking one from another thread's data. The rest come in pairs that do the same
// work, once with threads blocked or joined and once with tasks, and the figure
// to read is the ratio between the two rows of a pair.

#include <engine/core/Clock.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/testing/Bench.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.parallel.bench.tasks")

using engine::parallel::Arrival;
using engine::parallel::Jobs;
using engine::parallel::Pause;
using engine::parallel::Task;
using engine::parallel::TaskScope;
using engine::parallel::Yield;
using engine::testing::Consume;

namespace tasks_bench {
	// The suites of this binary share one pool and each leaves it full size.
	void FullPool() {
		Jobs::Start(0);
	}

	// Busy work of a known length.
	void Compute(std::chrono::microseconds length) {
		const uint64_t until =
			engine::core::Clock::Nanoseconds() +
			static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(length).count());
		while (engine::core::Clock::Nanoseconds() < until)
			Consume(until);
	}

	// Half the work, a millisecond until the data is there, the other half.
	constexpr size_t LOADS = 256;
	constexpr std::chrono::microseconds HALF{50};
	constexpr std::chrono::milliseconds LATENCY{1};

	// Chains of three dependent stages, where one chain in eight has one stage
	// that costs ten times the others.
	constexpr size_t CHAINS = 192;
	constexpr size_t STAGES = 3;
	std::chrono::microseconds StageLength(size_t chain, size_t stage) {
		return std::chrono::microseconds(chain % 8 == 0 && (chain / 8) % STAGES == stage ? 200 : 20);
	}
}

using namespace tasks_bench;

BENCH("TaskScope · start and join an empty task", 20'000) {
	FullPool();
	TaskScope scope("bench.empty");
	for (int batch = 0; batch < 20; batch++) {
		for (int index = 0; index < 1000; index++)
			(void)scope.Start("bench.empty", [] {});
		scope.Join();
	}
}

BENCH("TaskScope · suspend and continue, no other work", 100'000) {
	FullPool();
	TaskScope scope("bench.resume");
	(void)scope.Start("bench.resume", []() -> Task<> {
		for (int index = 0; index < 100'000; index++)
			co_await Yield();
	});
	scope.Join();
}

BENCH("Arrival · two tasks handing one value back and forth", 10'000) {
	FullPool();
	TaskScope scope("bench.handoff");
	std::vector<Arrival<int>> there;
	std::vector<Arrival<int>> back;
	for (int index = 0; index < 5'000; index++) {
		there.emplace_back("there");
		back.emplace_back("back");
	}
	(void)scope.Start("bench.left", [&]() -> Task<> {
		for (size_t index = 0; index < there.size(); index++) {
			there[index].Set(1);
			Consume(co_await back[index]);
		}
	});
	(void)scope.Start("bench.right", [&]() -> Task<> {
		for (size_t index = 0; index < there.size(); index++) {
			Consume(co_await there[index]);
			back[index].Set(1);
		}
	});
	scope.Join();
}

BENCH("256 loads of 1 ms latency · blocking a worker each", 1) {
	FullPool();
	Jobs::For(
		LOADS,
		1,
		[](size_t begin, size_t end) {
			for (size_t index = begin; index < end; index++) {
				Compute(HALF);
				std::this_thread::sleep_for(LATENCY);
				Compute(HALF);
			}
		},
		2
	);
}

BENCH("256 loads of 1 ms latency · waiting tasks skipped", 1) {
	FullPool();
	TaskScope scope("bench.loads");
	for (size_t index = 0; index < LOADS; index++) {
		(void)scope.Start("bench.load", []() -> Task<> {
			Compute(HALF);
			co_await Pause(LATENCY, "the load");
			Compute(HALF);
		});
	}
	scope.Join();
}

BENCH("192 uneven three-stage chains · a join between stages", 1) {
	FullPool();
	for (size_t stage = 0; stage < STAGES; stage++) {
		Jobs::For(
			CHAINS,
			1,
			[&](size_t begin, size_t end) {
				for (size_t chain = begin; chain < end; chain++)
					Compute(StageLength(chain, stage));
			},
			2
		);
	}
}

BENCH("192 uneven three-stage chains · one task per chain", 1) {
	FullPool();
	TaskScope scope("bench.chains");
	for (size_t chain = 0; chain < CHAINS; chain++) {
		(void)scope.Start("bench.chain", [chain] {
			for (size_t stage = 0; stage < STAGES; stage++)
				Compute(StageLength(chain, stage));
		});
	}
	scope.Join();
}
