#pragma once

// The stages that make a `scene::VehicleController` drive. They only choose
// what the wheel joints ask for; the solver moves everything.
//
// @tier L8 · shared

#include "JointRows.hpp"
#include "RootScope.hpp"

#include <engine/ecs/StoreFwd.hpp>

#include <vector>

namespace engine::physics {

	// Finds every wheel and which vehicle it belongs to, turns the vehicle's
	// intent into the wheel's steering and motor, and wakes a vehicle that is
	// asked to move. Run once the welds are known and before islands are roused.
	void DriveVehicles(ecs::Store &store, const PhysicsScope &scope);

	// Gives the gathered joints of driven wheels their motor and turns them to
	// their steering. `joints` is in entity order.
	void AimWheels(const ecs::Store &store, const PhysicsScope &scope, std::vector<ActiveJoint> &joints);

	// Writes what each wheel did this step into its `scene::WheelState`. Run
	// after the step has published.
	void ReportWheels(ecs::Store &store, const PhysicsScope &scope);
}
