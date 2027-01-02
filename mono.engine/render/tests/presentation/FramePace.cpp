#include "presentation/FramePace.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <optional>
#include <string>

TEST_SUITE_ID("engine.render.frame-pace")
TEST_DEPENDS("engine.render.presentation-schedule")

namespace {
	using namespace std::chrono_literals;
	using engine::render::FramePace;

	// Sets the variable for one block and puts back what the test program chose.
	class AskedRate {
	  public:
		explicit AskedRate(const char *rate) {
			if (const char *held = std::getenv(NAME); held != nullptr) Before = held;
			Set(rate);
		}
		~AskedRate() {
			Set(Before ? Before->c_str() : nullptr);
		}

	  private:
		static constexpr const char *NAME = "ATOMIC_RENDER_FRAME_RATE";
		static void Set(const char *rate) {
#ifdef _WIN32
			(void)_putenv_s(NAME, rate != nullptr ? rate : "");
#else
			if (rate != nullptr)
				(void)setenv(NAME, rate, 1);
			else
				(void)unsetenv(NAME);
#endif
		}
		std::optional<std::string> Before;
	};
}

TEST_CASE("a renderer without a window keeps the pace the environment asks for", "[render][presentation]") {
	{
		// `TestMain.cpp` asks for one unless the run or a build machine says otherwise.
		if (std::getenv("CI") == nullptr) CHECK(std::getenv("ATOMIC_RENDER_FRAME_RATE") != nullptr);
	}
	{
		const AskedRate none(nullptr);
		FramePace pace;
		CHECK_FALSE(pace.Active());
		CHECK_FALSE(pace.Lifted());
		CHECK_FALSE(pace.Long(1s));
	}
	{
		const AskedRate zero("0");
		FramePace pace;
		CHECK_FALSE(pace.Active());
		CHECK(pace.Lifted());
	}
	const AskedRate hundred("100");
	FramePace pace;
	CHECK(pace.Active());
	CHECK_FALSE(pace.Lifted());
	CHECK_FALSE(pace.Long(9ms));
	CHECK(pace.Long(11ms));
	// The first is due at once, and each later one a hundredth of a second after it. A
	// sleep is never short, so a busy machine cannot fail this.
	pace.Rest(0ms);
	const auto from = std::chrono::steady_clock::now();
	for (int frame = 0; frame < 5; ++frame)
		pace.Rest(0ms);
	CHECK(std::chrono::steady_clock::now() - from > 38ms);
	// After a long frame there is a rest of a quarter of it.
	const auto before = std::chrono::steady_clock::now();
	pace.Rest(100ms);
	CHECK(std::chrono::steady_clock::now() - before >= 25ms);
}
