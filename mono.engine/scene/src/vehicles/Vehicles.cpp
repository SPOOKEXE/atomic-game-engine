#include "../PropertyTags.hpp"
#include "../characters/IntentLease.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <type_traits>
#include <utility>

namespace engine::scene {

	namespace {
		using ecs::Classes;
		using ecs::Components;
		using ecs::ComponentSet;
		using ecs::PropertyDescriptor;

		constexpr float DEGREES = 180.0f / std::numbers::pi_v<float>;
		constexpr float MAXIMUM_TORQUE = 1.0e9f;

		constexpr ecs::ComponentDoc VEHICLE_COMPONENT_DOCS[] = {
			{"scene.VehicleController",
			 "On a `VehicleController`: which part is the chassis, and the speeds, torques and steering rate "
			 "its wheels are driven with."},
			{"scene.VehicleWheel",
			 "On a `WheelConstraint`: how far it steers and how much of the vehicle's drive, brake and "
			 "handbrake torque reaches it."},
			{"scene.WheelState",
			 "What physics last found of a wheel: what it stands on, how far it is turned, how fast it "
			 "rolls, "
			 "what its suspension carries and how much it slips. Not sent to clients.",
			 true},
			{"scene.VehicleIntent",
			 "The steering, throttle, brake and handbrake a vehicle acts on, and the driver lease that may "
			 "write them. Not sent to clients and not in a place file.",
			 true},
		};

		constexpr ecs::PropertyDoc CONTROLLER_DOCS[] = {
			{"Chassis",
			 "The part the wheels hang from. Every WheelConstraint whose Attachment0 is on it, or on a part "
			 "welded to it, is a wheel of this vehicle."},
			{"Enabled", "Whether the vehicle answers its driver. Off, the wheels roll freely."},
			{"MaxSpeed", "Top speed the wheels are driven to at full throttle, in metres per second."},
			{"ReverseSpeed", "Top speed at full reverse throttle, in metres per second."},
			{"DriveTorque", "Torque at full throttle on a wheel with a DriveShare of 1, in newton metres."},
			{"BrakeTorque", "Torque at full brake on a wheel with a BrakeShare of 1, in newton metres."},
			{"HandbrakeTorque",
			 "Torque of the handbrake on a wheel with a HandbrakeShare of 1, in newton metres."},
			{"CoastTorque", "Torque that slows every wheel while there is no throttle, in newton metres."},
			{"SteerSpeed", "How fast the wheels turn to the steering asked for, in degrees per second."},
			{"Speed", "Read-only: forward speed of the chassis, in metres per second; negative in reverse."},
			{"Steering", "Read-only, on the server: the steering asked for, -1 left to 1 right."},
			{"Throttle", "Read-only, on the server: the throttle asked for, -1 reverse to 1 forwards."},
			{"Brake", "Read-only, on the server: the brake asked for, 0 to 1."},
			{"Handbrake", "Read-only, on the server: whether the handbrake is pulled."},
			{"Driver", "Read-only, on the server: who has the wheel: None, Player, Script, Bot or Replay."},
		};

		constexpr ecs::PropertyDoc WHEEL_DOCS[] = {
			{"MaxSteerAngle",
			 "How far the wheel's axle turns at full steering, in degrees; the inner wheel turns a little "
			 "more "
			 "and the outer a little less. Negative turns it the other way."},
			{"DriveShare", "How much of the vehicle's DriveTorque reaches this wheel, 0 to 1."},
			{"BrakeShare", "How much of the vehicle's BrakeTorque reaches this wheel, 0 to 1."},
			{"HandbrakeShare", "How much of the vehicle's HandbrakeTorque reaches this wheel, 0 to 1."},
			{"Grounded", "Read-only: whether the wheel touches something."},
			{"Ground", "Read-only: the part the wheel stands on, or nil in the air."},
			{"SteerAngle", "Read-only: how far the wheel is turned now, in degrees, positive to the right."},
			{"SpinSpeed", "Read-only: how fast the wheel rolls, in radians per second, positive forwards."},
			{"Compression",
			 "Read-only: how far the wheel is pushed up from where Attachment0 is, in metres."},
			{"Load", "Read-only: what the suspension carries, in newtons."},
			{"SlipRatio",
			 "Read-only: how much faster the tyre turns than the ground passes, over the ground speed: 0 "
			 "rolls, positive spins, -1 is locked."},
			{"SlipAngle",
			 "Read-only: angle between where the wheel points and where it goes, in degrees, positive when "
			 "it "
			 "slides to the right."},
		};

