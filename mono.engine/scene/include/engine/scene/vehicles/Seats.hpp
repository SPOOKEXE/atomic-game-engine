#pragma once

// Seats: a place on a part that carries a character, and that may be where a
// vehicle is driven from.
//
// `Seat` is an `Attachment` with an occupant. Sitting down holds the character
// (`characters/CharacterHold.hpp`) at the seat's frame. A seat that names a
// `VehicleController` hands its occupant the vehicle's lease and turns the
// direction they ask to walk in into steering and throttle, so a player, a bot
// and a replay drive with the intent they walk with. A jump gets up.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The state a seated character is in.
	inline constexpr std::string_view SEATED_STATE = "Seated";

	// How far above the seat the middle of a seated R6 character is, in metres:
	// its thighs rest on the seat.
	inline constexpr float SEATED_HEIGHT = 1.0f;

	// On a `Seat`, beside its `Attachment`.
	//
	// @since v0.27
	struct Seat {
		// The `VehicleController` this seat drives, or null for a passenger seat.
		ecs::Entity Vehicle{};

		// The `Humanoid` in it, or null.
		ecs::Entity Occupant;

		// The occupant's lease on `Vehicle`, or zero.
		uint32_t Lease = 0;

		// Whether anybody may sit. Turned off, whoever is in it gets up.
		bool Enabled = true;

		// Explicit padding.
		uint8_t Reserved[3] = {};
	};

	// Puts `humanoid` in `seat`, at once. A null one empties it, as `LeaveSeat`.
	//
	// @return `false` on a replica, for a seat that is taken, off or not on a
	//         part, and for a character that cannot be held.
	bool Sit(ecs::Store &store, ecs::Entity seat, ecs::Entity humanoid);

	// Empties `seat` and lets go of what it drove. The character stays where it
	// is until physics finds it a place to stand.
	//
	// @return Whether anybody was in it.
	bool LeaveSeat(ecs::Store &store, ecs::Entity seat);

	// The seat that holds `humanoid`, or null.
	ecs::Entity SeatOf(const ecs::Store &store, ecs::Entity humanoid);

	// Where a character in `seat` has its root.
	core::CFrame SeatedFrame(const ecs::Store &store, ecs::Entity seat);

	// The controls for a vehicle at `chassis` whose driver asks to go along
	// `move`: full throttle towards it, steering by how far it is to the side, and
	// reverse when it is behind.
	VehicleCommand DriveTowards(const core::CFrame &chassis, const core::Vector3 &move);

	// Gets out everybody who jumped, died or lost their seat, and drives each
	// vehicle with what its driver asks for. Once a tick, before physics.
	//
	// @return How many seats are taken.
	size_t DriveSeats(ecs::Store &store);

	// Registers the component and the `Seat` class. Both need what
	// `RegisterVehicleComponents` and `RegisterVehicleClasses` need.
	//@{
	void RegisterSeatComponent();
	void RegisterSeatClass();
	//@}
}
