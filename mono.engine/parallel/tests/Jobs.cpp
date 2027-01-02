#include "ThreadAffinity.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/WorkerLanes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/ProcessChannel.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.parallel.jobs")
TEST_TIER("fast")

using engine::parallel::JobContext;
using engine::parallel::Jobs;

namespace {
	struct Pool {
		explicit Pool(unsigned workers) {
			Jobs::Start(workers);
		}
		~Pool() {
			Jobs::Stop();
		}
	};

	// Whether a dispatch of `count` reaches a thread other than the caller.
	//
	// The caller drains ranges too, so on a busy machine it can finish a whole
	// batch before any worker is scheduled. To make the answer independent of
	// the scheduler, the caller holds the first range it takes until a worker
	// has taken one. A pool that is not participating (a leaked claim, a flag
	// stuck on) never sends a worker, and the deadline only bounds how long
	// that failure takes to report.
	bool PoolParticipates(size_t count) {
		std::atomic<bool> elsewhere{false};
		bool waited = false;
		const std::thread::id caller = std::this_thread::get_id();

		Jobs::For(count, 128, [&](size_t, size_t) {
			if (std::this_thread::get_id() != caller) {
				elsewhere.store(true, std::memory_order_release);
				return;
			}
			if (waited) {
				return;
			}
			waited = true;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!elsewhere.load(std::memory_order_acquire) &&
				   std::chrono::steady_clock::now() < deadline) {
				std::this_thread::yield();
			}
		});

		return elsewhere.load(std::memory_order_acquire);
	}
}

TEST_CASE("every index is visited exactly once by ranges that never overlap", "[jobs]") {
	{
		Pool pool{4};

		constexpr size_t COUNT = 10'000;
		std::vector<std::atomic<int>> visits(COUNT);

		Jobs::For(COUNT, 64, [&](size_t begin, size_t end) {
			for (size_t index = begin; index < end; index++) {
				visits[index].fetch_add(1, std::memory_order_relaxed);
			}
		});

		for (size_t index = 0; index < COUNT; index++) {
			REQUIRE(visits[index].load() == 1);
		}
	}

	{
		Pool pool{4};

		std::mutex guard;
		std::vector<std::pair<size_t, size_t>> ranges;

		Jobs::For(1000, 100, [&](size_t begin, size_t end) {
			std::lock_guard lock(guard);
			ranges.emplace_back(begin, end);
		});

		std::sort(ranges.begin(), ranges.end());
		for (size_t index = 1; index < ranges.size(); index++) {
			REQUIRE(ranges[index].first >= ranges[index - 1].second);
		}
		REQUIRE(ranges.front().first == 0);
		REQUIRE(ranges.back().second == 1000);
	}
}

TEST_CASE(
	"explicit contexts: serial stays on the caller, threaded forks and processed refuses callbacks", "[jobs]"
) {
	{
		Pool pool{4};
		const std::thread::id caller = std::this_thread::get_id();
		std::thread::id visited;
		size_t beginSeen = 1;
		size_t endSeen = 0;

		Jobs::For(JobContext::Serial, 100'000, 1, [&](size_t begin, size_t end) {
			visited = std::this_thread::get_id();
			beginSeen = begin;
			endSeen = end;
		});

		CHECK(visited == caller);
		CHECK(beginSeen == 0);
		CHECK(endSeen == 100'000);
		CHECK(Jobs::LastBatch().Participants == 1);
	}

	{
		Pool pool{4};
		std::atomic<size_t> visited{0};

		Jobs::For(JobContext::Threaded, 100'000, 128, [&](size_t begin, size_t end) {
			visited.fetch_add(end - begin, std::memory_order_relaxed);
		});

		CHECK(visited.load(std::memory_order_relaxed) == 100'000);
	}

	{
		CHECK_THROWS_AS(Jobs::For(JobContext::Processed, 1, 1, [](size_t, size_t) {}), std::invalid_argument);
	}
}

