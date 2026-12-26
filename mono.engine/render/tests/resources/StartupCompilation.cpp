#include "resources/StartupCompilation.hpp"

#include "pipeline/StartupPipelines.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <latch>
#include <semaphore>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.render.startupcompilation")

using namespace engine::render;

namespace {
	// How long a worker waits for the owner to release it. The owner releases
	// after a fixed number of its own callbacks, so this only bounds a broken
	// handshake; a loaded machine may take seconds to pump them.
	constexpr auto RELEASE_WAIT = std::chrono::seconds(60);

	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(2);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	};
}

TEST_CASE("startup compilation keeps callbacks on the owner while native work blocks", "[render][startup]") {
	const Pool pool;
	StartupCompilation compilation;
	const auto owner = std::this_thread::get_id();
	std::atomic_bool workerIsSeparate = false;
	std::binary_semaphore release(0);
	size_t heartbeats = 0;
	size_t lastCompleted = 0;
	bool allCallbacksOnOwner = true;
	bool stableTotal = true;
	bool ordered = true;
	const bool ready = compilation.Run(
		[&] {
			workerIsSeparate = std::this_thread::get_id() != owner;
			compilation.Plan(2);
			compilation.Operation("opaque.frag");
			if (!release.try_acquire_for(RELEASE_WAIT)) return false;
			compilation.Start("OpaquePipeline");
			compilation.Finish("OpaquePipeline");
			compilation.Start("weather-clouds.comp");
			compilation.Finish("weather-clouds.comp");
			return true;
		},
		[&](const StartupProgress &progress) {
			allCallbacksOnOwner &= std::this_thread::get_id() == owner;
			stableTotal &= progress.Total == 0 || progress.Total == 2;
			ordered &= progress.Completed >= lastCompleted && progress.Completed <= progress.Total;
			lastCompleted = progress.Completed;
			if (progress.ShaderName == "opaque.frag" && ++heartbeats == 3) release.release();
			return true;
		}
	);
	CHECK(ready);
	CHECK(workerIsSeparate);
	CHECK(allCallbacksOnOwner);
	CHECK(stableTotal);
	CHECK(ordered);
	CHECK(heartbeats >= 3);
	CHECK(lastCompleted == 2);
}

TEST_CASE(
	"startup cancellation joins after the current operation and never reports completion", "[render][startup]"
) {
	const Pool pool;
	StartupCompilation compilation;
	std::binary_semaphore release(0);
	bool reachedNextOperation = false;
	bool workerFinished = false;
	size_t lastCompleted = 0;
	bool cancelRequested = false;
	bool releasedAfterCancellation = false;
	const bool ready = compilation.Run(
		[&] {
			struct Finished {
				bool &Flag;
				~Finished() {
					Flag = true;
				}
			} finished{workerFinished};
			compilation.Plan(1);
			compilation.Start("opaque.frag");
			if (!release.try_acquire_for(RELEASE_WAIT)) return false;
			// Ended after the owner gave up, so it does not count.
			compilation.Finish("opaque.frag");
			compilation.Start("OpaquePipeline");
			reachedNextOperation = true;
			return true;
		},
		[&](const StartupProgress &progress) {
			lastCompleted = progress.Completed;
			if (progress.ShaderName.empty()) return true;
			if (!cancelRequested) {
				cancelRequested = true;
				return false;
			}
			// A second pump means the first callback's cancellation is published.
			if (!releasedAfterCancellation) release.release();
			releasedAfterCancellation = true;
			return false;
		}
	);
	CHECK_FALSE(ready);
	CHECK(workerFinished);
	CHECK(releasedAfterCancellation);
	CHECK_FALSE(reachedNextOperation);
	CHECK(lastCompleted == 0);
}

TEST_CASE("startup exceptions on either thread join before propagating", "[render][startup]") {
	const Pool pool;
	StartupCompilation failed;
	bool workerFinished = false;
	CHECK_THROWS_AS(
		failed.Run(
			[&]() -> bool {
				struct Finished {
					bool &Flag;
					~Finished() {
						Flag = true;
					}
				} finished{workerFinished};
				throw std::runtime_error("compile failed");
			},
			[](const auto &) { return true; }
		),
		std::runtime_error
	);
	CHECK(workerFinished);

	// An exception from the owner's callback cancels the worker and joins it
	// before it propagates.
	StartupCompilation blocked;
	std::atomic_bool blockedFinished = false;
	CHECK_THROWS_AS(
		blocked.Run(
			[&] {
				struct Finished {
					std::atomic_bool &Flag;
					~Finished() {
						Flag = true;
					}
				} finished{blockedFinished};
				for (;;) {
					blocked.Operation("blocked.frag");
					std::this_thread::yield();
				}
				return true;
			},
			[](const auto &) -> bool { throw std::runtime_error("popup failed"); }
		),
		std::runtime_error
	);
	CHECK(blockedFinished);

	// A fresh attempt starts with empty progress.
	StartupCompilation retry;
	CHECK(retry.Run(
		[&] {
			retry.Plan(1);
			retry.Start("retry.frag");
			retry.Finish("retry.frag");
			return true;
		},
		[](const StartupProgress &progress) { return progress.Completed <= progress.Total; }
	));
}

