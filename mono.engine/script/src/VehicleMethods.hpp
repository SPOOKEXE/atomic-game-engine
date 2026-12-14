#pragma once

// `VehicleController`: driving a vehicle from a script.
//
// A script drives through the same lease a seated player or bot does, so it is
// refused while one of them has the wheel. Server only: a client's input goes
// through its character.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// The class's methods:
	//
	// - `Drive(steering, throttle, brake?, handbrake?)` -> boolean: takes the
	//   wheel when nobody has it and sets the controls, which stand until the next
	//   call. False while somebody else drives, and for a number that is not
	//   finite.
	// - `StopDriving()` -> boolean: lets go of the controls and the wheel. False
	//   when no script had it.
	std::span<const InstanceMethod> VehicleInstanceMethods();
}
