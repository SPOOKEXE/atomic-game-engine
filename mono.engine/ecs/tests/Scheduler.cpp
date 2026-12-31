#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/SystemScope.hpp>
#include <engine/core/SystemSpans.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.ecs.scheduler")
TEST_DEPENDS("engine.ecs.store")
TEST_DEPENDS("engine.core.framegraph")
TEST_TIER("fast")

using engine::core::FrameGraph;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::ecs::SystemOrder;
using engine::ecs::SystemScheduleStatus;

namespace scheduler_test {
	// How long a rendezvous between threads waits before giving up. Only a
	// broken scheduler ever reaches it; a loaded machine that is slow to wake
	// a thread must not, so it is far longer than any healthy handover.
	constexpr auto HANG_GUARD = std::chrono::seconds(30);

	struct ThrowOnCopy {
		bool *ThrowCopies;
		int *Runs;

		ThrowOnCopy(bool &throwCopies, int &runs) : ThrowCopies(&throwCopies), Runs(&runs) {}
		ThrowOnCopy(const ThrowOnCopy &other) : ThrowCopies(other.ThrowCopies), Runs(other.Runs) {
			if (*ThrowCopies) {
				throw std::runtime_error("system target copy rejected");
			}
		}
		ThrowOnCopy(ThrowOnCopy &&) noexcept = default;

		void operator()(Store &) const {
			++*Runs;
		}
	};

	struct Health {
		int Value = 0;
	};

	struct ScopedWorkerPool {
		bool Started = engine::parallel::Jobs::WorkerCount() == 0;
		bool WasForced = engine::parallel::ForceSerialCompute();
		ScopedWorkerPool() {
			if (Started) engine::parallel::Jobs::Start(1);
			engine::parallel::SetForceSerialCompute(false);
		}
		~ScopedWorkerPool() {
			if (Started) engine::parallel::Jobs::Stop();
			engine::parallel::SetForceSerialCompute(WasForced);
		}
	};
} // namespace scheduler_test

using namespace scheduler_test;

TEST_CASE("phases run in order regardless of registration order", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	std::vector<std::string> order;

	const Entity entity = store.Create();
	store.Set<Health>(entity, Health{100});

	// Registered back to front on purpose.
	scheduler.Add("d", Phase::PreRender, [&](Store &) { order.emplace_back("d"); });
	scheduler.Add("c", Phase::PostSimulation, [&](Store &) { order.emplace_back("c"); });
	scheduler.Add("b", Phase::Simulation, [&](Store &tickStore) {
		order.emplace_back("b");
		tickStore.Each<Health>([](Entity, Health &health) { health.Value -= 10; });
	});
	scheduler.Add("a", Phase::PreSimulation, [&](Store &) { order.emplace_back("a"); });

	scheduler.Tick(store, 0.016f);
	REQUIRE(order == std::vector<std::string>{"a", "b", "c", "d"});

	// A system mutates the store it is handed.
	scheduler.Tick(store, 0.016f);
	REQUIRE(store.Get<Health>(entity)->Value == 80);
}

TEST_CASE("a system body hot reload keeps its schedule position", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	std::vector<std::string> order;
	scheduler.Add("first", Phase::Simulation, [&](Store &) { order.emplace_back("old"); });
	scheduler.Add(
		"second",
		Phase::Simulation,
		[&](Store &) { order.emplace_back("second"); },
		SystemOrder{{}, {"first"}}
	);

	REQUIRE(scheduler.SystemRevision("first") == 1);
	REQUIRE(scheduler.Replace("first", 2, [&](Store &) { order.emplace_back("new"); }));
	REQUIRE_FALSE(scheduler.Replace("first", 2, [](Store &) {}));
	REQUIRE(scheduler.SystemRevision("first") == 2);
	scheduler.Tick(store, 0.016f);
	CHECK(order == std::vector<std::string>{"new", "second"});
}

TEST_CASE("replacing a running system keeps its callable alive until return", "[scheduler]") {
	struct Lifetime {
		bool *Running;
		bool *DestroyedDuringCall;
		~Lifetime() {
			if (*Running) *DestroyedDuringCall = true;
		}
	};
	Store store("test");
	bool running = false;
	bool destroyedDuringCall = false;
	bool replacementRan = false;
	Scheduler scheduler;
	auto lifetime = std::make_shared<Lifetime>(&running, &destroyedDuringCall);
	scheduler.Add("self", Phase::Input, [&, lifetime](Store &) {
		running = true;
		struct RunningGuard {
			bool *Running;
			~RunningGuard() {
				*Running = false;
			}
		} guard{&running};
		auto *target = &scheduler;
		auto *newBodyRan = &replacementRan;
		CHECK(target->Replace("self", 2, [newBodyRan](Store &) { *newBodyRan = true; }));
	});
	lifetime.reset();
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK_FALSE(destroyedDuringCall);
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(replacementRan);
}

TEST_CASE("before and after edges order systems within one phase", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	std::vector<std::string> order;

	// Registered against the requested order so insertion cannot satisfy it.
	scheduler.Add("finish", Phase::PreRender, [&](Store &) { order.emplace_back("finish"); });
	scheduler.Add(
		"consume",
		Phase::PreRender,
		[&](Store &) { order.emplace_back("consume"); },
		SystemOrder{{"finish"}, {"derive"}}
	);
	scheduler.Add("derive", Phase::PreRender, [&](Store &) { order.emplace_back("derive"); });

	scheduler.Tick(store, 0.016f);
	REQUIRE(order == std::vector<std::string>{"derive", "consume", "finish"});
}

TEST_CASE("invalid system dependencies have actionable validation results", "[scheduler]") {
	SECTION("unknown system") {
		Scheduler scheduler;
		scheduler.Add("consumer", Phase::Simulation, [](Store &) {}, SystemOrder{{}, {"missing"}});
		const auto issue = scheduler.Validate();
		CHECK(issue.Status == SystemScheduleStatus::UnknownDependency);
		CHECK(issue.System == "consumer");
		CHECK(issue.Dependency == "missing");
	}

	SECTION("cross phase") {
		Scheduler scheduler;
		scheduler.Add("input", Phase::Input, [](Store &) {});
		scheduler.Add("simulation", Phase::Simulation, [](Store &) {}, SystemOrder{{}, {"input"}});
		CHECK(scheduler.Validate().Status == SystemScheduleStatus::CrossPhaseDependency);
	}

	SECTION("cycle") {
		Scheduler scheduler;
		scheduler.Add("a", Phase::Simulation, [](Store &) {}, SystemOrder{{}, {"b"}});
		scheduler.Add("b", Phase::Simulation, [](Store &) {}, SystemOrder{{}, {"a"}});
		CHECK(scheduler.Validate().Status == SystemScheduleStatus::Cycle);
	}

	SECTION("duplicate name") {
		Scheduler scheduler;
		scheduler.Add("same", Phase::Simulation, [](Store &) {});
		scheduler.Add("same", Phase::Simulation, [](Store &) {});
		CHECK(scheduler.Validate().Status == SystemScheduleStatus::DuplicateName);
	}
}

