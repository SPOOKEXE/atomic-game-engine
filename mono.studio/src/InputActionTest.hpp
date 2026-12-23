#pragma once

// Pressing a binding from the Input Actions panel, as a player would.
//
// The steps go through the world's `AutomationState`, so a test takes the same way
// into the game as the hardware: the interface may take it, a context may hide it,
// and the monitor shows what became of it.

#include <engine/inputactions/Map.hpp>
#include <engine/scene/characters/InputAutomation.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	// What presses one binding and lets go of it again, long enough for its
	// interaction to complete. A shape with directions gets them one after another.
	//
	// @return Nothing for a binding with a control that cannot be emulated: a side
	//         button, a pointer position, a finger, an unmapped joystick or a virtual
	//         device, and for one that follows another action.
	std::vector<engine::scene::AutomationState::Step>
	TestStepsOf(const engine::inputactions::BindingDefinition &binding);

	// One binding of an action that can be pressed from the panel.
	struct BindingTest {
		// "Keys: W / S / A / D".
		std::string Label;
		std::vector<engine::scene::AutomationState::Step> Steps;
	};

	// The bindings a player has for an action, their own controls included.
	std::vector<BindingTest>
	BindingTestsOf(const engine::inputactions::MapDefinition &map, std::string_view action);

	// Queues a test in the world that is being played. Tests on one world never
	// overlap.
	engine::scene::AutomationRefusal QueueBindingTest(engine::ecs::Store &store, BindingTest test);
}