TEST_CASE("a small span runs inline rather than paying for a handover", "[jobs]") {
	Pool pool{4};

	std::set<std::thread::id> threads;
	std::mutex guard;

	Jobs::For(10, 256, [&](size_t, size_t) {
		std::lock_guard lock(guard);
		threads.insert(std::this_thread::get_id());
	});

	REQUIRE(threads.size() == 1);
	REQUIRE(*threads.begin() == std::this_thread::get_id());
}

TEST_CASE("work actually reaches more than one thread", "[jobs]") {
	Pool pool{4};
	REQUIRE(PoolParticipates(100'000));
}

TEST_CASE("assigned workers execute on distinct pinned physical cores", "[jobs]") {
	const std::vector<engine::parallel::platform::Processor> coreProcessors =
		engine::parallel::platform::DistinctCoreProcessors();
	const unsigned wanted = std::min(static_cast<unsigned>(coreProcessors.size()), 4u);
	Pool pool{std::max(wanted, 1u)};

	const unsigned pinned = Jobs::PinnedWorkerCount();
	if (pinned < 2) {
		SUCCEED("this platform or process affinity exposes fewer than two pinned workers");
		return;
	}

	std::vector<unsigned> assignments(pinned);
	std::iota(assignments.begin(), assignments.end(), 0u);
	std::vector<engine::parallel::platform::Processor> processors(pinned);
	std::vector<std::thread::id> threads(pinned);

	Jobs::ForWorkers(assignments, [&](size_t begin, size_t end) {
		for (size_t index = begin; index < end; index++) {
			processors[index] = engine::parallel::platform::CurrentProcessor();
			threads[index] = std::this_thread::get_id();
		}
	});

	for (size_t index = 0; index < pinned; index++) {
		REQUIRE(processors[index] == coreProcessors[index]);
	}
	for (size_t left = 0; left < pinned; left++) {
		for (size_t right = left + 1; right < pinned; right++) {
			CHECK(processors[left] != processors[right]);
			CHECK(threads[left] != threads[right]);
		}
	}
	CHECK(Jobs::LastBatch().Participants == pinned);
}

TEST_CASE("assigned tasks sharing a worker run serially", "[jobs]") {
	Pool pool{2};
	if (Jobs::PinnedWorkerCount() == 0) {
		SUCCEED("this platform could not establish a pinned worker");
		return;
	}

	std::vector<unsigned> assignments(64, 0);
	std::atomic<int> inside{0};
	std::atomic<int> overlap{0};

	Jobs::ForWorkers(assignments, [&](size_t begin, size_t end) {
		for (size_t index = begin; index < end; index++) {
			if (inside.fetch_add(1, std::memory_order_acq_rel) != 0) {
				overlap.fetch_add(1, std::memory_order_relaxed);
			}
			std::this_thread::yield();
			inside.fetch_sub(1, std::memory_order_acq_rel);
			(void)index;
		}
	});

	CHECK(overlap.load(std::memory_order_relaxed) == 0);
	CHECK(Jobs::LastBatch().Participants == 1);
}

TEST_CASE("assigned profiling reports task owners rather than the whole pool", "[jobs][profiling]") {
	Pool pool{4};
	if (Jobs::PinnedWorkerCount() < 2) {
		SUCCEED("this platform exposes fewer than two pinned workers");
		return;
	}
	struct Collecting {
		bool Previous = engine::core::FrameGraph::IsEnabled();
		Collecting() {
			engine::core::FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			engine::core::FrameGraph::SetEnabled(Previous);
		}
	} collecting;
	const auto before = engine::core::Metrics::Get("jobs.assigned.empty_workers");
	const auto signaledBefore = engine::core::Metrics::Get("jobs.signaled_workers");
	std::atomic<unsigned> visits{0};
	const unsigned assignments[]{0, 1};
	engine::core::FrameGraph::BeginFrame();
	Jobs::ForWorkers(assignments, [&](size_t begin, size_t end) {
		visits.fetch_add(static_cast<unsigned>(end - begin), std::memory_order_relaxed);
	});
	engine::core::FrameGraph::EndFrame();
	CHECK(visits.load() == 2);
	CHECK(Jobs::LastBatch().Participants == 2);

	unsigned lanes = 0;
	unsigned emptyReports = 0;
	bool joinIdle = false;
	for (const auto &span : engine::core::FrameGraph::Spans()) {
		if (engine::core::IsWorkerLane(span.Name)) {
			CHECK(span.Reported);
			CHECK(engine::core::FrameGraph::Spans()[span.Parent].Name == "jobs.assigned");
			lanes++;
		}
		if (span.Name == "jobs.assigned.empty workers") emptyReports++;
		if (span.Name == "jobs.join.assigned")
			joinIdle = span.Category == engine::core::ProfileCategory::Idle;
	}
	CHECK(lanes == 2);
	CHECK(joinIdle);
	const auto after = engine::core::Metrics::Get("jobs.assigned.empty_workers");
	REQUIRE(after.has_value());
	const double emptyWorkers = after->Value - (before ? before->Value : 0.0);
	CHECK(emptyWorkers == 0);
	CHECK(after->Samples == (before ? before->Samples : 0) + 1);
	CHECK(emptyReports == 0);
	const auto signaledAfter = engine::core::Metrics::Get("jobs.signaled_workers");
	REQUIRE(signaledAfter.has_value());
	CHECK(signaledAfter->Value - (signaledBefore ? signaledBefore->Value : 0.0) == 2);
}

TEST_CASE("helpers' time is filed under the work that dispatched it", "[jobs][profiling]") {
	using engine::core::FrameGraph;
	using engine::core::ProfileCategory;
	Pool pool{2};
	struct Collecting {
		Collecting() {
			FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			FrameGraph::SetEnabled(false);
		}
	} collecting;

	// Each range waits for the other, so a helper has to take one of them.
	const auto dispatch = [] {
		std::atomic<int> arrived{0};
		Jobs::For(
			2,
			1,
			[&](size_t, size_t) {
				arrived.fetch_add(1);
				while (arrived.load() < 2)
					std::this_thread::yield();
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			},
			2
		);
	};
	FrameGraph::BeginFrame();
	{
		const FrameGraph::Scope scope("solve", ProfileCategory::Cloth);
		dispatch();
	}
	{
		const FrameGraph::Scope scope("itemised", ProfileCategory::Cloth);
		const Jobs::Itemised itemised;
		dispatch();
	}
	FrameGraph::EndFrame();

	size_t helpers = 0, drains = 0;
	for (const auto &span : FrameGraph::Spans()) {
		if (span.Name == "jobs.drain") {
			drains++;
			CHECK(span.Category == ProfileCategory::Cloth);
		}
		if (span.Name != "jobs.helpers") continue;
		helpers++;
		CHECK(span.Reported);
		CHECK(span.Category == ProfileCategory::Cloth);
		CHECK(span.Milliseconds >= 2.0f);
		CHECK(FrameGraph::Spans()[span.Parent].Name == "solve");
	}
	CHECK(drains == 2);
	CHECK(helpers == 1);
}

TEST_CASE("what an assigned worker recorded is in its lane under the join", "[jobs][profiling]") {
	using engine::core::FrameGraph;
	using engine::core::ProfileCategory;
	Pool pool{2};
	if (Jobs::PinnedWorkerCount() < 1) {
		SUCCEED("this platform exposes no pinned worker");
		return;
	}
	struct Collecting {
		Collecting() {
			FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			FrameGraph::SetEnabled(false);
		}
	} collecting;

	const unsigned assignments[]{0, 0};
	FrameGraph::BeginFrame();
	Jobs::ForWorkers(assignments, [&](size_t, size_t) {
		const FrameGraph::Scope scope("tick", ProfileCategory::Cloth);
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	});
	CHECK(Jobs::LastBatch().BusyMilliseconds >= 40.0f);
	FrameGraph::EndFrame();

	CHECK(FrameGraph::CategoryMilliseconds(ProfileCategory::Cloth) >= 40.0f);
	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 5);
	CHECK(spans[0].Name == "jobs.assigned");
	CHECK(spans[1].Name == "jobs.join.assigned");
	CHECK(spans[2].Name == "worker 0");
	CHECK(spans[2].SelfMilliseconds < 20.0f);
	for (const size_t tick : {size_t{3}, size_t{4}}) {
		CHECK(spans[tick].Name == "tick");
		CHECK(spans[tick].Parent == 2);
	}
	// One after the other, inside the dispatch.
	CHECK(spans[4].StartMilliseconds >= spans[3].StartMilliseconds + 20.0f);
	CHECK(
		spans[2].StartMilliseconds + spans[2].Milliseconds <=
		spans[0].StartMilliseconds + spans[0].Milliseconds + 0.01f
	);
}

TEST_CASE("private wake gates alternate range and repeated pinned mappings", "[jobs]") {
	Pool pool{4};
	const unsigned pinned = Jobs::PinnedWorkerCount();
	if (pinned < 2) {
		SUCCEED("this platform exposes fewer than two pinned workers");
		return;
	}
	const unsigned assignments[]{pinned - 1, pinned - 1, 0, pinned - 1, 0};
	std::thread::id firstAssigned;
	for (unsigned cycle = 0; cycle < 32; ++cycle) {
		std::atomic<unsigned> visits[64]{};
		// Tiny generic batches can finish before their signaled worker enters.
		Jobs::For(
			2,
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index)
					visits[index]++;
			},
			1
		);
		CHECK(visits[0].load() == 1);
		CHECK(visits[1].load() == 1);
		std::thread::id assigned[5];
		Jobs::ForWorkers(assignments, [&](size_t begin, size_t end) {
			for (size_t index = begin; index < end; ++index) {
				assigned[index] = std::this_thread::get_id();
				visits[index]++;
			}
		});
		CHECK(Jobs::LastBatch().Participants == 2);
		CHECK(assigned[0] == assigned[1]);
		CHECK(assigned[0] == assigned[3]);
		CHECK(assigned[2] == assigned[4]);
		CHECK(assigned[0] != assigned[2]);
		if (cycle == 0) firstAssigned = assigned[0];
		CHECK(assigned[0] == firstAssigned);
		for (unsigned index = 0; index < 5; ++index)
			CHECK(visits[index].load() == (index < 2 ? 2 : 1));
		Jobs::For(
			64,
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index)
					visits[index]++;
			},
			1
		);
		for (unsigned index = 0; index < 64; ++index)
			CHECK(visits[index].load() == (index < 2 ? 3 : index < 5 ? 2 : 1));
	}
}