TEST_CASE("optional edges order modular systems only when both are installed", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	std::vector<std::string> order;

	scheduler.Add("host", Phase::Simulation, [&](Store &) { order.emplace_back("host"); });
	scheduler.Add(
		"module",
		Phase::Simulation,
		[&](Store &) { order.emplace_back("module"); },
		SystemOrder{{}, {}, {"host", "not-installed"}, {}}
	);

	REQUIRE(scheduler.Validate().Status == SystemScheduleStatus::Ready);
	scheduler.Tick(store, 0.016f);
	CHECK(order == std::vector<std::string>{"module", "host"});

	// A shared installer detects a system already in a phase before adding it.
	CHECK(scheduler.HasSystem("host", Phase::Simulation));
	CHECK_FALSE(scheduler.HasSystem("host", Phase::Input));
	CHECK_FALSE(scheduler.HasSystem("not-installed", Phase::Simulation));
}

TEST_CASE("independent read-only systems share a parallel wave", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	std::atomic<int> arrived = 0;
	std::atomic<int> overlapped = 0;
	std::atomic<int> sawStore = 0;

	const auto body = [&](const Store &world) {
		if (world.Name() == "test") {
			sawStore.fetch_add(1, std::memory_order_relaxed);
		}
		arrived.fetch_add(1, std::memory_order_release);
		const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
		while (arrived.load(std::memory_order_acquire) < 2 && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::yield();
		}
		if (arrived.load(std::memory_order_acquire) == 2) {
			overlapped.fetch_add(1, std::memory_order_relaxed);
		}
	};

	const bool startedPool = engine::parallel::Jobs::WorkerCount() == 0;
	if (startedPool) {
		engine::parallel::Jobs::Start(1);
	}
	scheduler.AddParallel("read-a", Phase::Simulation, body);
	scheduler.AddParallel("read-b", Phase::Simulation, body);
	scheduler.Tick(store, 0.016f);
	if (startedPool) {
		engine::parallel::Jobs::Stop();
	}

	CHECK(overlapped.load(std::memory_order_relaxed) == 2);
	CHECK(sawStore.load(std::memory_order_relaxed) == 2);
}

TEST_CASE("parallel system timings are reported on the frame owner", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	scheduler.AddParallel("read-a", Phase::Simulation, [](const Store &) {});
	scheduler.AddParallel("read-b", Phase::Simulation, [](const Store &) {});

	struct Collecting {
		Collecting() {
			FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			FrameGraph::SetEnabled(false);
		}
	} collecting;

	FrameGraph::BeginFrame();
	scheduler.Tick(store, 0.016f);
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	const auto first =
		std::find_if(spans.begin(), spans.end(), [](const auto &span) { return span.Name == "read-a"; });
	const auto second =
		std::find_if(spans.begin(), spans.end(), [](const auto &span) { return span.Name == "read-b"; });
	REQUIRE(first != spans.end());
	REQUIRE(second != spans.end());
	CHECK(first->Reported);
	CHECK(second->Reported);
}

TEST_CASE("the coarse frame graph keeps the systems a real tick ran", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	const auto work = [] { ENGINE_PROFILE_CAT("inside", engine::core::ProfileCategory::Physics); };
	std::vector<engine::core::ProfileCategory> seen;
	scheduler.Add("first", Phase::Simulation, [&](Store &) {
		seen.push_back(engine::core::CurrentSystem());
		work();
	});
	scheduler.SetCategory("first", engine::core::ProfileCategory::Physics);
	scheduler.Add("second", Phase::PostSimulation, [&](Store &) { work(); });

	FrameGraph::SetEnabled(true);
	FrameGraph::BeginFrame();
	scheduler.Tick(store, 0.016f);
	FrameGraph::EndFrame();
	std::vector<engine::core::FrameSpan> folded;
	engine::core::FoldToSystems(FrameGraph::Spans(), folded);
	FrameGraph::SetEnabled(false);

	const auto count = [&](std::string_view name) {
		return std::count_if(folded.begin(), folded.end(), [&](const auto &span) {
			return span.Name == name;
		});
	};
	CHECK(seen == std::vector{engine::core::ProfileCategory::Physics});
	CHECK(count(engine::core::SCHEDULER_SPAN) == 1);
	CHECK(count("first") == 1);
	CHECK(count("second") == 1);
	// Physics inside the physics system says nothing new. Inside the other it does.
	CHECK(count("inside") == 1);
}

// Phase order is fixed and does not need a named edge.
TEST_CASE("RunPhases runs a range and leaves the clock alone", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;

	std::vector<std::string> order;
	scheduler.Add("sim", Phase::Simulation, [&](Store &) { order.emplace_back("sim"); });
	scheduler.Add("draw", Phase::PreRender, [&](Store &) { order.emplace_back("draw"); });

	// What a client does: the simulation phases without the render ones, and
	// no time passing except where the caller says it does.
	scheduler.ClearTimings();
	scheduler.RunPhases(store, Phase::PreSimulation, Phase::PostSimulation);

	REQUIRE(order == std::vector<std::string>{"sim"});
	REQUIRE(store.Time().Tick == 0);

	scheduler.RunPhases(store, Phase::PreRender, Phase::PreRender);
	REQUIRE(order == std::vector<std::string>{"sim", "draw"});
	REQUIRE(store.Time().Tick == 0);
}

