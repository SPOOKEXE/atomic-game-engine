#include <engine/core/OpenFiles.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#if !defined(_WIN32)
#include <algorithm>
#include <sys/resource.h>
#endif

TEST_SUITE_ID("engine.core.openfiles")

TEST_CASE("a low file limit is raised once and a high one is left alone", "[files]") {
#if defined(_WIN32)
	CHECK(engine::core::RaiseOpenFileLimit() == 0);
#else
	rlimit before{};
	REQUIRE(getrlimit(RLIMIT_NOFILE, &before) == 0);
	struct Restore {
		rlimit Limit;
		~Restore() {
			setrlimit(RLIMIT_NOFILE, &Limit);
		}
	} restore{before};
	const auto soft = [] {
		rlimit now{};
		REQUIRE(getrlimit(RLIMIT_NOFILE, &now) == 0);
		return uint64_t(now.rlim_cur);
	};

	rlimit low = before;
	low.rlim_cur = std::min<rlim_t>(512, before.rlim_max);
	REQUIRE(setrlimit(RLIMIT_NOFILE, &low) == 0);
	const uint64_t raised = engine::core::RaiseOpenFileLimit();
	CHECK(raised == soft());
	if (before.rlim_max > 512) CHECK(raised > 512);
	CHECK(engine::core::RaiseOpenFileLimit() == raised);

	if (before.rlim_max > 70000) {
		rlimit high = before;
		high.rlim_cur = 70000;
		REQUIRE(setrlimit(RLIMIT_NOFILE, &high) == 0);
		CHECK(engine::core::RaiseOpenFileLimit() == 70000);
		CHECK(soft() == 70000);
	}
#endif
}
