#pragma once

// Hook families and the switch that turns them on.
//
// A hook is a named boundary in a pipeline that copies an owned value record
// into a bounded ring (`HookRing.hpp`). Every hook belongs to one family, and a
// family is what a host switches: a boundary asks `HookSwitch::Has` once, and an
// off family costs that one branch and nothing else.
//
// `docs/hooks.toml` lists every hook and `just hooks-check` holds it against the
// names registered in code. Records are read to report. Nothing in the engine
// reads one, or this switch, to decide what it computes.
//
// @tier L0 · shared

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>

#if !defined(ENGINE_TEST_HOOKS)
#error "ENGINE_TEST_HOOKS comes from engine_core, which every module links"
#endif

namespace engine::core {

	// The unit hooks are compiled and switched by. Process-local numbers: the
	// name from `Describe` is what leaves the process.
	enum class HookFamily : uint8_t {
		// GPU readback and one-shot view patches for a data factory session.
		DataFactory,
		// Per-frame, per-view, per-node and per-pass render records.
		Render,
		// Per-step physics boundary records.
		Physics,
		// Completed replication exchanges and portal transfers.
		Replication,
		// Fault injection and output overrides. Absent from a shipped build.
		Test,
	};

	// How many families there are.
	inline constexpr size_t HOOK_FAMILY_COUNT = 5;

	// Whether this build contains test hooks, set by `MONO_TEST_HOOKS`.
	inline constexpr bool TEST_HOOKS_COMPILED = ENGINE_TEST_HOOKS != 0;

	// Whether a family exists in this build.
	constexpr bool IsHookFamilyCompiled(HookFamily family) {
		return family != HookFamily::Test || TEST_HOOKS_COMPILED;
	}

	// A family's stable name in manifests, logs, MCP and `docs/hooks.toml`.
	constexpr std::string_view Describe(HookFamily family) {
		switch (family) {
		case HookFamily::DataFactory:
			return "data-factory";
		case HookFamily::Render:
			return "render";
		case HookFamily::Physics:
			return "physics";
		case HookFamily::Replication:
			return "replication";
		case HookFamily::Test:
			return "test";
		}
		return {};
	}

	// The family a stable name belongs to, or nothing for an unknown name.
	constexpr std::optional<HookFamily> HookFamilyNamed(std::string_view name) {
		for (size_t index = 0; index < HOOK_FAMILY_COUNT; index++) {
			const auto family = static_cast<HookFamily>(index);
			if (Describe(family) == name) return family;
		}
		return std::nullopt;
	}

	// A set of families. A family this build does not contain is never in one.
	class HookMask {
	  public:
		constexpr HookMask() = default;

		// The set holding one family, so a family can be passed as a mask.
		constexpr HookMask(HookFamily family) : Bits(BitOf(family)) {}

		// The set holding every listed family.
		constexpr HookMask(std::initializer_list<HookFamily> families) {
			for (const HookFamily family : families)
				Bits = static_cast<uint8_t>(Bits | BitOf(family));
		}

		// Whether the family is in the set.
		constexpr bool Has(HookFamily family) const {
			return (Bits & BitOf(family)) != 0;
		}

		// Whether the set is empty.
		constexpr bool IsEmpty() const {
			return Bits == 0;
		}

		// This set with one family removed.
		constexpr HookMask Without(HookFamily family) const {
			HookMask rest;
			rest.Bits = static_cast<uint8_t>(Bits & ~BitOf(family));
			return rest;
		}

		// The families in either set.
		friend constexpr HookMask operator|(HookMask left, HookMask right) {
			HookMask both;
			both.Bits = static_cast<uint8_t>(left.Bits | right.Bits);
			return both;
		}

		friend constexpr bool operator==(HookMask, HookMask) = default;

	  private:
		friend class HookSwitch;

		static constexpr uint8_t BitOf(HookFamily family) {
			if (!IsHookFamilyCompiled(family)) return 0;
			return static_cast<uint8_t>(1u << static_cast<uint8_t>(family));
		}

		uint8_t Bits = 0;
	};

	// Who asked for records. Each consumer has its own mask, so one that leaves
	// cannot turn off what another still reads.
	enum class HookConsumer : uint8_t {
		// The program itself: a command line flag, a test or a benchmark.
		Host,
		// A connected MCP client.
		Control,
		// An open Studio panel or debug overlay.
		Panel,
	};

	// How many consumers a switch tells apart.
	inline constexpr size_t HOOK_CONSUMER_COUNT = 3;

	// The families enabled for one world, or for one renderer.
	//
	// `Ask` belongs to the owning thread. `Has` may be read from any thread that
	// is running a boundary; a change lands between records, never inside one.
	class HookSwitch {
	  public:
		// The one branch a boundary pays while its family is off.
		bool Has(HookFamily family) const {
			if (!IsHookFamilyCompiled(family)) return false;
			return (Enabled.load(std::memory_order_relaxed) & HookMask::BitOf(family)) != 0;
		}

		// Replaces what one consumer wants. An empty mask is how it leaves.
		void Ask(HookConsumer consumer, HookMask families) {
			Asked[static_cast<size_t>(consumer)] = families;
			HookMask every;
			for (const HookMask mask : Asked)
				every = every | mask;
			Enabled.store(every.Bits, std::memory_order_relaxed);
		}

		// What one consumer last asked for.
		HookMask AskedBy(HookConsumer consumer) const {
			return Asked[static_cast<size_t>(consumer)];
		}

	  private:
		std::array<HookMask, HOOK_CONSUMER_COUNT> Asked{};
		std::atomic<uint8_t> Enabled{0};
	};
}