TEST_CASE("timing names survive registration growth for serial and parallel systems", "[scheduler]") {
	for (const bool parallel : {false, true}) {
		Store store("test");
		Scheduler scheduler;
		if (parallel) {
			scheduler.AddParallel("first", Phase::Input, [](const Store &) {});
		} else {
			scheduler.Add("first", Phase::Input, [](Store &) {});
		}

		scheduler.RunPhases(store, Phase::Input, Phase::Input);
		REQUIRE(scheduler.Timings().size() == 1);
		REQUIRE(scheduler.Timings()[0].Name == "first");
		const float firstMillisecondsBeforeGrowth = scheduler.Timings()[0].Milliseconds;

		for (size_t index = 0; index < 64; index++) {
			const std::string name = "render-" + std::to_string(index);
			if (parallel) {
				scheduler.AddParallel(name, Phase::Render, [](const Store &) {});
			} else {
				scheduler.Add(name, Phase::Render, [](Store &) {});
			}
		}
		REQUIRE(scheduler.Timings().size() == 1);
		CHECK(scheduler.Timings()[0].Name == "first");
		CHECK(std::isfinite(scheduler.Timings()[0].Milliseconds));
		CHECK(scheduler.Timings()[0].Milliseconds >= 0.0f);

		for (int run = 0; run < 2; run++) {
			scheduler.RunPhases(store, Phase::Input, Phase::Input);
			REQUIRE(scheduler.Timings().size() == 1);
			CHECK(scheduler.Timings()[0].Name == "first");
			CHECK(scheduler.Timings()[0].RunPhase == Phase::Input);
			CHECK(scheduler.Timings()[0].Milliseconds >= firstMillisecondsBeforeGrowth);
			for (const auto &timing : scheduler.Timings()) {
				CHECK(std::isfinite(timing.Milliseconds));
				CHECK(timing.Milliseconds >= 0.0f);
			}
		}

		if (parallel) {
			scheduler.AddParallel("shared", Phase::Input, [](const Store &) {});
			scheduler.AddParallel("shared", Phase::Render, [](const Store &) {});
		} else {
			scheduler.Add("shared", Phase::Input, [](Store &) {});
			scheduler.Add("shared", Phase::Render, [](Store &) {});
		}
		scheduler.RunPhases(store, Phase::Input, Phase::Input);
		REQUIRE(scheduler.Timings().size() == 2);
		CHECK(scheduler.Timings()[0].Name == "first");
		CHECK(scheduler.Timings()[1].Name == "shared");
		CHECK(scheduler.Timings()[1].RunPhase == Phase::Input);
		for (const auto &timing : scheduler.Timings()) {
			CHECK(std::isfinite(timing.Milliseconds));
			CHECK(timing.Milliseconds >= 0.0f);
		}
		const float sharedMillisecondsBeforeRender = scheduler.Timings()[1].Milliseconds;
		scheduler.RunPhases(store, Phase::Render, Phase::Render);
		CHECK(scheduler.Timings()[1].Milliseconds >= sharedMillisecondsBeforeRender);
		for (const auto &timing : scheduler.Timings()) {
			CHECK(std::isfinite(timing.Milliseconds));
			CHECK(timing.Milliseconds >= 0.0f);
		}

		scheduler.ClearTimings();
		scheduler.RunPhases(store, Phase::Render, Phase::Render);
		REQUIRE(scheduler.Timings().size() == 65);
		CHECK(scheduler.Timings()[0].Name == "render-0");
		for (const auto &timing : scheduler.Timings()) {
			CHECK(std::isfinite(timing.Milliseconds));
			CHECK(timing.Milliseconds >= 0.0f);
		}
	}
}

TEST_CASE("long names with shared prefixes retain separate timing rows", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	const std::string prefix = "scheduler-name-prefix-longer-than-forty-characters";
	const std::string leftName = prefix + "-left";
	const std::string rightName = prefix + "-right";
	REQUIRE(prefix.size() >= 40);
	scheduler.Add(leftName, Phase::Input, [](Store &) {});
	scheduler.Add(rightName, Phase::Input, [](Store &) {});
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	REQUIRE(scheduler.Timings().size() == 2);
	CHECK(scheduler.Timings()[0].Name == std::string_view(leftName));
	CHECK(scheduler.Timings()[1].Name == std::string_view(rightName));

	for (size_t index = 0; index < 64; index++) {
		const std::string name = "growth-" + std::to_string(index);
		scheduler.Add(name, Phase::Render, [](Store &) {});
	}
	REQUIRE(scheduler.Timings().size() == 2);
	CHECK(scheduler.Timings()[0].Name == std::string_view(leftName));
	CHECK(scheduler.Timings()[1].Name == std::string_view(rightName));
	for (const auto &timing : scheduler.Timings()) {
		CHECK(std::isfinite(timing.Milliseconds));
		CHECK(timing.Milliseconds >= 0.0f);
	}

	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	REQUIRE(scheduler.Timings().size() == 2);
	CHECK(scheduler.Timings()[0].Name == std::string_view(leftName));
	CHECK(scheduler.Timings()[1].Name == std::string_view(rightName));
	for (const auto &timing : scheduler.Timings()) {
		CHECK(std::isfinite(timing.Milliseconds));
		CHECK(timing.Milliseconds >= 0.0f);
	}
}

TEST_CASE("timing groups keep first completion order and phase across reverse ranges", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	scheduler.Add("shared", Phase::Render, [](Store &) {});
	scheduler.Add("shared", Phase::Input, [](Store &) {});
	scheduler.Add("input-only", Phase::Input, [](Store &) {});

	scheduler.RunPhases(store, Phase::Render, Phase::Render);
	REQUIRE(scheduler.Timings().size() == 1);
	CHECK(scheduler.Timings()[0].Name == "shared");
	CHECK(scheduler.Timings()[0].RunPhase == Phase::Render);

	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	REQUIRE(scheduler.Timings().size() == 2);
	CHECK(scheduler.Timings()[0].Name == "shared");
	CHECK(scheduler.Timings()[0].RunPhase == Phase::Render);
	CHECK(scheduler.Timings()[1].Name == "input-only");
}

TEST_CASE("nested phase ranges share the name group of the first completed call", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	scheduler.Add("nested", Phase::Input, [&](Store &nestedStore) {
		scheduler.RunPhases(nestedStore, Phase::Simulation, Phase::Simulation);
	});
	scheduler.Add("nested", Phase::Simulation, [](Store &) {});

	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	REQUIRE(scheduler.Timings().size() == 1);
	CHECK(scheduler.Timings()[0].Name == "nested");
	CHECK(scheduler.Timings()[0].RunPhase == Phase::Simulation);
}

TEST_CASE("thrown systems leave completed rows intact for the next phase range", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	int failureAttempts = 0;
	scheduler.Add("before", Phase::Input, [](Store &) {});
	scheduler.Add("failure", Phase::Input, [&](Store &) {
		if (failureAttempts++ == 0) {
			throw std::runtime_error("first attempt");
		}
	});
	scheduler.Add("after", Phase::Input, [](Store &) {});

	CHECK_THROWS(scheduler.RunPhases(store, Phase::Input, Phase::Input));
	REQUIRE(scheduler.Timings().size() == 1);
	CHECK(scheduler.Timings()[0].Name == "before");

	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	REQUIRE(scheduler.Timings().size() == 3);
	CHECK(scheduler.Timings()[0].Name == "before");
	CHECK(scheduler.Timings()[1].Name == "failure");
	CHECK(scheduler.Timings()[2].Name == "after");
}

TEST_CASE("timing groups survive Add, AddParallel, replacement, and reset", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	int serialRuns = 0;
	int parallelRuns = 0;
	scheduler.Add("serial", Phase::Input, [&](Store &) { serialRuns = 1; });
	scheduler.RunPhases(store, Phase::Input, Phase::Input);

	scheduler.AddParallel("parallel", Phase::Render, [](const Store &) {});
	scheduler.Add("late", Phase::Render, [](Store &) {});
	CHECK(scheduler.Replace("serial", 2, [&](Store &) { serialRuns = 2; }));
	CHECK(scheduler.ReplaceParallel("parallel", 2, [&](const Store &) { parallelRuns++; }));
	scheduler.RunPhases(store, Phase::Input, Phase::Render);
	REQUIRE(scheduler.Timings().size() == 3);
	CHECK(serialRuns == 2);
	CHECK(parallelRuns == 1);
	CHECK(scheduler.Timings()[0].Name == "serial");
	CHECK(scheduler.Timings()[1].Name == "parallel");
	CHECK(scheduler.Timings()[2].Name == "late");

	scheduler.ClearTimings();
	scheduler.RunPhases(store, Phase::Render, Phase::Render);
	REQUIRE(scheduler.Timings().size() == 2);
	CHECK(scheduler.Timings()[0].Name == "parallel");
	CHECK(scheduler.Timings()[1].Name == "late");
}

