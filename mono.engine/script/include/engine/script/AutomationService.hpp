#pragma once

// `AutomationService`: a client script that plays the game as a person would.
//
// It looks at the screen and the world, and it asks for clicks, keys, sticks and
// fingers. What it asks for waits in `scene::AutomationState`, and the host feeds it
// to the input adapter a real device feeds, one tick after another. So a script
// reaches exactly what the player reaches: the game's own input and nothing of the
// host, the editor or the operating system.
//
// **Only a client script may use it.** A server has no screen and no player, and a
// runtime without `ScriptCapabilities::Automation` does not have the service at all.
//
// @tier L9 · shared

#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <string>

namespace engine::script {
	class ScriptCall;
	struct ServiceSurface;

	// Lets go of what ended scripts still hold, and tells this runtime's listeners when
	// the host stopped automation.
	//
	// @param call The runtime, with no arguments.
	// @param seen How many stops this runtime has been told about.
	// @return The first handler error, or empty.
	std::string PumpAutomation(ScriptCall &call, uint64_t &seen);

	// Drops what one script asked for and releases what it holds.
	void StopAutomation(ScriptCall &call, ecs::Entity script);

	// The service both languages install.
	const ServiceSurface &AutomationServiceSurface();
}
