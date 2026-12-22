// The queue a world's scripts leave their emulated input in.

#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.inputautomation")
TEST_DEPENDS("engine.scene.input")

using engine::core::Vector2;
using engine::ecs::Entity;
using namespace engine::scene;

namespace {
	constexpr AutomationOwner FIRST{1, Entity{}};
	constexpr AutomationOwner SECOND{2, Entity{}};

	InputAutomationEvent AKey(KeyCode code, InputAutomationState state) {
		return {.Kind = InputAutomationKind::Key, .State = state, .Code = code};
	}

	std::vector<AutomationState::Step> ATap(KeyCode code, uint64_t held = 1) {
		return {
			{0, AKey(code, InputAutomationState::Down)},
			{held, AKey(code, InputAutomationState::Up)},
		};
	}

	// What one tick feeds, as "W+" for a press and "W-" for a release.
	std::string Fed(AutomationState &state, uint64_t tick) {
		std::string said;
		for (const AutomationEntry &entry : state.TakeDue(tick)) {
			if (const auto *finger = std::get_if<TouchAutomationEvent>(&entry.What)) {
				said += "F" + std::to_string(finger->Finger);
				said += finger->Phase == TouchAutomationPhase::Up ? "-" : "+";
				continue;
			}
			const auto &event = std::get<InputAutomationEvent>(entry.What);
			said += event.Code == KeyCode::W ? "W" : event.Code == KeyCode::Space ? "S" : "?";
			said += event.State == InputAutomationState::Up ? "-" : "+";
		}
		return said;
	}

	AutomationState Playing() {
		AutomationState state;
		state.Host({800.0f, 600.0f}, AutomationRefusal::None);
		return state;
	}
}

TEST_CASE("an emulated press and its release are fed on different ticks, in order", "[automation]") {
	AutomationState state = Playing();
	REQUIRE(state.Admit(10, 2) == AutomationRefusal::None);
	state.Queue("W", ATap(KeyCode::W), 1, 10, FIRST);
	// The same key again waits for the first tap, and a tick between them.
	state.Queue("W", ATap(KeyCode::W), 1, 10, FIRST);
	// Another key asked for later never begins before an earlier request did.
	state.Queue("Space", ATap(KeyCode::Space), 1, 10, FIRST);
	CHECK(state.Waiting(FIRST) == 6);
	CHECK(state.Waiting(SECOND) == 0);

	CHECK(Fed(state, 9).empty());
	CHECK(Fed(state, 10) == "W+");
	REQUIRE(state.Held().size() == 1);
	CHECK(Fed(state, 11) == "W-");
	CHECK(state.Held().empty());
	CHECK(Fed(state, 12) == "W+S+");
	// A host that missed ticks still feeds everything, in order.
	CHECK(Fed(state, 40) == "W-S-");
	// And never a press with its release, which nobody would see.
	state.Queue("W", ATap(KeyCode::W), 1, 50, FIRST);
	state.Queue("Space", ATap(KeyCode::Space), 1, 50, FIRST);
	CHECK(Fed(state, 90) == "W+S+");
	CHECK(Fed(state, 90) == "W-S-");
	CHECK_FALSE(state.Active());
	CHECK(state.Fed() == 10);
}

TEST_CASE("two scripts do not wait for each other", "[automation]") {
	AutomationState state = Playing();
	state.Queue("W", ATap(KeyCode::W, 100), 1, 0, FIRST);
	state.Queue("W", ATap(KeyCode::W), 1, 0, FIRST);
	state.Queue("Space", ATap(KeyCode::Space), 1, 0, SECOND);
	CHECK(Fed(state, 0) == "W+S+");
}