TEST_CASE("scheduler copies rebind accumulated timing names to their own systems", "[scheduler]") {
	static_assert(std::is_nothrow_move_constructible_v<Scheduler>);
	static_assert(std::is_nothrow_move_assignable_v<Scheduler>);
	Store store("test");
	const std::string shortName = "shared-short";
	const std::string longName = "shared-long-system-name-with-more-than-forty-characters-total";
	REQUIRE(longName.size() >= 40);
	std::optional<Scheduler> copyConstructed;
	Scheduler copyAssigned;
	copyAssigned.Add("discarded", Phase::Input, [](Store &) {});
	copyAssigned.RunPhases(store, Phase::Input, Phase::Input);

	{
		Scheduler source;
		source.Add(shortName, Phase::Input, [](Store &) {});
		source.Add(shortName, Phase::Render, [](Store &) {});
		source.AddParallel(longName, Phase::Input, [](const Store &) {});
		source.AddParallel(longName, Phase::Render, [](const Store &) {});
		source.RunPhases(store, Phase::Render, Phase::Render);
		source.RunPhases(store, Phase::Input, Phase::Input);
		REQUIRE(source.Timings().size() == 2);
		CHECK(source.Timings()[0].RunPhase == Phase::Render);
		CHECK(source.Timings()[1].RunPhase == Phase::Render);
		copyConstructed.emplace(source);
		copyAssigned = source;
		REQUIRE(copyConstructed->Timings().size() == source.Timings().size());
		REQUIRE(copyAssigned.Timings().size() == source.Timings().size());
		for (size_t index = 0; index < source.Timings().size(); ++index) {
			CHECK(copyConstructed->Timings()[index].Name.data() != source.Timings()[index].Name.data());
			CHECK(copyAssigned.Timings()[index].Name.data() != source.Timings()[index].Name.data());
		}
	}

	const auto checkSourceRows = [&](const Scheduler &scheduler) {
		REQUIRE(scheduler.Timings().size() == 2);
		CHECK(scheduler.Timings()[0].Name == shortName);
		CHECK(scheduler.Timings()[0].RunPhase == Phase::Render);
		CHECK(scheduler.Timings()[1].Name == longName);
		CHECK(scheduler.Timings()[1].RunPhase == Phase::Render);
	};
	REQUIRE(copyConstructed.has_value());
	checkSourceRows(*copyConstructed);
	checkSourceRows(copyAssigned);

	copyConstructed->RunPhases(store, Phase::Input, Phase::Input);
	checkSourceRows(*copyConstructed);
	const Scheduler &sameScheduler = copyAssigned;
	copyAssigned = sameScheduler;
	checkSourceRows(copyAssigned);

	copyConstructed->Add("copy-only", Phase::Input, [](Store &) {});
	CHECK(copyConstructed->SystemCount() == 5);
	CHECK(copyAssigned.SystemCount() == 4);
	copyConstructed->ClearTimings();
	copyConstructed->RunPhases(store, Phase::Input, Phase::Input);
	REQUIRE(copyConstructed->Timings().size() == 3);
	CHECK(copyConstructed->Timings()[0].Name == shortName);
	CHECK(copyConstructed->Timings()[0].RunPhase == Phase::Input);
	CHECK(copyConstructed->Timings()[1].Name == longName);
	CHECK(copyConstructed->Timings()[1].RunPhase == Phase::Input);
	CHECK(copyConstructed->Timings()[2].Name == "copy-only");
	checkSourceRows(copyAssigned);

	Scheduler moved(std::move(copyAssigned));
	checkSourceRows(moved);
	Scheduler moveAssigned;
	moveAssigned = std::move(moved);
	checkSourceRows(moveAssigned);
}

TEST_CASE("failed scheduler copy assignment preserves destination state", "[scheduler]") {
	Store store("test");
	bool throwCopies = false;
	int sourceRuns = 0;
	int destinationRuns = 0;

	Scheduler source;
	source.Add("source", Phase::Input, Scheduler::System{ThrowOnCopy{throwCopies, sourceRuns}});
	source.RunPhases(store, Phase::Input, Phase::Input);

	Scheduler destination;
	destination.Add("destination", Phase::Render, [&](Store &) { ++destinationRuns; });
	destination.RunPhases(store, Phase::Render, Phase::Render);
	REQUIRE(destination.Timings().size() == 1);
	const double retainedMilliseconds = destination.Timings()[0].Milliseconds;

	throwCopies = true;
	CHECK_THROWS_AS(destination = source, std::runtime_error);
	throwCopies = false;

	REQUIRE(destination.SystemCount() == 1);
	REQUIRE(destination.Timings().size() == 1);
	CHECK(destination.Timings()[0].Name == "destination");
	CHECK(destination.Timings()[0].RunPhase == Phase::Render);
	CHECK(destination.Timings()[0].Milliseconds == retainedMilliseconds);
	CHECK(destinationRuns == 1);
	destination.RunPhases(store, Phase::Render, Phase::Render);
	CHECK(destinationRuns == 2);
	REQUIRE(destination.Timings().size() == 1);
	CHECK(destination.Timings()[0].Name == "destination");
	CHECK(destination.Timings()[0].RunPhase == Phase::Render);

	CHECK(source.SystemCount() == 1);
	REQUIRE(source.Timings().size() == 1);
	CHECK(source.Timings()[0].Name == "source");
	source.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(sourceRuns == 2);
}

TEST_CASE("every system is timed, one row per system for each frame", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;

	scheduler.Add("first", Phase::Simulation, [](Store &) {});
	scheduler.Add("second", Phase::PreRender, [](Store &) {});

	scheduler.Tick(store, 0.016f);
	scheduler.Tick(store, 0.016f);

	// This run's rows, not every run's.
	const auto &timings = scheduler.Timings();
	REQUIRE(timings.size() == 2);
	REQUIRE(timings[0].Name == "first");
	REQUIRE(timings[0].RunPhase == Phase::Simulation);
	REQUIRE(timings[1].Name == "second");
	REQUIRE(timings[1].RunPhase == Phase::PreRender);

	// Three ticks owed by one frame is one row showing what the system cost
	// that frame, not the last of three identical rows.
	scheduler.ClearTimings();
	for (int tick = 0; tick < 3; tick++) {
		scheduler.RunPhases(store, Phase::PreSimulation, Phase::PostSimulation);
	}
	REQUIRE(scheduler.Timings().size() == 1);
	REQUIRE(scheduler.Timings()[0].Name == "first");
}

