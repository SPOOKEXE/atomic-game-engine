#pragma once

// The character systems that are mechanism and need no controller: linking a
// player's model to its rig, wormhole riding, and posing limbs from the root.
//
// Movement is not here. The bound Luau controller moves a character through
// `physics::MoveCharacter` (`MoveCharacter.hpp`), stepped by
// `script::InstallCharacterController`.
//
// @tier L8 · shared

namespace engine::ecs {
	class Scheduler;
}

namespace engine::physics {

	// Installs linking (`character.link`, PreSimulation), the wormhole systems
	// and limb posing (`character.pose`, PreRender).
	//
	// **What is deliberately not here is movement and input.** A world's
	// script host installs the controller step beside its runtime, and a
	// client installs what turns its keys into intent.
	//
	// @param scheduler The world's scheduler.
	void RegisterCharacterSystems(ecs::Scheduler &scheduler);
}
