#pragma once

// Using a held tool: what `Tool.Activated` and `Tool.Deactivated` report, and
// how a click on one machine reaches the authority.
//
// One use travels like this. `PressTool` (a left press the interface did not
// take) or `Tool:Activate()` calls `ActivateTool`. The world logs it at once,
// and every script runtime hears `Activated` from that log at its next
// barrier. On a replica the use is also queued in
// `ToolActivationState::Outbox`; the host carries it to the authority
// (`game::EncodeToolActivation`), which calls `AcceptToolActivation` with the
// player that connection owns. The authority decides again from its own tree,
// so a client can only use the tool its own character holds, while it is
// enabled, and at a bounded rate.
//
// A use the authority starts itself is its own: it does not travel back down.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// One use starting or ending, in the order this world accepted it.
	struct ToolActivation {
		uint64_t Sequence = 0;
		ecs::Entity Tool;
		// True for `Activated`, false for `Deactivated`.
		bool Active = false;
	};

	// One use a replica asks its authority to accept.
	struct ToolActivationRequest {
		// The tool, in the numbering both ends share.
		ecs::Entity Tool;
		// True for a press, false for its release.
		bool Active = false;
	};

	// How many uses one player may start per second, sustained and at once.
	// Twenty is past what a hand clicks, so only a script meets it.
	inline constexpr double TOOL_ACTIVATIONS_PER_SECOND = 20.0;
	inline constexpr double TOOL_ACTIVATION_BURST = 20.0;

	// The world's tool uses. A resource, never saved and never replicated: it
	// belongs to live input.
	struct ToolActivationState {
		static constexpr size_t LOG_CAPACITY = 1024;
		static constexpr size_t OUTBOX_CAPACITY = 64;

		// What the authority remembers about one client's tool.
		struct Client {
			ecs::Entity Player;
			// The tool their last accepted press used, until its release.
			ecs::Entity Active;
			// Presses left, and the world second they were counted at.
			double Allowance = TOOL_ACTIVATION_BURST;
			double CountedAt = 0.0;
		};

		uint64_t NextSequence = 1;
		// Read by each script runtime past its own cursor. The oldest drop first.
		std::deque<ToolActivation> Log;
		// Waiting for the host's transport. Filled on a replica only.
		std::vector<ToolActivationRequest> Outbox;
		// The tool this machine's left button is holding in use, or null.
		ecs::Entity Pressed;
		// By `Player` entity id.
		std::unordered_map<uint64_t, Client> Clients;
	};

	// The tool the local player's character holds, or null.
	ecs::Entity LocalHeldTool(const ecs::Store &store);

	// The held tool a left click belongs to, or null.
	//
	// A tool with `Enabled` off still owns the click and wastes it: `Enabled`
	// is how a tool cools down, and a click that leaked through a cooldown
	// would press whatever is behind it. A `ManualActivationOnly` tool never
	// reacts to a click, so it claims none.
	ecs::Entity ClickedTool(const ecs::Store &store);

	// Whether a tool can be used now: live, `Enabled`, and held by a character
	// that is not dead.
	bool CanUseTool(const ecs::Store &store, ecs::Entity tool);

	// Starts and ends one use of a tool: `Tool:Activate()` and
	// `Tool:Deactivate()`.
	//
	// On a replica only the local player's own held tool, queued for the
	// authority as well as logged here. A release is queued even when the tool
	// was disabled since the press, so the authority always hears it.
	//
	// @return Whether this world logged it.
	//@{
	bool ActivateTool(ecs::Store &store, ecs::Entity tool);
	bool DeactivateTool(ecs::Store &store, ecs::Entity tool);
	//@}

	// The local left button going down and up. `PressTool` uses `ClickedTool`
	// and remembers it, so `ReleaseTool` ends that use whatever the pointer is
	// over by then.
	//@{
	void PressTool(ecs::Store &store);
	void ReleaseTool(ecs::Store &store);
	//@}

	// Accepts one client's use on the authority.
	//
	// @param player The player the sending connection owns, never a name the
	//               message carried.
	// @return `false`, changing nothing, when `player` is not a player, its
	//         active character does not hold `tool`, the tool cannot be used,
	//         the player is past the rate, or a release matches no press.
	bool AcceptToolActivation(ecs::Store &store, ecs::Entity player, const ToolActivationRequest &request);

	// Takes what a replica has queued for its authority, oldest first.
	std::vector<ToolActivationRequest> TakeToolActivationOutbox(ecs::Store &store);

	// The cursor a new runtime starts from, so it hears nothing older than itself.
	uint64_t FirstToolActivation(const ecs::Store &store);

	// The logged uses past `cursor` whose tool is still alive, moving `cursor` on.
	std::vector<ToolActivation> TakeToolActivations(const ecs::Store &store, uint64_t &cursor);

	// Registers `scene.ToolActivationState`. Idempotent.
	void RegisterToolActivationComponents();
}
