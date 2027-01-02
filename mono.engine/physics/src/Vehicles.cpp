#include "JointsInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "VehiclesInternal.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;

		// Under this ground speed, in metres per second, slip is measured against
		// it instead, so a wheel starting from rest has a slip that is a number.
		constexpr float SLIP_SPEED = 1.0f;

		// Below this a wheel goes nowhere in particular and has no slip angle.
		constexpr float CREEP_SPEED = 0.1f;

		// The least radius a wheel is taken to have, in metres.
		constexpr float MINIMUM_RADIUS = 0.01f;

		// A wheel closer than this to the line the vehicle turns about does not
		// steer it, in metres.
		constexpr float MINIMUM_BASE = 0.05f;

		// One vehicle of the step, by the body its chassis is solved as.
		struct Vehicle {
			Entity Body;
			Entity Owner;
			Entity Chassis;
			const scene::VehicleController *Settings = nullptr;
			scene::VehicleCommand Command;
			// The middle of its wheels across, and the line its unsteered wheels
			// stand on (all of them when every wheel steers), in metres right and
			// forwards of the chassis. It turns about a point on that line.
			float Middle = 0.0f;
			float Pivot = 0.0f;
		};

		float Sane(float value, float least, float most) {
			return std::isfinite(value) ? std::clamp(value, least, most) : 0.0f;
		}

		// The settings as the step may use them, whatever a file held.
		constexpr float MAXIMUM_SPEED = 1000.0f;
		constexpr float MAXIMUM_TORQUE = 1.0e9f;
		constexpr float MAXIMUM_STEER = 1.4f;

		std::vector<Vehicle> FindVehicles(ecs::Store &store, const PhysicsScope &scope) {
			std::vector<Vehicle> found;
			Scoped(store.Query<const scene::VehicleController>(), scope)
				.Each([&](Entity owner, const scene::VehicleController &vehicle) {
					ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
					if (!InScopeRow(store, owner, scope) || !store.Has<scene::Transform>(vehicle.Chassis))
						return;
					found.push_back(
						{LeadOf(*scope.World, vehicle.Chassis),
						 owner,
						 vehicle.Chassis,
						 &vehicle,
						 scene::VehicleCommandOf(store, owner)}
					);
				});
			std::sort(found.begin(), found.end(), [](const Vehicle &a, const Vehicle &b) {
				return a.Body.Id != b.Body.Id ? a.Body.Id < b.Body.Id : a.Owner.Id < b.Owner.Id;
			});
			// Two controllers on one chassis are one vehicle, driven by the first.
			found.erase(
				std::unique(
					found.begin(),
					found.end(),
					[](const Vehicle &a, const Vehicle &b) { return a.Body == b.Body; }
				),
				found.end()
			);
			return found;
		}

		// The distance from the axle to the ground: the radius of a cylinder or
		// ball, and half the widest side of anything else.
		float RadiusOf(const ecs::Store &store, Entity wheel) {
			const scene::Collider *collider = store.Get<scene::Collider>(wheel);
			if (collider == nullptr) return MINIMUM_RADIUS;
			const Vector3 &half = collider->Extent;
			const bool round =
				collider->Shape == scene::ShapeKind::Sphere || collider->Shape == scene::ShapeKind::Cylinder;
			const float radius = round ? half.X : std::max({half.X, half.Y, half.Z});
			return std::isfinite(radius) ? std::max(radius, MINIMUM_RADIUS) : MINIMUM_RADIUS;
		}

		// Sets the wheel's motor from the controls: towards full speed with what
		// the engine has left over the brakes, towards a stop when the brakes win.
		void SetMotor(
			const scene::VehicleController &vehicle,
			const scene::VehicleCommand &command,
			const scene::VehicleWheel &wheel,
			const WheelRun &run,
			scene::WheelState &state
		) {
			const auto torque = [](float most, float share) {
				return Sane(most, 0.0f, MAXIMUM_TORQUE) * Sane(share, 0.0f, 1.0f);
			};
			const float engine = torque(vehicle.DriveTorque, wheel.DriveShare) * std::abs(command.Throttle);
			const float brakes =
				torque(vehicle.BrakeTorque, wheel.BrakeShare) * command.Brake +
				(command.Handbrake ? torque(vehicle.HandbrakeTorque, wheel.HandbrakeShare) : 0.0f) +
				(command.Throttle == 0.0f ? torque(vehicle.CoastTorque, 1.0f) : 0.0f);
			const float wanted = command.Throttle >= 0.0f ? Sane(vehicle.MaxSpeed, 0.0f, MAXIMUM_SPEED)
														  : -Sane(vehicle.ReverseSpeed, 0.0f, MAXIMUM_SPEED);
			// Rolling against the throttle, both slow the wheel.
			if (state.SpinSpeed * wanted < 0.0f) {
				state.DriveSpeed = 0.0f;
				state.DriveTorque = engine + brakes;
			} else {
				state.DriveSpeed = engine > brakes ? -run.AxleSign * wanted / run.Radius : 0.0f;
				state.DriveTorque = std::abs(engine - brakes);
			}
		}

		// The velocity of `body` where `point` is.
		Vector3 VelocityAt(const ecs::Store &store, Entity body, const Vector3 &point) {
			const scene::Motion *motion = store.Get<scene::Motion>(body);
			const scene::Transform *placed = store.Get<scene::Transform>(body);
			if (motion == nullptr || placed == nullptr) return {};
			return motion->Linear + motion->Angular.Cross(point - placed->Frame.Position);
		}

		CFrame AttachedFrame(const ecs::Store &store, Entity part, Entity attachment) {
			const scene::Transform *placed = store.Get<scene::Transform>(part);
			const scene::Attachment *at = store.Get<scene::Attachment>(attachment);
			return (placed == nullptr ? CFrame() : placed->Frame) * (at == nullptr ? CFrame() : at->Frame);
		}

		// The vehicle a wheel on `chassis` belongs to, or null.
		Vehicle *VehicleOf(const PhysicsWorld &world, std::vector<Vehicle> &vehicles, Entity chassis) {
			const Entity body = LeadOf(world, chassis);
			const auto at = std::lower_bound(
				vehicles.begin(), vehicles.end(), body, [](const Vehicle &one, Entity wanted) {
					return one.Body.Id < wanted.Id;
				}
			);
			return at != vehicles.end() && at->Body == body ? &*at : nullptr;
		}

		// Where each wheel hangs on its vehicle, and the line the vehicle turns
		// about. `owners` is the vehicle of each wheel.
		void PlaceWheels(
			const ecs::Store &store,
			std::vector<WheelRun> &wheels,
			std::vector<Vehicle> &vehicles,
			const std::vector<Vehicle *> &owners
		) {
			struct Line {
				float Across = 0.0f;
				float All = 0.0f;
				float Straight = 0.0f;
				float Count = 0.0f;
				float StraightCount = 0.0f;
			};
			std::vector<Line> lines(vehicles.size());
			for (size_t at = 0; at < wheels.size(); at++) {
				if (owners[at] == nullptr) continue;
				WheelRun &run = wheels[at];
				const CFrame &chassis = store.Get<scene::Transform>(owners[at]->Chassis)->Frame;
				const Vector3 hung =
					chassis.PointToObjectSpace(AttachedFrame(store, run.Chassis, run.Attachment0).Position);
				run.Across = hung.X;
				run.Ahead = -hung.Z;
				Line &line = lines[static_cast<size_t>(owners[at] - vehicles.data())];
				line.Across += run.Across;
				line.All += run.Ahead;
				line.Count += 1.0f;
				if (store.Get<scene::VehicleWheel>(run.Owner)->MaxSteerAngle != 0.0f) continue;
				line.Straight += run.Ahead;
				line.StraightCount += 1.0f;
			}
			for (size_t at = 0; at < vehicles.size(); at++) {
				const Line &line = lines[at];
				if (line.Count == 0.0f) continue;
				vehicles[at].Middle = line.Across / line.Count;
				vehicles[at].Pivot =
					line.StraightCount > 0.0f ? line.Straight / line.StraightCount : line.All / line.Count;
			}
		}

		// The angle that has one wheel roll about the same point as the rest when
		// the middle of its axle is turned by `angle`: the inner wheel turns more.
		float Rolling(const Vehicle &vehicle, const WheelRun &run, float angle) {
			const float ahead = run.Ahead - vehicle.Pivot;
			const float slope = std::tan(angle);
			const float reach = ahead - (run.Across - vehicle.Middle) * slope;
			// Too near the line, or turning so tightly that the centre is under the
			// wheel: it keeps the angle it was asked for.
			if (std::abs(ahead) < MINIMUM_BASE || reach * ahead <= 0.0f) return angle;
			return std::atan(ahead * slope / reach);
		}

		// Positive steering is to the right, which turns about the up axis the
		// negative way.
		CFrame Steered(const CFrame &frame, float angle) {
			return angle == 0.0f ? frame : frame * CFrame::FromAxisAngle(Vector3::YAxis, -angle);
		}

		// Finds what each wheel stands on: of everything it touches, what holds it
		// up the most along the suspension.
		void FindGround(const PhysicsWorld &world, const ecs::Store &store, std::vector<WheelRun> &wheels) {
			std::vector<std::pair<uint64_t, size_t>> byPart;
			byPart.reserve(wheels.size());
			for (size_t at = 0; at < wheels.size(); at++)
				byPart.emplace_back(wheels[at].Wheel.Id, at);
			std::sort(byPart.begin(), byPart.end());
			const auto touch = [&](Entity part, Entity other, const ContactManifold &manifold, float sign) {
				auto at = std::lower_bound(byPart.begin(), byPart.end(), std::pair{part.Id, size_t{0}});
				for (; at != byPart.end() && at->first == part.Id; ++at) {
					WheelRun &run = wheels[at->second];
					const Vector3 normal = manifold.Normal * sign;
					const float holds = normal.Dot(
						Steered(AttachedFrame(store, run.Chassis, run.Attachment0), 0.0f).UpVector()
					);
					if (!(holds > run.Holds)) continue;
					run.Holds = holds;
					run.Ground = other;
					run.Normal = normal;
					run.Point = {};
					for (size_t point = 0; point < manifold.PointCount; point++)
						run.Point = run.Point + manifold.Points[point].Position;
					run.Point = run.Point / static_cast<float>(manifold.PointCount);
				}
			};
			for (const ContactManifold &manifold : world.Manifolds()) {
				if (manifold.Trigger || manifold.PointCount == 0) continue;
				// The normal runs from A to B; each wheel reads it towards itself.
				touch(manifold.A, manifold.B, manifold, -1.0f);
				touch(manifold.B, manifold.A, manifold, 1.0f);
			}
		}
	}

	void DriveVehicles(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr || scope.Joints == nullptr) return;
		std::vector<WheelRun> &wheels = scope.Joints->Wheels;
		wheels.clear();
		Scoped(store.Query<const scene::Constraint, const scene::VehicleWheel>(), scope)
			.Each([&](Entity owner, const scene::Constraint &joint, const scene::VehicleWheel &) {
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				Entity chassis, wheel;
				if (!joint.Enabled || !InScopeRow(store, owner, scope) ||
					!scene::JointBodies(store, joint, chassis, wheel) || wheel == ecs::NULL_ENTITY)
					return;
				WheelRun run;
				run.Owner = owner;
				run.Chassis = chassis;
				run.Wheel = wheel;
				run.Attachment0 = joint.Attachment0;
				run.Attachment1 = joint.Attachment1;
				run.Radius = RadiusOf(store, wheel);
				wheels.push_back(run);
			});
		if (wheels.empty()) return;
		ENGINE_PROFILE_CAT("physics.vehicles", core::ProfileCategory::Physics);
		ENGINE_DELTA("physics.vehicles.wheels");
		std::sort(wheels.begin(), wheels.end(), [](const WheelRun &a, const WheelRun &b) {
			return a.Owner.Id < b.Owner.Id;
		});

		std::vector<Vehicle> vehicles = FindVehicles(store, scope);
		std::vector<Vehicle *> owners;
		owners.reserve(wheels.size());
		for (const WheelRun &run : wheels)
			owners.push_back(VehicleOf(*scope.World, vehicles, run.Chassis));
		PlaceWheels(store, wheels, vehicles, owners);

		const float delta = PhysicsStepSeconds(store);
		for (size_t at = 0; at < wheels.size(); at++) {
			WheelRun &run = wheels[at];
			const Vehicle *vehicle = owners[at];
			const bool owned = vehicle != nullptr;
			const Entity facing = owned ? vehicle->Chassis : run.Chassis;
			const CFrame anchor = AttachedFrame(store, run.Chassis, run.Attachment0);
			const bool right =
				anchor.RightVector().Dot(store.Get<scene::Transform>(facing)->Frame.RightVector()) >= 0.0f;
			run.AxleSign = right ? 1.0f : -1.0f;
			run.Driven = owned;
			scene::WheelState *state = store.GetMutable<scene::WheelState>(run.Owner);
			if (state == nullptr) continue;
			const bool active = owned && vehicle->Settings->Enabled;
			const scene::VehicleCommand command = active ? vehicle->Command : scene::VehicleCommand{};
			const scene::VehicleWheel &wheel = *store.Get<scene::VehicleWheel>(run.Owner);

			float target = command.Steering * Sane(wheel.MaxSteerAngle, -MAXIMUM_STEER, MAXIMUM_STEER);
			if (owned && target != 0.0f) target = Rolling(*vehicle, run, target);
			const float reach =
				owned ? Sane(vehicle->Settings->SteerSpeed, 0.0f, MAXIMUM_SPEED) * delta : 0.0f;
			const float turn = Sane(target - state->SteerAngle, -reach, reach);
			state->SteerAngle = Sane(state->SteerAngle + turn, -MAXIMUM_STEER, MAXIMUM_STEER);
			state->DriveSpeed = 0.0f;
			state->DriveTorque = 0.0f;
			if (active) SetMotor(*vehicle->Settings, command, wheel, run, *state);
			run.Steer = state->SteerAngle;
			run.Speed = state->DriveSpeed;
			run.Torque = state->DriveTorque;

			const Entity body = LeadOf(*scope.World, run.Chassis);
			const bool asked = turn != 0.0f || (command.Throttle != 0.0f && run.Torque > 0.0f);
			if (asked && scope.World->Sleeping(body)) (void)SetSleeping(store, body, false);
		}
	}

	void AimWheels(const ecs::Store &, const PhysicsScope &scope, std::vector<ActiveJoint> &joints) {
		auto joint = joints.begin();
		for (WheelRun &run : scope.Joints->Wheels) {
			while (joint != joints.end() && joint->Owner.Id < run.Owner.Id)
				++joint;
			if (joint == joints.end()) return;
			if (joint->Owner != run.Owner) continue;
			joint->Frame0 = Steered(joint->Frame0, run.Steer);
			if (!run.Driven) continue;
			run.Joint = *joint->Joint;
			run.Joint.AngularActuator = scene::ConstraintActuator::Motor;
			run.Joint.AngularVelocity = run.Speed;
			run.Joint.MaxTorque = run.Torque;
			joint->Joint = &run.Joint;
		}
	}

	void ReportWheels(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr || scope.Joints == nullptr || scope.Joints->Wheels.empty()) return;
		std::vector<WheelRun> &wheels = scope.Joints->Wheels;
		FindGround(*scope.World, store, wheels);
		const std::vector<JointRecord> &records = PipelineInternals::Solver(*scope.World).Records;
		const float delta = PhysicsStepSeconds(store);
		size_t cursor = 0;
		for (const WheelRun &run : wheels) {
			scene::WheelState *state = store.GetMutable<scene::WheelState>(run.Owner);
			if (state == nullptr) continue;
			state->SlipRatio = 0.0f;
			state->SlipAngle = 0.0f;
			// What a sleeping wheel stood on it still stands on.
			if (scope.World->Sleeping(LeadOf(*scope.World, run.Wheel))) {
				state->SpinSpeed = 0.0f;
				continue;
			}

			const CFrame anchor = Steered(AttachedFrame(store, run.Chassis, run.Attachment0), run.Steer);
			const CFrame hub = AttachedFrame(store, run.Wheel, run.Attachment1);
			const Vector3 axle = anchor.RightVector() * run.AxleSign;
			const scene::Motion *turning = store.Get<scene::Motion>(run.Wheel);
			const scene::Motion *carried = store.Get<scene::Motion>(run.Chassis);
			const Vector3 spin = turning == nullptr ? Vector3{} : turning->Angular;
			state->SpinSpeed = -axle.Dot(spin - (carried == nullptr ? Vector3{} : carried->Angular));
			state->Compression = (hub.Position - anchor.Position).Dot(anchor.UpVector());

			while (cursor < records.size() && records[cursor].Owner.Id < run.Owner.Id)
				cursor++;
			state->Load = 0.0f;
			if (cursor < records.size() && records[cursor].Owner == run.Owner && delta > 0.0f)
				state->Load = -(records[cursor].Impulse[JOINT_DRIVE_LINEAR + 1] +
								records[cursor].Impulse[JOINT_HOLD_LINEAR + 1]) /
							  delta;

			state->Ground = run.Ground;
			if (run.Ground == ecs::NULL_ENTITY) continue;
			state->ContactPoint = run.Point;
			state->ContactNormal = run.Normal;
			const Vector3 forward = run.Normal.Cross(axle).Unit();
			const Vector3 aside = forward.Cross(run.Normal);
			const Vector3 ground = VelocityAt(store, run.Ground, run.Point);
			const Vector3 travel = (turning == nullptr ? Vector3{} : turning->Linear) - ground;
			const Vector3 scrub = VelocityAt(store, run.Wheel, run.Point) - ground;
			const float speed = travel.Dot(forward);
			const float surface = speed - scrub.Dot(forward);
			const float direction = std::abs(speed) >= SLIP_SPEED ? speed : speed + surface;
			state->SlipRatio =
				(surface - speed) * (direction < 0.0f ? -1.0f : 1.0f) / std::max(std::abs(speed), SLIP_SPEED);
			if (travel.Magnitude() > CREEP_SPEED)
				state->SlipAngle = std::atan2(travel.Dot(aside), std::abs(speed));
		}
	}
}