TEST_CASE("an assigned worker exception reaches the caller and releases the pool", "[jobs]") {
	Pool pool{2};
	if (Jobs::PinnedWorkerCount() == 0) {
		SUCCEED("this platform could not establish a pinned worker");
		return;
	}

	const std::vector<unsigned> assignment{0};
	CHECK_THROWS_AS(
		Jobs::ForWorkers(
			assignment, [](size_t, size_t) { throw std::runtime_error("assigned task failed"); }
		),
		std::runtime_error
	);

	bool ran = false;
	Jobs::ForWorkers(assignment, [&ran](size_t, size_t) { ran = true; });
	CHECK(ran);
}

TEST_CASE("an unavailable worker mapping falls back to the caller", "[jobs]") {
	Pool pool{2};
	const std::vector<unsigned> assignment{Jobs::PinnedWorkerCount()};
	const std::thread::id caller = std::this_thread::get_id();

	bool ran = false;
	Jobs::ForWorkers(assignment, [&](size_t begin, size_t end) {
		ran = true;
		CHECK(begin == 0);
		CHECK(end == assignment.size());
		CHECK(std::this_thread::get_id() == caller);
	});

	CHECK(ran);
	CHECK(Jobs::LastBatch().Participants == 1);
}

TEST_CASE("For with no pool runs everything and a count of zero runs nothing", "[jobs]") {
	{
		// No Start(). Every engine path has to work single-threaded, because a
		// unit test and the asset cooker both run without a pool.
		std::atomic<size_t> total{0};

		Jobs::For(500, 16, [&](size_t begin, size_t end) {
			total.fetch_add(end - begin, std::memory_order_relaxed);
		});

		REQUIRE(total.load() == 500);
	}

	{
		Pool pool{2};

		bool called = false;
		Jobs::For(0, 8, [&](size_t, size_t) { called = true; });

		REQUIRE_FALSE(called);
	}
}

