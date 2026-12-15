#pragma once

// A client's half of `scene::NetworkOwner`: stepping what its player owns.
//
// The server hands a player a whole assembly (`scene::SetNetworkOwner`) and
// judges what the player says about it (`OwnedStateGuard`). The player's
// machine holds a replica that otherwise simulates nothing, so `StepOwned`
// steps that assembly and nothing else (`StepOnly`) once a tick, against the
// rest of the world as it last arrived. The host then sends the rows it left
// (`scene.Transform` and `scene.Motion` through `replication::BuildSubmission`).
//
// What arrives from the server for an owned body is mostly the player's own
// claim coming back, a tick or two old. A row that is nowhere near anywhere
// the client had the body in its last `OWNED_HISTORY` steps is the server
// overruling it, and then the whole assembly takes the server's rows.
//
// A replica holds no `VehicleIntent` and no `WheelState`, so a driver sitting in
// a seat of an owned vehicle drives it here with the direction they walk, as
// `scene::DriveSeats` does on the server. A character's root is never stepped:
// the server places it from its player's intent and takes no claim for it.
//
// @tier L8 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Steps of where each owned body was that an arriving row is held against.
	inline constexpr size_t OWNED_HISTORY = 64;

	// The most bodies one client steps. Assemblies past it are left whole to the
	// server's rows.
	inline constexpr size_t MAXIMUM_OWNED_BODIES = 256;

	// How far an arriving row may be from every remembered place of its body,
	// in metres, before the server's rows replace the client's.
	inline constexpr float OWNED_AGREEMENT = 1.0f;

	// What a client keeps of its owned bodies between ticks. One per replica.
	//
	// @since v0.27
	struct OwnedStep {
		// The player the bodies were stepped for.
		ecs::Entity Player;
		// The bodies stepped last tick, in id order, and the rows the step left.
		//@{
		std::vector<ecs::Entity> Bodies{};
		std::vector<scene::Transform> Placed{};
		std::vector<scene::Motion> Moving{};
		//@}
		// Where each body was after each of the last `Filled` steps: body `b`
		// of step `s` is at `b * OWNED_HISTORY + s % OWNED_HISTORY`.
		std::vector<core::Vector3> History{};
		size_t Steps = 0;
		size_t Filled = 0;
		// Times the server's rows replaced the client's.
		uint64_t Corrections = 0;
		// Whether the player owned more than `MAXIMUM_OWNED_BODIES` last tick.
		bool Overflowed = false;
	};

	// Steps the assemblies `player` owns for one tick, and only those.
	//
	// @param store  A replica with a prepared physics world.
	// @param state  What the last call left.
	// @param player The `Player` this machine plays, or null to own nothing.
	// @param move   The way the player asks to walk (`game::MoveInput::Direction`),
	//               which a seated driver drives an owned vehicle with.
	// @return The bodies stepped, in id order, which are what to send. Empty
	//         when the player owns nothing or the world could not step.
	std::span<const ecs::Entity>
	StepOwned(ecs::Store &store, OwnedStep &state, ecs::Entity player, const core::Vector3 &move);
}
