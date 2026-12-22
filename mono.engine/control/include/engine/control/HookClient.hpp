#pragma once

// Engine hook families, as a connected MCP client turns them on.
//
// A record read is the request: the first one switches the family on for that
// world, and the family goes off again when the client leaves. A host without a
// connected client therefore records nothing for one.
//
// Not `HookRegistry.hpp`, which installs tool providers.
//
// @tier L13 · shared

#include <engine/core/Hooks.hpp>

#include <nlohmann/json_fwd.hpp>
#include <string>

namespace engine::ecs {
	class Store;
}

namespace engine::world {
	class Universe;
}

namespace engine::control {

	// Switches one family for the connected client, keeping its other families.
	//
	// @return Whether the family was already on for it, so whether records from
	//         before this call can exist.
	bool SubscribeHooks(ecs::Store &store, core::HookFamily family, bool wanted);

	// Reads a record tool's optional `subscribe` argument, true when absent.
	//
	// @return False with `failure` set when the argument is not a boolean.
	bool SubscribeArgument(const nlohmann::json &arguments, bool &subscribe, std::string &failure);

	// Turns off what a client asked for once it disconnects. A host calls
	// `Follow` beside each pump of its control server.
	class HookClient {
	  public:
		// @param connected Whether the control server has a client now.
		// @param worlds    The worlds that client could reach.
		// @return Whether a client left with this call. A host that draws then gives
		//         back its renderer's families, which no world holds.
		bool Follow(bool connected, world::Universe &worlds);

	  private:
		bool Attached = false;
	};
}