// --- dispatches that find the pool occupied ------------------------------
//
// A second dispatch takes whichever workers are idle and otherwise runs its
// span inline. These cover the two ways that happens - nested, and from another
// thread - because both are the ordinary case once a world tick is itself a
// range in a larger batch.

namespace {
	// Counts entries that were not visited exactly once.
	//
	// A reduction rather than an assertion per index: a REQUIRE per element
	// turns a completeness check over tens of thousands of rows into tens of
	// thousands of recorded assertions, and the failure message is no better
	// for it.
	size_t NotVisitedExactlyOnce(const std::vector<std::atomic<int>> &visits) {
		size_t wrong = 0;
		for (const auto &visit : visits) {
			if (visit.load(std::memory_order_relaxed) != 1) {
				wrong++;
			}
		}
		return wrong;
	}
}

TEST_CASE("a nested For visits every index and is helped by an idle worker", "[jobs]") {
	Pool pool{4};

	constexpr size_t OUTER = 1'000;
	constexpr size_t INNER = 32;

	std::vector<std::atomic<int>> visits(OUTER * INNER);

	// Every worker is inside the outer batch, which is the shape that deadlocks
	// a pool whose nested dispatch waits for a free worker.
	Jobs::For(OUTER, 8, [&](size_t begin, size_t end) {
		for (size_t outer = begin; outer < end; outer++) {
			Jobs::For(INNER, 1, [&](size_t innerBegin, size_t innerEnd) {
				for (size_t inner = innerBegin; inner < innerEnd; inner++) {
					visits[outer * INNER + inner].fetch_add(1, std::memory_order_relaxed);
				}
			});
		}
	});
	REQUIRE(NotVisitedExactlyOnce(visits) == 0);

	// Two ranges of one index hold two threads and leave three workers idle.
	// The nested dispatch holds its first range until somebody else has taken
	// one, so this finishes only if an idle worker joins.
	std::atomic<bool> finished{false};
	std::atomic<bool> helped{false};
	Jobs::For(
		2,
		1,
		[&](size_t begin, size_t) {
			if (begin != 0) {
				while (!finished.load()) {
					std::this_thread::yield();
				}
				return;
			}
			const std::thread::id dispatcher = std::this_thread::get_id();
			Jobs::For(
				8,
				1,
				[&](size_t, size_t) {
					if (std::this_thread::get_id() != dispatcher) {
						helped = true;
						return;
					}
					const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
					while (!helped.load() && std::chrono::steady_clock::now() < deadline) {
						std::this_thread::yield();
					}
				},
				1
			);
			CHECK(Jobs::LastBatch().Participants > 1);
			finished = true;
		},
		1
	);
	CHECK(helped.load());
}

