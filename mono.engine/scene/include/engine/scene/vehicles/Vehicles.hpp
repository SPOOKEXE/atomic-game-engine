#pragma once

// A wheeled vehicle: what it is made of and who drives it.
//
// A vehicle is ordinary parts and joints plus one `VehicleController`. The
// controller names the chassis. Every `WheelConstraint` whose `Attachment0` is
// on the chassis, or on a part welded to it, is one of its wheels. Physics turns
// the controller's `VehicleIntent` into steering and torque on those joints at
// the start of each physics step; nothing here
// moves a body.
//
// A wheel joint's X axis is its axle and its Y axis the suspension's travel.
// The chassis looks along its own -Z.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/characters/Intent.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The settings of a `VehicleController`.
	//
	// @since v0.27
	struct VehicleController {
		// The part the wheels hang from. Null is a controller with no vehicle.
		ecs::Entity Chassis;

		// The wheels' speed at full throttle and at full reverse, in metres per
		// second over the ground.
		//@{
		float MaxSpeed = 30.0f;
		float ReverseSpeed = 8.0f;
		//@}

		// Newton metres on a wheel whose share of each is one: at full throttle,
		// at full brake, with the handbrake on, and while nobody asks for anything.
		//@{
		float DriveTorque = 400.0f;
		float BrakeTorque = 1500.0f;
		float HandbrakeTorque = 3000.0f;
		float CoastTorque = 10.0f;
		//@}

		// How fast the wheels turn towards the steering asked for, in radians per
		// second.
		float SteerSpeed = 2.5f;

		// Whether the controller acts. One that does not leaves its wheels rolling
		// freely.
		bool Enabled = true;

		// Explicit padding.
		uint8_t Reserved[3] = {};
	};

	// What a `WheelConstraint` does for its vehicle.
	//
	// @since v0.27
	struct VehicleWheel {
		// How far the middle of the wheel's axle turns at full steering, in
		// radians. The inner wheel turns a little more and the outer a little less,
		// so that they roll about one point. Negative turns it the other way, for
		// steered rear wheels.
		float MaxSteerAngle = 0.0f;

		// How much of the controller's torques reach this wheel, zero to one.
		//@{
		float DriveShare = 1.0f;
		float BrakeShare = 1.0f;
		float HandbrakeShare = 0.0f;
		//@}
	};

	// What a wheel is doing. Physics writes it each step; it is never sent.
	//
	// @since v0.27
	struct WheelState {
		// The part under the wheel, or null in the air.
		ecs::Entity Ground;

		// Where it touches and the ground's normal there, in world space. Kept
		// from the last contact while the wheel is in the air.
		//@{
		core::Vector3 ContactPoint;
		core::Vector3 ContactNormal;
		//@}

		// How far the wheel is turned about the suspension's axis, in radians,
		// positive to the right.
		float SteerAngle = 0.0f;

		// The motor the step runs: its speed about the joint's X axis in radians
		// per second and the most torque it may use in newton metres.
		//@{
		float DriveSpeed = 0.0f;
		float DriveTorque = 0.0f;
		//@}

		// How fast it rolls, in radians per second, positive forwards.
		float SpinSpeed = 0.0f;

		// How far it is pushed up from where the joint is anchored, in metres, and
		// what the suspension carries, in newtons.
		//@{
		float Compression = 0.0f;
		float Load = 0.0f;
		//@}

		// How much faster the tyre's surface moves backwards than the ground does,
		// over the wheel's ground speed (at least one metre per second): zero
		// rolls, one spins on the spot, minus one is locked.
		float SlipRatio = 0.0f;

		// The angle between where the wheel points and where it goes, in radians,
		// positive when it slides to the right.
		float SlipAngle = 0.0f;
	};

	// What a vehicle is asked to do, and who may ask. The row sits on the
	// `VehicleController`, is created by the first lease and is never sent or
	// written to a place file.
	//
	// The lease works as a character's does (`characters/Intent.hpp`): one holder,
	// and a generation that moves on every acquire and release so an older token
	// is refused.
	//
	// @since v0.27
	struct VehicleIntent {
		// The lease holder, for example the `Player`. Null for a script, bot or
		// replay lease, which are identified by their generation alone.
		ecs::Entity Holder;

		// The tick this intent was last written, for player expiry.
		uint64_t WrittenTick = 0;

		// Right is positive, minus one to one.
		float Steering = 0.0f;
		// Forwards is positive, minus one to one.
		float Throttle = 0.0f;
		// Zero to one.
		float Brake = 0.0f;

		// Counts writes under the current lease.
		uint32_t Sequence = 0;

		// Moves on every acquire and release. A token is this number.
		uint32_t Generation = 0;

		// Who holds the lease.
		DriverKind Kind = DriverKind::None;

		bool Handbrake = false;

		// Explicit padding.
		uint8_t Reserved[2] = {};
	};

	// One tick's controls.
	//
	// @since v0.27
	struct VehicleCommand {
		float Steering = 0.0f;
		float Throttle = 0.0f;
		float Brake = 0.0f;
		bool Handbrake = false;

		bool operator==(const VehicleCommand &) const = default;
	};

	// The lease kind currently held on `controller`, `None` when it has no row.
	DriverKind VehicleDriverOf(const ecs::Store &store, ecs::Entity controller);

	// Takes the lease on `controller` for `kind` and `holder`, with the rules of
	// `AcquireDriver`: refused while somebody else holds it, for a `Player` kind
	// (sitting in the driver's seat grants those) and on a replica.
	//
	// @return The new generation, which is the token, or zero when refused.
	uint32_t
	AcquireVehicleDriver(ecs::Store &store, ecs::Entity controller, DriverKind kind, ecs::Entity holder);

	// The lease a script's `Drive` writes through: the `Script` lease nobody else
	// holds, or a new one when the vehicle has no driver.
	//
	// @return The generation to write with, or zero when another driver holds it or
	//         this is a replica.
	uint32_t ImplicitVehicleScriptDriver(ecs::Store &store, ecs::Entity controller);

	// Gives the lease back and lets go of the controls. A stale or unknown
	// generation does nothing.
	//
	// @return `true` when `generation` was the current lease and is now released.
	bool ReleaseVehicleDriver(ecs::Store &store, ecs::Entity controller, uint32_t generation);

	// Writes the controls under the lease `generation` names, clamped to their
	// ranges. They stand until the next write.
	//
	// @return `false` for a stale generation, a released lease, a number that is
	//         not finite or a replica.
	bool WriteVehicleIntent(
		ecs::Store &store, ecs::Entity controller, uint32_t generation, const VehicleCommand &command
	);

	// The controls a step acts on: neutral with no driver, and for a player whose
	// input stopped arriving `PLAYER_INTENT_EXPIRY_SECONDS` ago.
	VehicleCommand VehicleCommandOf(const ecs::Store &store, ecs::Entity controller);

	// How fast the chassis moves forwards, in metres per second. Negative in
	// reverse, zero with no chassis.
	float VehicleSpeed(const ecs::Store &store, ecs::Entity controller);

	// Registers the components and their descriptions.
	void RegisterVehicleComponents();

	// Registers `VehicleController` and `WheelConstraint`. Needs the part classes.
	void RegisterVehicleClasses();
}