		template <class Value> constexpr ecs::PropertyType TYPE_OF = ecs::PropertyType::Float;
		template <> constexpr ecs::PropertyType TYPE_OF<bool> = ecs::PropertyType::Bool;
		template <> constexpr ecs::PropertyType TYPE_OF<ecs::Entity> = ecs::PropertyType::Reference;
		template <> constexpr ecs::PropertyType TYPE_OF<core::Name> = ecs::PropertyType::Name;

		// A property of `Row` read by `Read`, and written by `Write` unless that is
		// null. A reader written inside a template takes `const auto &`: MSVC drops
		// the const from a parameter that names the template's own type.
		template <class Row, class Value, auto Read, auto Write = nullptr>
		PropertyDescriptor RowProperty(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = TYPE_OF<Value>;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<Row>()});
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const Row *row = store.Get<Row>(instance);
				if (row == nullptr) return false;
				*static_cast<Value *>(out) = Read(*row);
				return true;
			};
			if constexpr (std::is_null_pointer_v<decltype(Write)>) {
				property.Writable = false;
				property.Writes = &ComponentSet::Intern({});
				property.Set = [](ecs::Store &, ecs::Entity, const void *) { return false; };
			} else {
				property.Writes = property.Reads;
				property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
					Row *row = store.GetMutable<Row>(instance);
					if (row == nullptr) return false;
					Write(*row, *static_cast<const Value *>(value));
					return true;
				};
			}
			return property;
		}

		// A field kept in radians and authored in degrees, between `Low` and
		// `High` degrees.
		template <class Row, float Row::*Member, ecs::Bound Low, ecs::Bound High>
		PropertyDescriptor DegreesProperty(std::string_view name) {
			return RowProperty<
				Row,
				float,
				[](const auto &row) { return row.*Member * DEGREES; },
				[](Row &row, float value) {
					if (std::isfinite(value))
						row.*Member = std::clamp(value, Low.Value(), High.Value()) / DEGREES;
				}>(name);
		}

		template <class Row, float Row::*Member, ecs::Bound Scale = 1.0f>
		PropertyDescriptor ReadOnly(std::string_view name) {
			return RowProperty<Row, float, [](const auto &row) { return row.*Member * Scale.Value(); }>(name);
		}

		// What the driver of a controller asks for now.
		template <auto Member> PropertyDescriptor AskedProperty(std::string_view name) {
			using Value = std::remove_cvref_t<decltype(std::declval<VehicleCommand>().*Member)>;
			PropertyDescriptor property =
				RowProperty<VehicleController, Value, [](const VehicleController &) { return Value{}; }>(
					name
				);
			property.Reads =
				&ComponentSet::Intern({Components::Of<VehicleController>(), Components::Of<VehicleIntent>()});
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				*static_cast<Value *>(out) = VehicleCommandOf(store, instance).*Member;
				return store.Has<VehicleController>(instance);
			};
			return property;
		}

		// The row to write, made on first use. Refused on a replica and for
		// anything that is not a vehicle controller.
		VehicleIntent *WritableIntent(ecs::Store &store, ecs::Entity controller) {
			if (store.AdoptOnly() || !store.Alive(controller) || !store.Has<VehicleController>(controller))
				return nullptr;
			if (!store.Has<VehicleIntent>(controller)) store.Set(controller, VehicleIntent{});
			return store.GetMutable<VehicleIntent>(controller);
		}

		void WriteCommand(VehicleIntent &intent, const VehicleCommand &command) {
			intent.Steering = std::clamp(command.Steering, -1.0f, 1.0f);
			intent.Throttle = std::clamp(command.Throttle, -1.0f, 1.0f);
			intent.Brake = std::clamp(command.Brake, 0.0f, 1.0f);
			intent.Handbrake = command.Handbrake;
		}
	}

	DriverKind VehicleDriverOf(const ecs::Store &store, ecs::Entity controller) {
		const VehicleIntent *intent = store.Get<VehicleIntent>(controller);
		return intent == nullptr ? DriverKind::None : intent->Kind;
	}

	uint32_t
	AcquireVehicleDriver(ecs::Store &store, ecs::Entity controller, DriverKind kind, ecs::Entity holder) {
		if (kind == DriverKind::None || kind == DriverKind::Player) return 0;
		VehicleIntent *intent = WritableIntent(store, controller);
		if (intent == nullptr || !LeaseOpen(*intent, kind, holder)) return 0;
		WriteCommand(*intent, {});
		return MoveLease(store, *intent, kind, holder);
	}

	uint32_t ImplicitVehicleScriptDriver(ecs::Store &store, ecs::Entity controller) {
		if (store.AdoptOnly()) return 0;
		const VehicleIntent *held = store.Get<VehicleIntent>(controller);
		if (held != nullptr && held->Kind == DriverKind::Script && held->Holder == ecs::NULL_ENTITY)
			return held->Generation;
		return AcquireVehicleDriver(store, controller, DriverKind::Script, ecs::NULL_ENTITY);
	}

	uint32_t GrantVehicleDriver(ecs::Store &store, ecs::Entity controller, ecs::Entity player) {
		VehicleIntent *intent = WritableIntent(store, controller);
		if (intent == nullptr ||
			(intent->Kind == DriverKind::Player && intent->Holder != player && store.Alive(intent->Holder)))
			return 0;
		WriteCommand(*intent, {});
		return MoveLease(store, *intent, DriverKind::Player, player);
	}

	bool ReleaseVehicleDriver(ecs::Store &store, ecs::Entity controller, uint32_t generation) {
		if (store.AdoptOnly() || generation == 0) return false;
		VehicleIntent *intent = store.GetMutable<VehicleIntent>(controller);
		if (intent == nullptr || intent->Kind == DriverKind::None || intent->Generation != generation)
			return false;
		WriteCommand(*intent, {});
		(void)MoveLease(store, *intent, DriverKind::None, ecs::NULL_ENTITY);
		return true;
	}

	bool WriteVehicleIntent(
		ecs::Store &store, ecs::Entity controller, uint32_t generation, const VehicleCommand &command
	) {
		if (store.AdoptOnly() || generation == 0 || !std::isfinite(command.Steering) ||
			!std::isfinite(command.Throttle) || !std::isfinite(command.Brake))
			return false;
		VehicleIntent *intent = store.GetMutable<VehicleIntent>(controller);
		if (intent == nullptr || intent->Kind == DriverKind::None || intent->Generation != generation)
			return false;
		WriteCommand(*intent, command);
		intent->Sequence++;
		intent->WrittenTick = store.Time().Tick;
		return true;
	}

	VehicleCommand VehicleCommandOf(const ecs::Store &store, ecs::Entity controller) {
		const VehicleIntent *intent = store.Get<VehicleIntent>(controller);
		if (intent == nullptr || LeaseLapsed(store, *intent)) return {};
		return {intent->Steering, intent->Throttle, intent->Brake, intent->Handbrake};
	}

	float VehicleSpeed(const ecs::Store &store, ecs::Entity controller) {
		const VehicleController *vehicle = store.Get<VehicleController>(controller);
		if (vehicle == nullptr) return 0.0f;
		const Transform *placed = store.Get<Transform>(vehicle->Chassis);
		const Motion *motion = store.Get<Motion>(vehicle->Chassis);
		return placed == nullptr || motion == nullptr ? 0.0f : motion->Linear.Dot(placed->Frame.LookVector());
	}

	void RegisterVehicleComponents() {
		Components::Register<VehicleController>("scene.VehicleController");
		Components::Register<VehicleWheel>("scene.VehicleWheel");
		Components::Register<WheelState>("scene.WheelState");
		Components::Register<VehicleIntent>("scene.VehicleIntent");
		Components::Document(VEHICLE_COMPONENT_DOCS);
	}

	void RegisterVehicleClasses() {
		using Controller = VehicleController;
		const ecs::ClassId controller = Classes::Register(
			"VehicleController",
			Classes::Find(core::Name("Instance")),
			std::array{Components::Of<VehicleController>()}
		);
		Classes::Property<&Controller::Chassis>(controller, "Chassis");
		Classes::Property<&Controller::Enabled>(controller, "Enabled");
		Classes::ClampedProperty<&Controller::MaxSpeed, 0.0f, 1000.0f>(controller, "MaxSpeed");
		Classes::ClampedProperty<&Controller::ReverseSpeed, 0.0f, 1000.0f>(controller, "ReverseSpeed");
		Classes::ClampedProperty<&Controller::DriveTorque, 0.0f, MAXIMUM_TORQUE>(controller, "DriveTorque");
		Classes::ClampedProperty<&Controller::BrakeTorque, 0.0f, MAXIMUM_TORQUE>(controller, "BrakeTorque");
		Classes::ClampedProperty<&Controller::HandbrakeTorque, 0.0f, MAXIMUM_TORQUE>(
			controller, "HandbrakeTorque"
		);
		Classes::ClampedProperty<&Controller::CoastTorque, 0.0f, MAXIMUM_TORQUE>(controller, "CoastTorque");
		Classes::Computed(
			controller, DegreesProperty<Controller, &Controller::SteerSpeed, 0.0f, 3600.0f>("SteerSpeed")
		);
		PropertyDescriptor speed =
			RowProperty<Controller, float, [](const Controller &) { return 0.0f; }>("Speed");
		speed.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
			*static_cast<float *>(out) = VehicleSpeed(store, instance);
			return store.Has<VehicleController>(instance);
		};
		Classes::Computed(controller, speed);
		Classes::Computed(controller, AskedProperty<&VehicleCommand::Steering>("Steering"));
		Classes::Computed(controller, AskedProperty<&VehicleCommand::Throttle>("Throttle"));
		Classes::Computed(controller, AskedProperty<&VehicleCommand::Brake>("Brake"));
		Classes::Computed(controller, AskedProperty<&VehicleCommand::Handbrake>("Handbrake"));
		PropertyDescriptor driver =
			RowProperty<Controller, core::Name, [](const Controller &) { return core::Name(); }>("Driver");
		driver.Reads =
			&ComponentSet::Intern({Components::Of<VehicleController>(), Components::Of<VehicleIntent>()});
		driver.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
			*static_cast<core::Name *>(out) =
				core::Name(DescribeDriverKind(VehicleDriverOf(store, instance)));
			return store.Has<VehicleController>(instance);
		};
		Classes::Computed(controller, driver);
		TagDeclaredProperties(controller, core::Name("Physics"));
		Classes::Document(controller, CONTROLLER_DOCS);

		const ecs::ClassId wheel = Classes::Register(
			"WheelConstraint",
			ConstraintClass(),
			std::array{Components::Of<VehicleWheel>(), Components::Of<WheelState>()}
		);
		// The axle turns freely and the suspension slides a little each way. The
		// rest of the joint holds.
		Constraint joint;
		joint.Angular[0] = ConstraintMotion::Free;
		joint.Linear[1] = ConstraintMotion::Limited;
		std::fill_n(joint.LinearLower, CONSTRAINT_AXES, -0.2f);
		std::fill_n(joint.LinearUpper, CONSTRAINT_AXES, 0.2f);
		joint.Stiffness = 30000.0f;
		joint.Damping = 3000.0f;
		joint.DisableCollisions = true;
		Classes::Default(wheel, joint);

		Classes::Computed(
			wheel, DegreesProperty<VehicleWheel, &VehicleWheel::MaxSteerAngle, -80.0f, 80.0f>("MaxSteerAngle")
		);
		Classes::ClampedProperty<&VehicleWheel::DriveShare, 0.0f, 1.0f>(wheel, "DriveShare");
		Classes::ClampedProperty<&VehicleWheel::BrakeShare, 0.0f, 1.0f>(wheel, "BrakeShare");
		Classes::ClampedProperty<&VehicleWheel::HandbrakeShare, 0.0f, 1.0f>(wheel, "HandbrakeShare");
		Classes::Computed(wheel, RowProperty<WheelState, bool, [](const WheelState &state) {
							  return state.Ground != ecs::NULL_ENTITY;
						  }>("Grounded"));
		Classes::Computed(wheel, RowProperty<WheelState, ecs::Entity, [](const WheelState &state) {
							  return state.Ground;
						  }>("Ground"));
		Classes::Computed(wheel, ReadOnly<WheelState, &WheelState::SteerAngle, DEGREES>("SteerAngle"));
		Classes::Computed(wheel, ReadOnly<WheelState, &WheelState::SpinSpeed>("SpinSpeed"));
		Classes::Computed(wheel, ReadOnly<WheelState, &WheelState::Compression>("Compression"));
		Classes::Computed(wheel, ReadOnly<WheelState, &WheelState::Load>("Load"));
		Classes::Computed(wheel, ReadOnly<WheelState, &WheelState::SlipRatio>("SlipRatio"));
		Classes::Computed(wheel, ReadOnly<WheelState, &WheelState::SlipAngle, DEGREES>("SlipAngle"));
		TagDeclaredProperties(wheel, core::Name("Physics"));
		Classes::Document(wheel, WHEEL_DOCS);
	}
}