TEST_CASE("systems appear in the frame graph without their own instrumentation", "[scheduler]") {
	Store store("test");
	Scheduler scheduler;
	scheduler.Add("uninstrumented", Phase::Simulation, [](Store &) {});

	// Disabling clears the published frame, so the assertions have to run
	// while collection is still on. The guard is what turns it back off.
	struct Collecting {
		Collecting() {
			FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			FrameGraph::SetEnabled(false);
		}
	} collecting;

	FrameGraph::BeginFrame();
	scheduler.Tick(store, 0.016f);
	FrameGraph::EndFrame();

	// The scheduler, a span per phase, and the system inside its own. Four
	// phases run even when only one holds a system: an empty phase costing
	// nothing is worth seeing, because a phase that suddenly costs something is
	// how a bottleneck announces itself.
	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 9);

	REQUIRE(spans[0].Name == "ecs.systems");
	REQUIRE(spans[0].Depth == 0);
	REQUIRE(spans[0].Category == engine::core::ProfileCategory::ECS);

	// Phases in declaration order, each a child of the scheduler.
	REQUIRE(spans[1].Name == "input");
	REQUIRE(spans[2].Name == "simulation");
	REQUIRE(spans[4].Name == "physics");
	REQUIRE(spans[5].Name == "animation");
	REQUIRE(spans[6].Name == "replication");
	REQUIRE(spans[7].Name == "render preparation");
	REQUIRE(spans[8].Name == "render");
	for (size_t index : {1u, 2u, 4u, 5u, 6u, 7u, 8u}) {
		REQUIRE(spans[index].Depth == 1);
		REQUIRE(spans[index].Category == engine::core::ProfileCategory::ECS);
	}

	// The system sits under its phase rather than under the scheduler, which is
	// what makes "which phase" answerable before "which system".
	REQUIRE(spans[3].Name == "uninstrumented");
	REQUIRE(spans[3].Depth == 2);
	REQUIRE(spans[3].Category == engine::core::ProfileCategory::ECS);
}

TEST_CASE("a system's time is ECS time unless it is filed under its own category", "[scheduler]") {
	// Each engine and game system runs through the scheduler, so a slow system
	// is ECS time and the category bar has to say so, apart from the driver's
	// own machinery and from the systems that name a category.
	Store store("test");
	Scheduler scheduler;
	scheduler.Add("busy", Phase::Simulation, [](Store &) {
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	});
	scheduler.Add("sheets", Phase::Simulation, [](Store &) {
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	});
	scheduler.SetCategory("sheets", engine::core::ProfileCategory::Cloth);

	struct Collecting {
		Collecting() {
			FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			FrameGraph::SetEnabled(false);
		}
	} collecting;

	FrameGraph::BeginFrame();
	scheduler.Tick(store, 0.016f);
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	const auto sheets = std::ranges::find(spans, "sheets", &engine::core::FrameSpan::Name);
	REQUIRE(sheets != spans.end());
	CHECK(sheets->Category == engine::core::ProfileCategory::Cloth);
	const auto busy = std::ranges::find(spans, "busy", &engine::core::FrameSpan::Name);
	REQUIRE(busy != spans.end());
	CHECK(busy->Category == engine::core::ProfileCategory::ECS);
	REQUIRE(FrameGraph::CategoryMilliseconds(engine::core::ProfileCategory::ECS) >= 1.0f);
	REQUIRE(FrameGraph::CategoryMilliseconds(engine::core::ProfileCategory::Simulation) == 0.0f);
}

TEST_CASE("scheduler replacement permits callback destruction to edit registrations", "[scheduler]") {
	struct OnDestroy {
		Scheduler *Systems;
		std::shared_ptr<bool> Armed;
		std::shared_ptr<bool> Replaced;
		bool Parallel = false;
		bool ReplaceAgain = false;

		~OnDestroy() {
			if (!*Armed) return;
			*Armed = false;
			if (ReplaceAgain) {
				*Replaced = Parallel ? Systems->ReplaceParallel("reentrant", 10, [](const Store &) {})
									 : Systems->Replace("reentrant", 10, [](Store &) {});
				return;
			}
			for (int index = 0; index < 100; ++index)
				Systems->Add("callback-" + std::to_string(index), Phase::Simulation, [](Store &) {});
		}
		void operator()(Store &) const {}
		void operator()(const Store &) const {}
	};

	Scheduler scheduler;
	auto armed = std::make_shared<bool>(false);
	auto replaced = std::make_shared<bool>(false);
	bool parallel = false;
	bool replaceAgain = false;
	SECTION("serial registration") {}
	SECTION("parallel registration") {
		parallel = true;
	}
	SECTION("serial reentrant replacement") {
		replaceAgain = true;
	}
	SECTION("parallel reentrant replacement") {
		parallel = true;
		replaceAgain = true;
	}
	if (parallel)
		scheduler.AddParallel(
			"reentrant", Phase::Simulation, OnDestroy{&scheduler, armed, replaced, parallel, replaceAgain}
		);
	else
		scheduler.Add(
			"reentrant", Phase::Simulation, OnDestroy{&scheduler, armed, replaced, parallel, replaceAgain}
		);
	*armed = true;
	if (parallel)
		REQUIRE(scheduler.ReplaceParallel("reentrant", 9, [](const Store &) {}));
	else
		REQUIRE(scheduler.Replace("reentrant", 9, [](Store &) {}));
	CHECK_FALSE(*armed);
	CHECK(scheduler.SystemRevision("reentrant") == (replaceAgain ? 10 : 9));
	if (replaceAgain) CHECK(*replaced);
}

TEST_CASE("nested scheduler rebuild keeps the outer schedule", "[scheduler-lifetime]") {
	Store store("test");
	Scheduler scheduler;
	bool nested = false;
	int first = 0;
	int second = 0;
	int late = 0;
	scheduler.Add("first", Phase::Input, [&](Store &current) {
		++first;
		if (nested) return;
		nested = true;
		scheduler.Add("late", Phase::Input, [&](Store &) { ++late; });
		scheduler.RunPhases(current, Phase::Input, Phase::Input);
	});
	scheduler.Add("second", Phase::Input, [&](Store &) { ++second; });
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(first == 2);
	CHECK(second == 2);
	CHECK(late == 1);
}

TEST_CASE("system callable state survives across scheduler runs", "[scheduler-lifetime]") {
	Store store("test");
	Scheduler scheduler;
	std::vector<int> values;
	scheduler.Add("state", Phase::Input, [count = 0, &values](Store &) mutable {
		values.push_back(++count);
	});
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(values == std::vector<int>{1, 2});
}

TEST_CASE(
	"parallel scheduler callbacks can add systems without corrupting registrations", "[scheduler-lifetime]"
) {
	Store store("test");
	Scheduler scheduler;
	std::atomic<int> arrived = 0;
	std::atomic<int> overlapped = 0;
	ScopedWorkerPool workers;
	for (int i = 0; i < 2; ++i) {
		scheduler.AddParallel("reader-" + std::to_string(i), Phase::Input, [&, i](const Store &) {
			arrived.fetch_add(1, std::memory_order_release);
			const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
			while (arrived.load(std::memory_order_acquire) != 2 &&
				   std::chrono::steady_clock::now() < deadline)
				std::this_thread::yield();
			if (arrived.load(std::memory_order_acquire) == 2) ++overlapped;
			for (int n = 0; n < 25; ++n)
				scheduler.Add(
					"added-" + std::to_string(i) + "-" + std::to_string(n), Phase::Render, [](Store &) {}
				);
		});
	}
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(arrived.load() == 2);
	CHECK(overlapped.load() == 2);
	CHECK(scheduler.SystemCount() == 52);
	CHECK(scheduler.Validate().Status == SystemScheduleStatus::Ready);
}

