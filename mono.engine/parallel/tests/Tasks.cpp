#include <engine/core/FrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/MemoryGraph.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <semaphore>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.parallel.tasks")
TEST_TIER("fast")

using namespace engine::parallel;
using namespace std::chrono_literals;

namespace {
	struct Pool {
		// Zero leaves the process without a pool, as a unit test or tool is.
		explicit Pool(unsigned workers) {
			if (workers != 0) Jobs::Start(workers);
		}
		~Pool() {
			Jobs::Stop();
		}
	};

	struct ForcedSerial {
		ForcedSerial() {
			SetForceSerialCompute(true);
		}
		~ForcedSerial() {
			SetForceSerialCompute(false);
		}
	};

	constexpr std::array<unsigned, 4> POOLS{0, 1, 2, 6};

	Task<int> Twice(Arrival<int> from) {
		const int value = co_await from;
		co_await Yield();
		co_return value * 2;
	}

	Task<int> Deep(int depth) {
		if (depth == 0) co_return 1;
		co_return 1 + co_await Deep(depth - 1);
	}

	// A chain of stages, each row waiting for two of the row before it.
	std::vector<int> Triangle() {
		constexpr size_t WIDTH = 16;
		TaskScope scope("triangle");
		std::vector<Arrival<int>> row;
		for (size_t at = 0; at < WIDTH; ++at)
			row.push_back(scope.Start("leaf", [at] { return static_cast<int>(at) + 1; }));
		std::vector<int> totals;
		while (row.size() > 1) {
			std::vector<Arrival<int>> next;
			for (size_t at = 0; at + 1 < row.size(); ++at)
				next.push_back(scope.Start("sum", [left = row[at], right = row[at + 1]]() -> Task<int> {
					const int sum = co_await left + co_await right;
					co_return sum % 1'000'003;
				}));
			row = std::move(next);
		}
		scope.Join();
		totals.push_back(row.front().Value());
		return totals;
	}
}

