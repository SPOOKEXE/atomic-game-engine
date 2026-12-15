#pragma once

// A named switch a test or a benchmark arms to force a fault or an output
// override inside engine code.
//
// Declare one at namespace scope with `ENGINE_TEST_HOOK`, ask `Armed` or
// `Consume` at the boundary, and list the name in `docs/hooks.toml`. With
// `MONO_TEST_HOOKS` off the object is empty, every question is a constant
// `false`, the name is not in the program, and code that calls `Arm` does not
// compile.
//
// Process-wide, because what it forces (a device call, a shader output) has no
// world. Arming is its runtime switch: a hook starts disarmed.
//
// @tier L0 · shared

#include <engine/core/Hooks.hpp>

#include <atomic>
#include <cstdint>
#include <string_view>

namespace engine::core {

#if ENGINE_TEST_HOOKS

	// One test hook, present in this build. @threadsafe
	class TestHook {
	  public:
		// @param name The stable `test.<boundary>` name. Static storage.
		explicit constexpr TestHook(std::string_view name) : Text(name) {}

		TestHook(const TestHook &) = delete;
		TestHook &operator=(const TestHook &) = delete;

		// Turns the hook on with a value the boundary may read.
		void Arm(int64_t value = 1) {
			Held.store(value, std::memory_order_relaxed);
			IsArmed.store(true, std::memory_order_release);
		}

		// Turns the hook off.
		void Disarm() {
			IsArmed.store(false, std::memory_order_release);
		}

		// Whether the boundary should act.
		bool Armed() const {
			return IsArmed.load(std::memory_order_acquire);
		}

		// Whether the hook is armed with exactly this value.
		bool ArmedWith(int64_t value) const {
			return Armed() && Held.load(std::memory_order_relaxed) == value;
		}

		// Whether the boundary should act, disarming so only one caller does.
		bool Consume() {
			return IsArmed.exchange(false, std::memory_order_acq_rel);
		}

		// The value passed to the last `Arm`.
		int64_t Value() const {
			return Held.load(std::memory_order_relaxed);
		}

		// The stable hook name.
		constexpr std::string_view Name() const {
			return Text;
		}

	  private:
		std::string_view Text;
		std::atomic<int64_t> Held{0};
		std::atomic<bool> IsArmed{false};
	};

#define ENGINE_TEST_HOOK(variable, name)                                                                     \
	inline constinit ::engine::core::TestHook variable {                                                     \
		name                                                                                                 \
	}

#else

	// What a test hook is in a build without them: no state, no name, never
	// armed. `Arm` and `Disarm` are absent on purpose.
	class TestHook {
	  public:
		constexpr bool Armed() const {
			return false;
		}
		constexpr bool ArmedWith(int64_t) const {
			return false;
		}
		constexpr bool Consume() const {
			return false;
		}
		constexpr int64_t Value() const {
			return 0;
		}
	};

#define ENGINE_TEST_HOOK(variable, name)                                                                     \
	inline constexpr ::engine::core::TestHook variable {}

#endif
}