TEST_CASE(
	"replacing a scheduler during a callback does not record old work in the replacement",
	"[scheduler-assignment]"
) {
	Store store("test");
	Scheduler scheduler;
	Scheduler replacement;
	int replacementRuns = 0;
	replacement.Add("new", Phase::Input, [&](Store &) { ++replacementRuns; });
	scheduler.Add("old", Phase::Input, [&](Store &) { scheduler = std::move(replacement); });
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(scheduler.Timings().empty());
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(replacementRuns == 1);
	REQUIRE(scheduler.Timings().size() == 1);
	CHECK(scheduler.Timings()[0].Name == "new");
}

TEST_CASE("scheduler assignment keeps the recorded system label alive", "[scheduler-assignment]") {
	Store store("test");
	Scheduler scheduler;
	Scheduler replacement;
	replacement.Add("replacement", Phase::Input, [](Store &) {});
	scheduler.Add("old system with a long label that uses heap storage", Phase::Input, [&](Store &) {
		scheduler = std::move(replacement);
	});
	FrameGraph::SetEnabled(true);
	FrameGraph::BeginFrame();
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	FrameGraph::EndFrame();
	const auto &spans = FrameGraph::Spans();
	CHECK(std::any_of(spans.begin(), spans.end(), [](const auto &span) {
		return span.Name == "old system with a long label that uses heap storage";
	}));
	FrameGraph::SetEnabled(false);
}

TEST_CASE("replacement before a later system is visible in the same run", "[scheduler-lifetime]") {
	Store store("test");
	Scheduler scheduler;
	int value = 0;
	scheduler.Add("first", Phase::Input, [&](Store &) {
		CHECK(scheduler.Replace("second", 2, [&](Store &) { value = 2; }));
	});
	scheduler.Add("second", Phase::Input, [&](Store &) { value = 1; });
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(value == 2);
}

