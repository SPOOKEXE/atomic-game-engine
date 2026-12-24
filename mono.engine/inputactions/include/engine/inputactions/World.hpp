#pragma once

// Named actions as part of a world: the resource, the project's map instances
// and the two systems that evaluate.
//
// A project ships its map as an `InputActionMap` instance under
// `ReplicatedStorage`, whose `Value` is the JSON source. It is saved, replicated
// and edited like any instance. Several lie over one another in name order, and
// all of them over the engine's default map.
//
// @tier L8 · shared

#include <engine/inputactions/InputActions.hpp>
#include <engine/scene/characters/Input.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Scheduler;
	class Store;
	struct Entity;
}

namespace engine::inputactions {

	// The class of a project's map.
	inline constexpr std::string_view MAP_CLASS = "InputActionMap";

	// The layer script-made actions go in, over every project map.
	inline constexpr std::string_view RUNTIME_LAYER = "runtime";
	inline constexpr int32_t RUNTIME_LAYER_ORDER = 1000;

	// Registers the resource and the `InputActionMap` class. Idempotent, and
	// before the component table is sealed.
	void RegisterInputActionClasses();

	// What a host's adapters know, beside the rows it has just written.
	//
	// @since v0.28
	struct HardwareInput {
		// The hardware first, then automation. See `InputSource`.
		std::array<InputSource, MAXIMUM_INPUT_SOURCES> Sources{};
		// Which devices this world hears.
		//@{
		bool Keyboard = true;
		bool Pointer = true;
		bool Gamepads = true;
		//@}
		// Keys the rows show held for this write alone, though they are up again.
		scene::KeyBits Tapped;
		// The adapter's clock now.
		uint64_t Nanoseconds = 0;
	};

	// Gives a world its actions, if it has none, and the systems that evaluate
	// them. For a client's world, before its scripts start.
	void InstallInputActions(ecs::Store &store, ecs::Scheduler &scheduler);

	// Takes one input write. Called by a host right after it wrote
	// `scene::InputState`, `scene::ControllerState` and `scene::TouchState`.
	// Nothing on a world without actions.
	void FeedInputActions(ecs::Store &store, const HardwareInput &hardware);

	// The world's actions, or null where nobody plays.
	//@{
	InputActions *ActionsOf(ecs::Store &store);
	const InputActions *ActionsOf(const ecs::Store &store);
	//@}

	// The screen a world is shown on, for its touch controls, without what its player set.
	//
	// @return One with no size where nobody shows the world.
	TouchScreen TouchScreenOf(const ecs::Store &store);

	// Pops a context at the first tick that finds `holder` gone, so a menu that is
	// destroyed gives the controls back.
	void TieContext(ecs::Store &store, uint64_t token, ecs::Entity holder);

	// Releases an owner and its layer at the first tick after `life` expires. Whoever
	// owned it need not reach the world to say so.
	void TieOwner(ecs::Store &store, uint64_t owner, std::weak_ptr<const int> life, std::string layer);

	// Reads the project's maps now, for a script that asks about them before the
	// world's first tick. Afterwards the tick does it.
	void ReadMapsBeforeFirstTick(ecs::Store &store);

	// Every project map a world uses, in the order they lie.
	std::vector<ecs::Entity> InputActionMaps(const ecs::Store &store);
}