TEST_CASE("a task graph gives the same answer with any number of workers", "[tasks]") {
	std::vector<int> expected;
	for (const unsigned workers : POOLS) {
		Pool pool(workers);
		if (expected.empty()) expected = Triangle();
		CHECK(Triangle() == expected);

		TaskScope scope("mixed");
		// A value that arrives from outside after its readers are waiting.
		Arrival<int> given("given");
		const auto first = scope.Start("first", [given] { return Twice(given); });
		const auto second = scope.Start("second", [given] { return Twice(given); });
		const auto moved = scope.Start("moved", [] { return std::make_unique<int>(5); });
		const auto taken = scope.Start("taken", [moved]() -> Task<int> {
			std::unique_ptr<int> own = co_await Arrival(moved);
			co_return *own;
		});
		// A task awaited many levels down runs on a flat stack.
		const auto deep = scope.Start("deep", [] { return Deep(20'000); });

		// A task may use a parallel loop, and a loop body may join tasks.
		std::vector<int> cells(4'096, 0);
		const auto loop = scope.Start("loop", [&cells] {
			Jobs::For(cells.size(), 16, [&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; ++at)
					cells[at] = static_cast<int>(at);
			});
		});
		std::vector<int> joined(64, 0);
		Jobs::For(
			joined.size(),
			1,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; ++at) {
					TaskScope inner("inner");
					const auto left = inner.Start("left", [at] { return static_cast<int>(at); });
					const auto sum =
						inner.Start("sum", [left]() -> Task<int> { co_return co_await left + 1; });
					inner.Join();
					joined[at] = sum.Value();
				}
			},
			1
		);
		CHECK(given.Set(21));
		CHECK_FALSE(given.Set(4));
		scope.Join();

		CHECK(first.Value() == 42);
		CHECK(second.Value() == 42);
		CHECK(taken.Value() == 5);
		CHECK(deep.Value() == 20'001);
		CHECK(loop.Ready());
		bool filled = true;
		for (size_t at = 0; at < cells.size(); ++at)
			filled = filled && cells[at] == static_cast<int>(at);
		CHECK(filled);
		for (size_t at = 0; at < joined.size(); ++at)
			CHECK(joined[at] == static_cast<int>(at) + 1);
		CHECK(scope.Outstanding() == 0);
	}
}

TEST_CASE("a waiting task gives its worker to other work", "[tasks]") {
	// One worker and many waiters. If a wait held the worker, the task that
	// delivers the data could never run and this case would hang.
	Pool pool(1);
	TaskScope scope("waiters", TaskLane::Background);
	Arrival<int> data("the data");
	Countdown seen(32, "every reader");
	std::atomic<int> sum{0};
	for (int index = 0; index < 32; ++index)
		scope.Start("reader", [&sum, data, seen]() -> Task<void> {
			sum += co_await data;
			seen.Arrive();
		});
	const auto last = scope.Start("last", [seen, &sum]() -> Task<int> {
		co_await seen;
		co_return sum.load();
	});
	std::atomic<bool> gone{false};
	const auto polled = scope.Start("polled", [&gone]() -> Task<void> {
		co_await Until([&gone] { return gone.load(); }, "the flag", 100us);
	});
	scope.Start("writer", [data] { data.Set(2); });
	gone = true;
	scope.Join();
	CHECK(last.Value() == 64);
	CHECK(polled.Ready());
	CHECK(Countdown(0, "nothing").Ready());

	const TaskStatistics counts = ReadTaskStatistics();
	CHECK(counts.Started == counts.Finished);
	CHECK(counts.Resumed >= counts.Started);
	CHECK(counts.Ready == 0);
	CHECK(counts.Waiting == 0);
}

TEST_CASE("failures travel through the await and a join rethrows the first one", "[tasks]") {
	for (const unsigned workers : POOLS) {
		Pool pool(workers);
		TaskScope scope("failing");
		Arrival<int> given("given");
		const auto relay = scope.Start("relay", [given] { return Twice(given); });
		const auto handled = scope.Start("handled", [relay]() -> Task<std::string> {
			try {
				co_await relay;
			} catch (const std::runtime_error &error) {
				co_return error.what();
			}
			co_return "nothing";
		});
		const auto later = scope.Start("later", [] { throw std::logic_error("later"); });
		std::vector<Arrival<>> all{scope.Start("fine", [] {}), later};
		const auto every = scope.Start("every", [all] { return WhenAll(all); });

		CHECK_FALSE(given.Ready());
		CHECK_THROWS_AS(given.Value(), std::logic_error);
		given.Fail(std::make_exception_ptr(std::runtime_error("lost")));
		// `relay` started before `later`, so its failure is the one reported
		// whichever of them ended first.
		CHECK_THROWS_AS(scope.Join(), std::runtime_error);
		CHECK(relay.Failed());
		CHECK_THROWS_AS(relay.Value(), std::runtime_error);
		CHECK(handled.Value() == "lost");
		CHECK_THROWS_AS(every.Value(), std::logic_error);

		// The failure was handed over, and the scope still works.
		const auto again = scope.Start("again", [] { return 3; });
		CHECK_NOTHROW(scope.Join());
		CHECK(again.Value() == 3);
	}
}

TEST_CASE("destroying a scope ends every task before what it captured", "[tasks]") {
	struct Witness {
		std::atomic<int> &Alive;
		explicit Witness(std::atomic<int> &alive) : Alive(alive) {
			++Alive;
		}
		~Witness() {
			--Alive;
		}
	};

	for (const unsigned workers : POOLS) {
		Pool pool(workers);
		std::atomic<int> alive{0};
		std::atomic<int> cancelled{0};
		std::atomic<int> finished{0};
		std::atomic<bool> stopped{false};
		Arrival<int> never("never");
		{
			TaskScope scope("abandoned", TaskLane::Background);
			const auto wait = [&, held = std::make_shared<Witness>(alive)](auto what) -> Task<void> {
				Witness local(alive);
				try {
					co_await what();
				} catch (const TaskCancelled &) {
					++cancelled;
				}
				// A cancelled task cannot start waiting again.
				co_await Yield();
				++finished;
			};
			const auto slot = [never]() -> Task<void> { co_await never; };
			const auto pause = []() -> Task<void> { co_await Pause(10h); };
			scope.Start("slot", [wait, slot] { return wait(slot); });
			scope.Start("pause", [wait, pause] { return wait(pause); });
			// A slice that never awaits stops through the flag.
			std::binary_semaphore running(0);
			if (workers > 1) {
				scope.Start("compute", [&, flag = &scope.CancelFlag()] {
					running.release();
					while (!flag->load())
						std::this_thread::yield();
					stopped = true;
				});
				running.acquire();
			}
			scope.Poll(0ns);
			scope.Cancel();
			const auto refused = scope.Start("refused", [&finished] { ++finished; });
			CHECK_NOTHROW(scope.Join());
			CHECK(refused.Failed());
			CHECK_THROWS_AS(refused.Value(), TaskCancelled);
		}
		CHECK(alive == 0);
		CHECK(finished == 0);
		CHECK(cancelled <= 2);
		CHECK(stopped == (workers > 1));
		// A late delivery finds no waiter left behind.
		CHECK(never.Set(1));
	}
}

TEST_CASE("background work never holds up a tick", "[tasks]") {
	Pool pool(6);
	TaskScope background("long", TaskLane::Background);
	std::counting_semaphore<> running(0);
	std::atomic<bool> release{false};
	std::atomic<int> most{0};
	std::atomic<int> now{0};
	for (int index = 0; index < 6; ++index)
		background.Start("hold", [&] {
			const int inside = ++now;
			int seen = most.load();
			while (inside > seen && !most.compare_exchange_weak(seen, inside)) {}
			running.release();
			while (!release)
				std::this_thread::yield();
			--now;
		});
	// Half of six.
	for (int held = 0; held < 3; ++held)
		running.acquire();

	// Every kind of dispatch completes while those three workers are held, twice
	// over, because the second is the one that would wait for a lost worker.
	for (int pass = 0; pass < 2; ++pass) {
		std::atomic<size_t> visited{0};
		Jobs::For(64, 1, [&](size_t begin, size_t end) { visited += end - begin; }, 1);
		CHECK(visited == 64);
		const unsigned pinned = Jobs::PinnedWorkerCount();
		if (pinned > 0) {
			std::vector<unsigned> lanes;
			for (unsigned lane = 0; lane < pinned; ++lane)
				lanes.push_back(lane);
			Jobs::ForWorkers(lanes, [&](size_t begin, size_t end) { visited += end - begin; });
			CHECK(visited == 64 + pinned);
		}
		TaskScope frame("frame");
		const auto quick = frame.Start("quick", [] { return 7; });
		frame.Join();
		CHECK(quick.Value() == 7);
	}
	CHECK(most == 3);
	release = true;
	background.Join();
}

TEST_CASE("a system with much work or many scopes never holds up another with little", "[tasks]") {
	// One worker for background work, so what runs when is fixed.
	Pool pool(2);
	std::binary_semaphore started(0);
	std::binary_semaphore release(0);
	std::vector<int> ran;
	{
		TaskScope hold("hold", TaskLane::Background);
		// A scope a task, as a system has that starts one every tick.
		std::vector<std::unique_ptr<TaskScope>> much;
		TaskScope little("little", TaskLane::Background);
		TaskScope yields("yields", TaskLane::Background);
		hold.Start("hold", [&] {
			started.release();
			release.acquire();
		});
		started.acquire();
		for (int index = 0; index < 500; ++index)
			much.emplace_back(std::make_unique<TaskScope>("much", TaskLane::Background))
				->Start("much", [&ran, index] { ran.push_back(index); });
		for (int index = 1000; index < 1005; ++index)
			little.Start("little", [&ran, index] { ran.push_back(index); });
		// One that goes back to the queue keeps its scope's turn, and takes no other's.
		yields.Start("yields", [&ran]() -> Task<void> {
			for (int index = 2000; index < 2005; ++index) {
				ran.push_back(index);
				co_await Yield();
			}
		});
		release.release();
		// Joining would run them here, beside the worker.
		const auto busy = [](const auto &scope) { return scope->Outstanding() != 0; };
		while (std::ranges::any_of(much, busy) ||
			   little.Outstanding() + yields.Outstanding() + hold.Outstanding() != 0)
			std::this_thread::yield();
	}
	REQUIRE(ran.size() == 510);
	for (int turn = 0; turn < 5; ++turn) {
		CHECK(ran[turn * 3] == turn);
		CHECK(ran[turn * 3 + 1] == 1000 + turn);
		CHECK(ran[turn * 3 + 2] == 2000 + turn);
	}
	for (int index = 15; index < 510; ++index)
		CHECK(ran[index] == index - 10);
}

TEST_CASE("with no workers the thread that polls or joins does the work", "[tasks]") {
	const auto check = [] {
		const std::thread::id self = std::this_thread::get_id();
		TaskScope scope("serial", TaskLane::Background);
		std::set<std::thread::id> threads;
		const auto long_task = scope.Start("long", [&threads]() -> Task<int> {
			for (int slice = 0; slice < 3; ++slice) {
				threads.insert(std::this_thread::get_id());
				co_await Yield();
			}
			co_return 9;
		});
		// Nothing runs until the owner asks, then one slice for each look.
		CHECK(threads.empty());
		scope.Poll(0ns);
		CHECK_FALSE(long_task.Ready());
		scope.Poll(0ns);
		scope.Poll(0ns);
		scope.Poll(0ns);
		CHECK(long_task.Take() == 9);
		scope.Start("rest", [&threads] { threads.insert(std::this_thread::get_id()); });
		scope.Join();
		CHECK(threads == std::set<std::thread::id>{self});
	};
	check();
	{
		Pool pool(4);
		{
			ForcedSerial forced;
			check();
		}
		// The workers take up tasks again once the flag is off.
		TaskScope scope("after");
		std::binary_semaphore ran(0);
		scope.Start("elsewhere", [&ran] { ran.release(); });
		ran.acquire();
	}
}

TEST_CASE("a scope names what each task waits for and reports its time", "[tasks]") {
	Pool pool(2);
	TaskScope scope("named", TaskLane::Background);
	Arrival<int> heights("terrain heights");
	scope.Start("mesh", [heights]() -> Task<void> { co_await heights; });
	scope.Start("import", []() -> Task<void> { co_await Pause(10h, "child process"); });
	std::vector<TaskWait> waits;
	const auto parked = [&] {
		waits = scope.Waiting();
		return waits.size() == 2 && waits[0].WaitsFor != "a worker" && waits[1].WaitsFor != "a worker";
	};
	while (!parked())
		std::this_thread::yield();
	CHECK(waits[0].Task == "mesh");
	CHECK(waits[0].WaitsFor == "terrain heights");
	CHECK(waits[1].Task == "import");
	CHECK(waits[1].WaitsFor == "child process");

	using engine::core::FrameGraph;
	struct Recording {
		bool Previously = FrameGraph::IsEnabled();
		Recording() {
			FrameGraph::SetEnabled(true);
		}
		~Recording() {
			FrameGraph::SetEnabled(Previously);
		}
	} recording;
	FrameGraph::BeginFrame();
	TaskScope frame("frame");
	std::binary_semaphore ran(0);
	frame.Start("worker part", [&ran] { ran.release(); });
	ran.acquire();
	frame.Join();
	FrameGraph::EndFrame();
	size_t reports = 0;
	for (const auto &span : FrameGraph::Spans())
		reports += span.Reported && span.Name == "worker part" ? 1 : 0;
	CHECK(reports == 1);
	CHECK(engine::core::Metrics::Get("tasks.resumed").has_value());
	CHECK(engine::core::Metrics::GetGauge("tasks.waiting").has_value());
}

TEST_CASE("what a task makes belongs to the system of its scope", "[tasks]") {
	if (!engine::core::HeapProfile::IsCompiledIn()) SKIP("needs the allocator hooks");
	using engine::core::FrameGraph;
	using engine::core::ProfileCategory;
	constexpr size_t BYTES = size_t{1} << 20;
	const bool recorded = FrameGraph::IsEnabled();
	for (const bool recording : {false, true}) {
		const Pool pool(2);
		FrameGraph::SetEnabled(recording);
		const std::string name = recording ? "recorded memory probe" : "memory probe";
		std::vector<char> made;
		{
			TaskScope scope("memory tests", TaskLane::Background, ProfileCategory::Terrain);
			auto task = scope.Start(name, [] { return std::vector<char>(BYTES, 1); });
			scope.Join();
			made = task.Take();
		}
		std::vector<engine::core::MemoryRow> rows;
		engine::core::AddHeapMemory(rows);
		const auto probe =
			std::find_if(rows.begin(), rows.end(), [&](const auto &row) { return row.Name == name; });
		REQUIRE(probe != rows.end());
		CHECK(probe->System == ProfileCategory::Terrain);
		CHECK(probe->Bytes >= BYTES);
		CHECK(made.size() == BYTES);
	}
	FrameGraph::SetEnabled(recorded);
}