TEST_CASE("scheduler copy refuses another thread's active callable", "[scheduler-copy-boundary]") {
	Scheduler scheduler;
	std::atomic<bool> entered = false;
	std::atomic<bool> release = false;
	scheduler.Add("running", Phase::Input, [&](Store &) {
		entered.store(true, std::memory_order_release);
		const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
		while (!release.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
			std::this_thread::yield();
	});
	std::thread runner([&] {
		Store store("worker");
		scheduler.RunPhases(store, Phase::Input, Phase::Input);
	});
	const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
	while (!entered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
		std::this_thread::yield();
	bool refused = false;
	try {
		Scheduler copy(scheduler);
	} catch (const std::logic_error &) {
		refused = true;
	}
	release.store(true, std::memory_order_release);
	runner.join();
	CHECK(entered.load());
	CHECK(refused);
	CHECK_NOTHROW(Scheduler{scheduler});
}

TEST_CASE("scheduler copy permits a same-thread active callable", "[scheduler-copy-boundary]") {
	Store store("test");
	Scheduler scheduler;
	bool copied = false;
	scheduler.Add("running", Phase::Input, [&](Store &) {
		Scheduler copy(scheduler);
		copied = copy.SystemCount() == 1;
	});
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(copied);
}

TEST_CASE("scheduler copy does not hold the state lock across target copies", "[scheduler-copy-boundary]") {
	struct Probe {
		Scheduler *Owner;
		std::shared_ptr<bool> Armed;
		std::shared_ptr<std::atomic<bool>> Observed;
		std::shared_ptr<std::thread> Reader;
		std::shared_ptr<bool> CompletedInsideCopy;
		Probe(
			Scheduler *owner,
			std::shared_ptr<bool> armed,
			std::shared_ptr<std::atomic<bool>> observed,
			std::shared_ptr<std::thread> reader,
			std::shared_ptr<bool> completed
		)
			: Owner(owner), Armed(std::move(armed)), Observed(std::move(observed)), Reader(std::move(reader)),
			  CompletedInsideCopy(std::move(completed)) {}
		Probe(const Probe &other)
			: Owner(other.Owner), Armed(other.Armed), Observed(other.Observed), Reader(other.Reader),
			  CompletedInsideCopy(other.CompletedInsideCopy) {
			if (*Armed) {
				Scheduler *owner = Owner;
				auto observed = Observed;
				*Reader = std::thread([owner, observed] {
					observed->store(owner->HasSystem("probe", Phase::Input));
				});
				const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
				while (!Observed->load() && std::chrono::steady_clock::now() < deadline)
					std::this_thread::yield();
				*CompletedInsideCopy = Observed->load();
			}
		}
		void operator()(Store &) const {}
	};
	Scheduler scheduler;
	auto armed = std::make_shared<bool>(false);
	auto observed = std::make_shared<std::atomic<bool>>(false);
	auto reader = std::make_shared<std::thread>();
	struct JoinReader {
		std::shared_ptr<std::thread> Reader;
		~JoinReader() {
			if (Reader->joinable()) Reader->join();
		}
	} join{reader};
	auto completed = std::make_shared<bool>(false);
	scheduler.Add("probe", Phase::Input, Probe(&scheduler, armed, observed, reader, completed));
	*armed = true;
	Scheduler copy(scheduler);
	reader->join();
	CHECK(*completed);
	CHECK(observed->load());
	CHECK(copy.SystemCount() == 1);
}

TEST_CASE("scheduler refuses concurrent invocation of the same callable", "[scheduler-copy-boundary]") {
	Scheduler scheduler;
	std::atomic<bool> entered = false;
	std::atomic<bool> release = false;
	scheduler.Add("running", Phase::Input, [&](Store &) {
		entered.store(true, std::memory_order_release);
		const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
		while (!release.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
			std::this_thread::yield();
	});
	std::thread runner([&] {
		Store store("worker");
		scheduler.RunPhases(store, Phase::Input, Phase::Input);
	});
	const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
	while (!entered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
		std::this_thread::yield();
	Store store("main");
	const bool active = entered.load();
	bool refused = false;
	try {
		scheduler.RunPhases(store, Phase::Input, Phase::Input);
	} catch (const std::logic_error &) {
		refused = true;
	}
	release.store(true, std::memory_order_release);
	runner.join();
	CHECK(active);
	CHECK(refused);
}

TEST_CASE("scheduler refuses callback reentry while a callable is copied", "[scheduler-copy-boundary]") {
	struct Probe {
		Scheduler *Owner;
		Store *World;
		std::shared_ptr<bool> Armed;
		std::shared_ptr<bool> Refused;
		Probe(Scheduler *owner, Store *world, std::shared_ptr<bool> armed, std::shared_ptr<bool> refused)
			: Owner(owner), World(world), Armed(std::move(armed)), Refused(std::move(refused)) {}
		Probe(const Probe &other)
			: Owner(other.Owner), World(other.World), Armed(other.Armed), Refused(other.Refused) {
			if (*Armed) {
				try {
					Owner->RunPhases(*World, Phase::Input, Phase::Input);
				} catch (const std::logic_error &) {
					*Refused = true;
				}
			}
		}
		void operator()(Store &) const {}
	};
	Store store("test");
	Scheduler scheduler;
	auto armed = std::make_shared<bool>(false);
	auto refused = std::make_shared<bool>(false);
	scheduler.Add("probe", Phase::Input, Probe(&scheduler, &store, armed, refused));
	*armed = true;
	Scheduler copy(scheduler);
	CHECK(*refused);
	CHECK_NOTHROW(scheduler.RunPhases(store, Phase::Input, Phase::Input));
}

TEST_CASE(
	"nested self replacement retains the old callable through the outer return", "[scheduler-lifetime]"
) {
	struct Witness {
		bool *Running;
		bool *DestroyedDuringCall;
		~Witness() {
			if (*Running) *DestroyedDuringCall = true;
		}
	};
	Store store("test");
	bool running = false;
	bool destroyedDuringCall = false;
	bool nested = false;
	bool survivedNestedReturn = false;
	Scheduler scheduler;
	auto witness = std::make_shared<Witness>(&running, &destroyedDuringCall);
	scheduler.Add("self", Phase::Input, [&, witness](Store &world) {
		if (nested) {
			scheduler.Replace("self", 2, [](Store &) {});
			return;
		}
		running = true;
		struct Clear {
			bool *Value;
			~Clear() {
				*Value = false;
			}
		} clear{&running};
		nested = true;
		scheduler.RunPhases(world, Phase::Input, Phase::Input);
		survivedNestedReturn = !destroyedDuringCall;
	});
	witness.reset();
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(survivedNestedReturn);
	CHECK_FALSE(destroyedDuringCall);
}

TEST_CASE("parallel self replacement keeps the running callable alive", "[scheduler-lifetime]") {
	struct Lifetime {
		std::atomic<bool> *Running;
		std::atomic<bool> *DestroyedDuringCall;
		~Lifetime() {
			if (Running->load()) DestroyedDuringCall->store(true);
		}
	};
	Store store("test");
	std::array<std::atomic<bool>, 2> running{};
	std::atomic<int> started = 0;
	std::atomic<int> replaced = 0;
	std::atomic<int> ranOnWorker = 0;
	std::atomic<bool> destroyedDuringCall = false;
	const auto ownerThread = std::this_thread::get_id();
	Scheduler scheduler;

	// Two identical systems that each wait for the other before replacing
	// themselves, so they overlap and one of them is on a worker whichever
	// thread happens to pick up which.
	for (size_t index = 0; index < running.size(); index++) {
		const std::string name = "self-" + std::to_string(index);
		auto lifetime = std::make_shared<Lifetime>(&running[index], &destroyedDuringCall);
		scheduler.AddParallel(name, Phase::Input, [&, index, name, lifetime](const Store &) {
			if (std::this_thread::get_id() != ownerThread) ranOnWorker.fetch_add(1);
			running[index].store(true);
			struct RunningGuard {
				std::atomic<bool> *Running;
				~RunningGuard() {
					Running->store(false);
				}
			} guard{&running[index]};
			started.fetch_add(1, std::memory_order_acq_rel);
			const auto deadline = std::chrono::steady_clock::now() + HANG_GUARD;
			while (started.load(std::memory_order_acquire) < 2 && std::chrono::steady_clock::now() < deadline)
				std::this_thread::yield();
			if (scheduler.ReplaceParallel(name, 2, [](const Store &) {})) replaced.fetch_add(1);
		});
	}
	ScopedWorkerPool workers;
	scheduler.RunPhases(store, Phase::Input, Phase::Input);
	CHECK(ranOnWorker.load() >= 1);
	CHECK(replaced.load() == 2);
	CHECK_FALSE(destroyedDuringCall.load());
	CHECK(scheduler.SystemRevision("self-0") == 2);
	CHECK(scheduler.SystemRevision("self-1") == 2);
}

TEST_CASE("the delta profiler tells systems that write from those that only work", "[ecs][scheduler]") {
	using engine::core::DeltaProfile;
	struct Moved {
		int Value = 0;
	};
	Store store("updates");
	store.Observe<Moved>();
	const Entity entity = store.Create();
	store.Set(entity, Moved{});
	store.ClearChanges();

	Scheduler scheduler;
	scheduler.Add("writes", Phase::Simulation, [entity](Store &world) {
		world.GetMutable<Moved>(entity)->Value++;
		world.GetMutable<Moved>(entity)->Value++;
	});
	// Waits longer than a look takes, and finds nothing to do.
	scheduler.Add("searches", Phase::Simulation, [](Store &) {
		const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(200);
		while (std::chrono::steady_clock::now() < until) {}
	});
	DeltaProfile::SetEnabled(true);
	DeltaProfile::Reset();
	for (int tick = 0; tick < 3; tick++) {
		scheduler.Tick(store, 0.1f);
		store.ClearChanges();
		DeltaProfile::EndFrame();
	}
	// The same value written again is a write and nothing new.
	store.GetMutable<Moved>(entity);
	store.ClearChanges();
	DeltaProfile::EndFrame();
	// A row that goes to another table and back.
	struct Tag {};
	store.Set(entity, Tag{});
	store.Remove<Tag>(entity);
	store.ClearChanges();
	DeltaProfile::EndFrame();
	// A tick in which nobody writes leaves no row of its own.
	store.ClearChanges();
	DeltaProfile::EndFrame();
	engine::core::DeltaSample sample;
	DeltaProfile::Read(sample);
	DeltaProfile::SetEnabled(false);

	const auto total = [&sample](std::string_view name) {
		for (const engine::core::DeltaSource &source : sample.Sources)
			if (source.Name == name) return source.Total;
		return engine::core::DeltaCount{};
	};
	CHECK(total("system.writes") == engine::core::DeltaCount{3, 3, 3});
	CHECK(total("system.searches") == engine::core::DeltaCount{3, 3, 0});
	CHECK(total("ecs.rows.moved") == engine::core::DeltaCount{1, 2, 2});
	engine::core::DeltaCount written;
	for (const engine::core::DeltaSource &source : sample.Sources)
		if (source.Name.starts_with("ecs.written.") && source.Name.ends_with("Moved")) written = source.Total;
	// Two writes a tick to one entity, and then the empty one.
	CHECK(written == engine::core::DeltaCount{4, 7, 3});
	CHECK(sample.Frames.back() == engine::core::DeltaCount{});
}

TEST_CASE("the delta profiler tells new values from old ones among many rows", "[ecs][scheduler]") {
	using engine::core::DeltaProfile;
	struct Placed {
		uint64_t Value = 0;
	};
	Store store("updates.many");
	store.Observe<Placed>();
	constexpr size_t MANY = 10'000;
	std::vector<Entity> rows;
	for (size_t at = 0; at < MANY; at++) {
		// A client has both kinds in one world.
		rows.push_back(at % 2 == 0 ? store.Create() : store.CreatePredicted());
		store.Set(rows.back(), Placed{at});
	}
	const auto writeAll = [&](size_t changed) {
		for (size_t at = 0; at < MANY; at++) {
			Placed *value = store.GetMutable<Placed>(rows[at]);
			if (at < changed) value->Value += MANY;
		}
		store.ClearChanges();
		DeltaProfile::EndFrame();
	};
	DeltaProfile::SetEnabled(true);
	DeltaProfile::Reset();
	writeAll(0);
	DeltaProfile::Reset();
	writeAll(0);
	writeAll(123);
	engine::core::DeltaSample sample;
	DeltaProfile::Read(sample);
	DeltaProfile::SetEnabled(false);
	engine::core::DeltaCount written;
	for (const engine::core::DeltaSource &source : sample.Sources)
		if (source.Name.starts_with("ecs.written.") && source.Name.ends_with("Placed"))
			written = source.Total;
	CHECK(written == engine::core::DeltaCount{2, 2 * MANY, 123});
}

TEST_CASE("scheduler registration witness tracks edits and assignment", "[ecs][scheduler]") {
	Scheduler scheduler;
	auto revision = scheduler.RegistrationRevision();
	scheduler.Add("serial", Phase::Simulation, [](Store &) {});
	CHECK(scheduler.RegistrationRevision() != revision);
	revision = scheduler.RegistrationRevision();
	CHECK_FALSE(scheduler.Replace("serial", 1, [](Store &) {}));
	CHECK(scheduler.RegistrationRevision() == revision);
	REQUIRE(scheduler.Replace("serial", 2, [](Store &) {}));
	CHECK(scheduler.RegistrationRevision() != revision);
	revision = scheduler.RegistrationRevision();
	scheduler.AddParallel("parallel", Phase::Simulation, [](const Store &) {});
	CHECK(scheduler.RegistrationRevision() != revision);
	revision = scheduler.RegistrationRevision();
	REQUIRE(scheduler.ReplaceParallel("parallel", 2, [](const Store &) {}));
	CHECK(scheduler.RegistrationRevision() != revision);
	Store store("scheduler_registration_witness");
	revision = scheduler.RegistrationRevision();
	scheduler.Tick(store, 0.1f);
	scheduler.ClearTimings();
	CHECK(scheduler.RegistrationRevision() == revision);

	Scheduler replacement;
	replacement.Add("other", Phase::Simulation, [](Store &) {});
	scheduler = replacement;
	CHECK(scheduler.RegistrationRevision() != revision);
	revision = scheduler.RegistrationRevision();
	scheduler = std::move(replacement);
	CHECK(scheduler.RegistrationRevision() != revision);
}

TEST_CASE("world replacement preserves portable callable state mode and revision", "[ecs][scheduler]") {
	Scheduler original;
	Store oldStore("scheduler_old_world");
	int portableCalls = 0;
	int parallelCalls = 0;
	int staleCalls = 0;
	int newCalls = 0;
	original.Add("portable", Phase::Simulation, [](Store &) {});
	REQUIRE(original.Replace("portable", 7, [&, count = 10](Store &) mutable { portableCalls = ++count; }));
	original.AddParallel("read-only", Phase::Simulation, [&](const Store &) { ++parallelCalls; });
	original.RunPhases(oldStore, Phase::Simulation, Phase::Simulation);
	CHECK(portableCalls == 11);
	original.Add(
		"bound",
		Phase::Simulation,
		[&](Store &) { ++staleCalls; },
		{},
		engine::ecs::SystemLifetime::WorldBound
	);

	Scheduler replacement;
	replacement.AddParallel("portable", Phase::Simulation, [&](const Store &) { portableCalls = -1; });
	replacement.Add("read-only", Phase::Simulation, [&](Store &) { parallelCalls = -1; });
	replacement.Add("new", Phase::Input, [&](Store &) { ++newCalls; });
	REQUIRE(replacement.PreserveForWorldReplacement(original).Status == SystemScheduleStatus::Ready);
	CHECK(replacement.SystemCount() == 3);
	CHECK(replacement.SystemRevision("portable") == 7);
	CHECK_FALSE(replacement.HasSystem("bound", Phase::Simulation));
	Store newStore("scheduler_new_world");
	replacement.RunPhases(newStore, Phase::Input, Phase::Simulation);
	CHECK(portableCalls == 12);
	CHECK(parallelCalls == 2);
	CHECK(staleCalls == 0);
	CHECK(newCalls == 1);
	CHECK_FALSE(replacement.ReplaceParallel("portable", 8, [](const Store &) {}));
	CHECK_FALSE(replacement.Replace("read-only", 2, [](Store &) {}));
}

TEST_CASE("world replacement validates dependencies after retiring world bindings", "[ecs][scheduler]") {
	Scheduler original;
	bool optional = false;
	bool ambiguous = false;
	bool wrongLifetime = false;
	bool wrongMode = false;
	SECTION("required dependency refuses replacement") {}
	SECTION("fresh world binding must declare its lifetime") {
		wrongLifetime = true;
	}
	SECTION("fresh world binding must retain its execution mode") {
		wrongMode = true;
	}
	SECTION("ambiguous fresh binding refuses replacement") {
		ambiguous = true;
	}
	SECTION("optional dependency permits retirement") {
		optional = true;
	}
	original.Add("bound", Phase::Simulation, [](Store &) {}, {}, engine::ecs::SystemLifetime::WorldBound);
	SystemOrder order;
	if (optional)
		order.AfterIfPresent = {"bound"};
	else
		order.After = {"bound"};
	original.Add("dependent", Phase::Simulation, [](Store &) {}, order);
	Scheduler replacement;
	replacement.Add("new", Phase::Input, [](Store &) {});
	if (ambiguous) {
		replacement.Add("bound", Phase::Simulation, [](Store &) {});
		replacement.Add("bound", Phase::Simulation, [](Store &) {});
	}
	if (wrongLifetime) replacement.Add("bound", Phase::Simulation, [](Store &) {});
	if (wrongMode)
		replacement.AddParallel(
			"bound", Phase::Simulation, [](const Store &) {}, {}, engine::ecs::SystemLifetime::WorldBound
		);
	const auto before = replacement.RegistrationRevision();
	const auto issue = replacement.PreserveForWorldReplacement(original);
	if (wrongLifetime || wrongMode) {
		CHECK(issue.Status == SystemScheduleStatus::IncompatibleBinding);
		CHECK(issue.System == "bound");
		CHECK(replacement.SystemCount() == 2);
		CHECK(replacement.RegistrationRevision() == before);
	} else if (ambiguous) {
		CHECK(issue.Status == SystemScheduleStatus::DuplicateName);
		CHECK(issue.System == "bound");
		CHECK(replacement.SystemCount() == 3);
		CHECK(replacement.RegistrationRevision() == before);
	} else if (optional) {
		CHECK(issue.Status == SystemScheduleStatus::Ready);
		CHECK(replacement.HasSystem("dependent", Phase::Simulation));
		CHECK_FALSE(replacement.HasSystem("bound", Phase::Simulation));
	} else {
		CHECK(issue.Status == SystemScheduleStatus::UnknownDependency);
		CHECK(issue.System == "dependent");
		CHECK(issue.Dependency == "bound");
		CHECK(replacement.SystemCount() == 1);
		CHECK(replacement.RegistrationRevision() == before);
	}
}
