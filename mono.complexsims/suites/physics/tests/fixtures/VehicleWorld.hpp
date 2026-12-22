#pragma once

// A four-wheeled car of ordinary parts on a flat floor. It faces -Z.

#include "ConstraintWorld.hpp"

#include <engine/scene/vehicles/Vehicles.hpp>

#include <array>
#include <numbers>

namespace engine::physics::testing {

	struct Car {
		ecs::Entity Controller;
		ecs::Entity Chassis;
		// Front left, front right, rear left, rear right.
		std::array<ecs::Entity, 4> Wheels;
		std::array<ecs::Entity, 4> Joints;
		uint32_t Driver = 0;
	};

	struct VehicleWorld : ConstraintWorld {
		static constexpr float GRAVITY = 9.81f;
		static constexpr float CHASSIS_MASS = 1000.0f;
		static constexpr float WHEEL_MASS = 25.0f;
		static constexpr float WHEEL_RADIUS = 0.4f;

		ecs::Entity Floor;

		explicit VehicleWorld(float rate) : ConstraintWorld(rate) {
			Floor = Box({0, -0.5f, 0}, {500, 0.5f, 500}, 0.0f);
		}

		// Rear wheels are driven and held by the handbrake, front wheels steer.
		Car Build(const core::Vector3 &at) {
			Car car;
			car.Chassis = Box(at + core::Vector3{0, 0.8f, 0}, {0.9f, 0.3f, 2.0f}, CHASSIS_MASS);
			car.Controller =
				Store.CreateInstance(ecs::Classes::Find(core::Name("VehicleController")), "Controller");
			Store.SetParent(car.Controller, car.Chassis);
			scene::VehicleController settings;
			settings.Chassis = car.Chassis;
			Store.Set(car.Controller, settings);
			const core::CFrame axle =
				core::CFrame::FromAxisAngle({0, 0, 1}, -std::numbers::pi_v<float> / 2.0f);
			for (size_t at0 = 0; at0 < 4; at0++) {
				const bool front = at0 < 2;
				const core::Vector3 mount{at0 % 2 == 0 ? -1.1f : 1.1f, -0.4f, front ? -1.4f : 1.4f};
				const ecs::Entity wheel = Box(
					at + core::Vector3{0, 0.8f, 0} + mount, {WHEEL_RADIUS, 0.15f, WHEEL_RADIUS}, WHEEL_MASS
				);
				scene::Collider collider = *Store.Get<scene::Collider>(wheel);
				collider.Shape = scene::ShapeKind::Cylinder;
				Store.Set(wheel, collider);
				Store.Set(wheel, scene::Transform{Frame(wheel) * axle});
				car.Wheels[at0] = wheel;
				car.Joints[at0] = Join(
					"WheelConstraint",
					Attach(car.Chassis, core::CFrame(mount)),
					Attach(wheel, axle.Inverse()),
					[](scene::Constraint &) {}
				);
				scene::VehicleWheel role;
				role.MaxSteerAngle = front ? 0.6f : 0.0f;
				role.DriveShare = front ? 0.0f : 1.0f;
				role.HandbrakeShare = front ? 0.0f : 1.0f;
				Store.Set(car.Joints[at0], role);
			}
			car.Driver = scene::AcquireVehicleDriver(
				Store, car.Controller, scene::DriverKind::Script, ecs::NULL_ENTITY
			);
			return car;
		}

		bool Drive(const Car &car, const scene::VehicleCommand &command) {
			return scene::WriteVehicleIntent(Store, car.Controller, car.Driver, command);
		}

		void Run(float seconds) {
			ConstraintWorld::Run(seconds, GRAVITY);
		}

		const scene::WheelState &Wheel(const Car &car, size_t at) const {
			return *Store.Get<scene::WheelState>(car.Joints[at]);
		}

		float Speed(const Car &car) const {
			return scene::VehicleSpeed(Store, car.Controller);
		}
	};
}