TEST_CASE("two threads dispatching at once both complete", "[jobs]") {
	Pool pool{4};

	constexpr size_t COUNT = 20'000;
	std::vector<std::atomic<int>> first(COUNT);
	std::vector<std::atomic<int>> second(COUNT);

	auto dispatch = [](std::vector<std::atomic<int>> &visits) {
		Jobs::For(visits.size(), 64, [&](size_t begin, size_t end) {
			for (size_t index = begin; index < end; index++) {
				visits[index].fetch_add(1, std::memory_order_relaxed);
			}
		});
	};

	// Which of the two wins the pool is not defined and does not matter. Both
	// return with every index visited exactly once, which is the contract.
	std::thread other([&] { dispatch(second); });
	dispatch(first);
	other.join();

	REQUIRE(NotVisitedExactlyOnce(first) == 0);
	REQUIRE(NotVisitedExactlyOnce(second) == 0);
}

TEST_CASE("inline and pooled dispatch produce the same result", "[jobs]") {
	constexpr size_t COUNT = 5'000;

	// The property the whole scheme rests on: losing the pool costs time and
	// changes nothing. Run the same body with no pool at all, then against
	// four workers, and compare.
	auto accumulate = [](std::vector<size_t> &output) {
		Jobs::For(output.size(), 64, [&](size_t begin, size_t end) {
			for (size_t index = begin; index < end; index++) {
				output[index] = index * 3 + 1;
			}
		});
	};

	std::vector<size_t> serial(COUNT);
	{
		Jobs::Stop();
		accumulate(serial);
	}

	std::vector<size_t> parallel(COUNT);
	{
		Pool pool{4};
		accumulate(parallel);
	}

	REQUIRE(serial == parallel);
}