TEST_CASE("startup without a progress callback stays synchronous", "[render][startup]") {
	StartupCompilation compilation;
	const auto owner = std::this_thread::get_id();
	CHECK(compilation.Run([&] { return std::this_thread::get_id() == owner; }, {}));
}

TEST_CASE("startup without workers pumps the owner between operations", "[render][startup]") {
	const auto owner = std::this_thread::get_id();
	const auto work = [&](StartupCompilation &compilation) {
		return [&] {
			compilation.Plan(1);
			compilation.Operation("opaque.frag");
			compilation.Start("OpaquePipeline");
			compilation.Finish("OpaquePipeline");
			return std::this_thread::get_id() == owner;
		};
	};
	StartupCompilation compilation;
	std::vector<std::string> pumped;
	size_t completed = 0;
	CHECK(compilation.Run(work(compilation), [&](const StartupProgress &progress) {
		pumped.emplace_back(progress.ShaderName);
		completed = progress.Completed;
		return true;
	}));
	CHECK(pumped == std::vector<std::string>{"", "opaque.frag", "OpaquePipeline", "OpaquePipeline"});
	CHECK(completed == 1);

	StartupCompilation cancelled;
	CHECK_FALSE(cancelled.Run(work(cancelled), [](const StartupProgress &progress) {
		return progress.ShaderName != "OpaquePipeline";
	}));

	StartupCompilation failed;
	CHECK_THROWS_AS(
		failed.Run(
			work(failed),
			[](const StartupProgress &progress) -> bool {
				if (progress.ShaderName.empty()) return true;
				throw std::runtime_error("popup failed");
			}
		),
		std::runtime_error
	);
}

// The pipelines here build themselves, so no device is needed.
TEST_CASE("startup pipelines are built side by side and report the one waited for", "[render][startup]") {
	const Pool pool;
	StartupCompilation compilation;
	TargetPipelines graphics;
	// Two that only end once both run, and the first of them goes on until the
	// owner has seen it named after the others are done.
	std::latch together(2);
	std::binary_semaphore release(0);
	std::atomic_size_t built = 0;
	bool released = false;
	size_t lastCompleted = 0;
	const bool ready = compilation.Run(
		[&] {
			StartupPipelines startup(graphics, nullptr, &compilation);
			startup.Add("slow", [&] {
				together.arrive_and_wait();
				if (release.try_acquire_for(RELEASE_WAIT)) ++built;
			});
			startup.Add("beside", [&] {
				together.arrive_and_wait();
				++built;
			});
			for (size_t more = 0; more < 6; ++more)
				startup.Add("short", [&] { ++built; });
			startup.Build(false);
			return built == 8;
		},
		[&](const StartupProgress &progress) {
			CHECK((progress.Total == 0 || progress.Total == 8));
			CHECK(progress.Completed >= lastCompleted);
			lastCompleted = progress.Completed;
			if (progress.Completed == 7 && !released) {
				CHECK(progress.ShaderName == "slow");
				released = true;
				release.release();
			}
			return true;
		}
	);
	CHECK(ready);
	CHECK(released);
	CHECK(lastCompleted == 8);
}

TEST_CASE("startup pipelines stop at a cancellation and pass a failure on", "[render][startup]") {
	const Pool pool;
	TargetPipelines graphics;

	// Both threads hold one when the owner gives up, and none is begun after.
	StartupCompilation cancelled;
	std::counting_semaphore<2> release(0);
	std::atomic_size_t begun = 0;
	bool asked = false;
	bool freed = false;
	CHECK_FALSE(cancelled.Run(
		[&] {
			StartupPipelines startup(graphics, nullptr, &cancelled);
			for (size_t index = 0; index < 20; ++index)
				startup.Add("held", [&] {
					++begun;
					(void)release.try_acquire_for(RELEASE_WAIT);
				});
			startup.Build(false);
			return true;
		},
		[&](const StartupProgress &progress) {
			CHECK((progress.Total == 0 || progress.Completed < progress.Total));
			if (begun < 2 && !asked) return true;
			// The second refusal comes after the first one is published.
			if (asked && !freed) release.release(2);
			freed = asked;
			asked = true;
			return false;
		}
	));
	CHECK(begun == 2);

	// The rest is still built, so nothing is left running behind the exception.
	for (const bool serial : {false, true}) {
		std::atomic_size_t built = 0;
		StartupPipelines startup(graphics, nullptr, nullptr);
		for (size_t index = 0; index < 20; ++index)
			startup.Add("built", [&] { ++built; });
		startup.Add("broken", [] { throw std::runtime_error("no memory"); });
		CHECK_THROWS_AS(startup.Build(serial), std::runtime_error);
		CHECK(built == 20);
	}
}