TEST_CASE("a script that ends lets go of its own input and nobody else's", "[automation]") {
	AutomationState state = Playing();
	state.Queue("W", ATap(KeyCode::W, 500), 1, 0, FIRST);
	state.Queue("Space", ATap(KeyCode::Space, 500), 1, 0, SECOND);
	CHECK(Fed(state, 0) == "W+S+");

	// By its script, or by its runtime.
	const bool runtime = GENERATE(false, true);
	const auto end = [&](AutomationOwner owner, uint64_t tick) {
		if (runtime)
			state.ReleaseRuntime(owner.Runtime, tick);
		else
			state.ReleaseScript(owner, tick);
	};
	end(FIRST, 5);
	CHECK(state.Held().size() == 2);
	CHECK(Fed(state, 5) == "W-");
	CHECK(state.Held().size() == 1);
	CHECK(state.Withdrawals() == 0);

	// The last one to hold anything ends: the host takes it back, and no script is told
	// that somebody stopped it.
	end(SECOND, 6);
	CHECK_FALSE(state.Active());
	CHECK(state.Withdrawals() == 1);
	CHECK(state.Cancels() == 0);
	// It held nothing any more, so ending it again takes nothing back.
	end(SECOND, 7);
	CHECK(state.Withdrawals() == 1);
}

TEST_CASE("a script that asks for it lets go with a release", "[automation]") {
	AutomationState state = Playing();
	state.Queue("W", ATap(KeyCode::W, 500), 1, 0, FIRST);
	CHECK(Fed(state, 0) == "W+");
	state.Release(FIRST, 5);
	CHECK(Fed(state, 5) == "W-");
	CHECK(state.Withdrawals() == 0);
}

TEST_CASE("a host that stops automation drops everything once and says why", "[automation]") {
	AutomationState state = Playing();
	state.Queue(
		"finger0",
		{{0, TouchAutomationEvent{}}, {9, TouchAutomationEvent{.Phase = TouchAutomationPhase::Up}}},
		1,
		0,
		FIRST
	);
	CHECK(Fed(state, 0) == "F0+");
	CHECK(state.Active());

	state.Host({800.0f, 600.0f}, AutomationRefusal::NotFocused);
	state.Host({800.0f, 600.0f}, AutomationRefusal::NotFocused);
	CHECK_FALSE(state.Active());
	CHECK(state.Cancels() == 1);
	CHECK(state.CancelReason() == "NotFocused");
	CHECK(state.Admit(1, 1) == AutomationRefusal::NotFocused);
	CHECK(state.RefusedRequests() == 1);

	// The control is free again at once.
	state.Host({800.0f, 600.0f}, AutomationRefusal::None);
	REQUIRE(state.Admit(1, 1) == AutomationRefusal::None);
	state.Queue("finger0", {{0, TouchAutomationEvent{}}}, 1, 1, FIRST);
	CHECK(Fed(state, 1) == "F0+");
}

TEST_CASE("the automation queue and its request rate are bounded", "[automation]") {
	AutomationState state;
	CHECK(state.Admit(0, 1) == AutomationRefusal::NoHost);
	state.Host({800.0f, 600.0f}, AutomationRefusal::None);

	for (uint32_t call = 0; call < MAXIMUM_AUTOMATION_CALLS; call++)
		REQUIRE(state.Admit(1, 1) == AutomationRefusal::None);
	CHECK(state.Admit(1, 1) == AutomationRefusal::RateLimited);
	CHECK(state.Admit(2, 1) == AutomationRefusal::None);

	CHECK(state.Admit(3, MAXIMUM_AUTOMATION_QUEUE + 1) == AutomationRefusal::QueueFull);
	std::vector<AutomationState::Step> many;
	for (size_t step = 0; step < MAXIMUM_AUTOMATION_QUEUE; step++)
		many.push_back({step, TouchAutomationEvent{.Phase = TouchAutomationPhase::Move}});
	REQUIRE(state.Admit(3, many.size()) == AutomationRefusal::None);
	state.Queue("finger0", std::move(many), 1, 3, FIRST);
	CHECK(state.Admit(3, 1) == AutomationRefusal::QueueFull);
	CHECK(state.TakeDue(3).size() == 1);
	CHECK(state.Admit(4, 1) == AutomationRefusal::None);
}