TEST_CASE("an exception from a nested For reaches the outer caller", "[jobs]") {
	Pool pool{4};

	// The inner dispatch rethrows into the outer body, which captures it as that
	// batch's failure and hands it back here.
	REQUIRE_THROWS_AS(
		Jobs::For(
			1'000,
			8,
			[](size_t begin, size_t) {
				Jobs::For(4, 1, [&](size_t, size_t) {
					if (begin == 0) {
						throw std::runtime_error("nested range failed");
					}
				});
			}
		),
		std::runtime_error
	);
}

TEST_CASE("a throwing batch releases the pool", "[jobs]") {
	Pool pool{4};

	REQUIRE_THROWS_AS(
		Jobs::For(
			10'000,
			64,
			[](size_t begin, size_t) {
				if (begin == 0) {
					throw std::runtime_error("range failed");
				}
			}
		),
		std::runtime_error
	);

	// A leaked claim would not fail anything: every later dispatch would run
	// inline, which is correct and silently serial forever. So the assertion
	// has to be that the pool is participating again, not merely that the next
	// call returns.
	REQUIRE(PoolParticipates(100'000));
}

namespace {
	// Leaves the pool empty however the case exits.
	//
	// The case below drives `Start` and `Stop` directly instead of through
	// `Pool`, because those calls are the thing under test. A failing `REQUIRE`
	// between them throws, so without this the pool would still be running when
	// the next case began - and `Start` is idempotent, so that case's request
	// for four workers would return the two left behind rather than resize.
	// One failure would become a cascade whose first symptom is an unrelated
	// case reading the wrong worker count. `ForcedSerial` below makes the same
	// argument for the global switch.
	struct EmptyPool {
		~EmptyPool() {
			Jobs::Stop();
		}
	};
}

TEST_CASE("Start is idempotent, Stop is safe without Start, and the pool can be rebuilt", "[jobs]") {
	{
		EmptyPool empty;

		Jobs::Stop();
		REQUIRE(Jobs::WorkerCount() == 0);

		Jobs::Start(2);
		Jobs::Start(8);
		REQUIRE(Jobs::WorkerCount() == 2);

		Jobs::Stop();
		Jobs::Stop();
		REQUIRE(Jobs::WorkerCount() == 0);
	}

	{
		EmptyPool empty;
		for (int cycle = 0; cycle < 3; cycle++) {
			Jobs::Start(2);
			REQUIRE(Jobs::WorkerCount() == 2);
			std::atomic<size_t> visited = 0;
			Jobs::For(20'000, 64, [&](size_t begin, size_t end) { visited.fetch_add(end - begin); });
			CHECK(visited.load() == 20'000);
			Jobs::Stop();
			CHECK(Jobs::WorkerCount() == 0);
		}
	}
}

// --- forcing the whole pipeline onto one thread ------------------------------

namespace {
	// Turns the flag on and puts it back, whatever the case does.
	//
	// A process-wide switch left on by a failing assertion would make every
	// later case in this binary run serially and pass for the wrong reason -
	// which is the one failure mode a test of a global switch has to close.
	struct ForcedSerial {
		ForcedSerial() {
			engine::parallel::SetForceSerialCompute(true);
		}
		~ForcedSerial() {
			engine::parallel::SetForceSerialCompute(false);
		}
	};
}

TEST_CASE("forcing serial compute runs every span on the caller", "[parallel][jobs]") {
	// **A real pool, deliberately.** Testing this with no workers would prove
	// nothing: the inline path is already taken when the pool is empty, so the
	// case has to be one that would otherwise dispatch.
	Pool pool(4);
	REQUIRE(Jobs::WorkerCount() == 4);

	constexpr size_t COUNT = 1u << 20u;

	std::set<std::thread::id> threads;
	std::mutex guard;

	{
		ForcedSerial forced;
		REQUIRE(engine::parallel::ForceSerialCompute());

		Jobs::For(COUNT, 64, [&](size_t begin, size_t end) {
			std::lock_guard lock(guard);
			threads.insert(std::this_thread::get_id());
			(void)begin;
			(void)end;
		});
		const std::vector<unsigned> assignments{0, 1};
		Jobs::ForWorkers(assignments, [&](size_t, size_t) {
			std::lock_guard lock(guard);
			threads.insert(std::this_thread::get_id());
		});

		// The whole point: one thread, and it is this one. A span opened by any
		// other thread is a span `core::FrameGraph::Push` would refuse, which is
		// what the flag exists to prevent.
		CHECK(threads.size() == 1);
		CHECK(*threads.begin() == std::this_thread::get_id());
		CHECK(Jobs::LastBatch().Participants == 1);
	}

	// And it goes back. A switch that could not be turned off would be a
	// build option wearing a function's clothes.
	CHECK_FALSE(engine::parallel::ForceSerialCompute());

	// A flag that stayed on would keep this dispatch on the caller.
	CHECK(PoolParticipates(COUNT));
}

TEST_CASE("a forced dispatch still visits every index once and rethrows on the caller", "[parallel][jobs]") {
	{
		// **The flag changes wall time and nothing else.** `Jobs::For` promises
		// inline and pooled execution are observationally identical, and a
		// measurement instrument that quietly changed a result would make every
		// reading taken through it worthless.
		Pool pool(4);
		ForcedSerial forced;

		constexpr size_t COUNT = 10'000;
		std::vector<int> visits(COUNT, 0);

		Jobs::For(COUNT, 128, [&](size_t begin, size_t end) {
			for (size_t at = begin; at < end; at++) {
				visits[at]++;
			}
		});

		CHECK(std::count(visits.begin(), visits.end(), 1) == static_cast<long>(COUNT));
	}

	{
		Pool pool(4);
		ForcedSerial forced;

		CHECK_THROWS_AS(
			Jobs::For(1u << 20u, 64, [](size_t, size_t) { throw std::runtime_error("boom"); }),
			std::runtime_error
		);

		// The pool is released, so the next dispatch is not stranded - the same
		// property the pooled path promises, checked on this path too. It would
		// hang rather than fail if it were wrong, which is why it is a bare call
		// and not an assertion.
		Jobs::For(16, 4, [](size_t, size_t) {});
	}
}

// --- the pool outliving the program that started it --------------------------

TEST_CASE("what a range allocates is filed under the work that dispatched it", "[jobs][heap]") {
	using engine::core::HeapProfile;
	Pool pool(4);
	constexpr size_t RANGES = 32;
	const auto dispatch = [&](auto &&run) {
		std::vector<std::string> paths(RANGES);
		std::set<std::thread::id> threads;
		std::mutex guard;
		{
			ENGINE_HEAP_SCOPE("jobstest-dispatcher");
			run([&](size_t begin, size_t end) {
				ENGINE_HEAP_SCOPE("jobstest-body");
				for (size_t index = begin; index < end; ++index)
					paths[index] = HeapProfile::Path(HeapProfile::Current());
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				const std::lock_guard lock(guard);
				threads.insert(std::this_thread::get_id());
			});
		}
		CHECK(threads.size() > 1);
		for (const std::string &path : paths) {
			if (!HeapProfile::IsCompiledIn()) {
				CHECK(path.empty());
				continue;
			}
			// Whichever thread it ran on, and one node for all of them.
			CHECK(path.starts_with("jobstest-dispatcher"));
			CHECK(path.ends_with(";jobstest-body"));
			CHECK(path == paths.front());
		}
	};
	dispatch([](const std::function<void(size_t, size_t)> &body) { Jobs::For(RANGES, 1, body, 2); });
	CHECK(HeapProfile::Current() == HeapProfile::ROOT);

	// A dispatch inside another is drained by idle workers, the same way.
	std::atomic<bool> right = true;
	{
		ENGINE_HEAP_SCOPE("jobstest-outer");
		Jobs::For(
			2,
			1,
			[&](size_t, size_t) {
				Jobs::For(
					16,
					1,
					[&](size_t, size_t) {
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
						if (HeapProfile::IsCompiledIn() &&
							!HeapProfile::Path(HeapProfile::Current()).starts_with("jobstest-outer"))
							right = false;
					},
					2
				);
			},
			2
		);
	}
	CHECK(right);
}

// The child. Deliberately no `Jobs::Stop`: what is being checked is the caller
// that forgets one.
//
// **The leading dot in the tag is not enough to keep this out of an ordinary
// run, and that is the trap.** `mono.tools/testrunner` runs a suite as
// `test_parallel -# "[#Jobs]"`, and an explicit filter matches hidden cases -
// so this case runs in-process alongside every other one in this file, in an
// order that is not declaration order. A pool started here and never stopped
// would be inherited by whichever case Catch2 happened to schedule next, whose
// own `Jobs::Start` would then return the wrong-sized pool rather than build
// the one it asked for. It failed about one run in twenty that way before this
// guard existed.
//
// So the case does its work only when it really is a supervised child, which
// `HasInheritedChannel` is the module's own answer to - the same shape
// `tests/ProcessChannel.cpp`'s echo child uses, and `tests/ProcessChannel.cpp`
// asserts that a binary the runner started has no such channel.
TEST_CASE("jobs pool exit child", "[.child]") {
	if (!engine::parallel::HasInheritedChannel()) {
		return;
	}

	Jobs::Start(2);
}

TEST_CASE("a program that never stops the pool still exits", "[jobs]") {
	// **The pool is never destroyed, and this is the case that says why.** Its
	// four condition variables would be destroyed with every worker still
	// parked on `Available`, and `pthread_cond_destroy` waits for the last
	// waiter - so a process that started the pool and did not stop it returned
	// zero from `main` and then hung in `exit` for ever. That reads as a hung
	// test suite rather than as a stuck teardown, which is what made it
	// expensive to find.
	//
	// Spawned rather than checked in-process, because the fault is in exit
	// order and there is no way to observe exit order without exiting.
	using engine::parallel::ExitReason;
	using engine::parallel::Process;
	using engine::parallel::ProcessStatus;

	const std::filesystem::path self =
		engine::core::Paths::Base() / engine::core::Paths::Program("test_parallel");

	// The endpoint is what tells the child it was spawned rather than run by
	// the test runner. Nothing is ever sent on it.
	engine::parallel::ProcessChannel pair = engine::parallel::MakeProcessChannel();
	REQUIRE(pair.Valid());

	Process child;
	REQUIRE(child.Start(self, {"jobs pool exit child"}, std::move(pair.Remote)));

	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
	ProcessStatus status = child.Poll();
	while (status.Alive() && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
		status = child.Poll();
	}

	REQUIRE(status.Reason == ExitReason::Exited);
	REQUIRE(status.Code == 0);
}
