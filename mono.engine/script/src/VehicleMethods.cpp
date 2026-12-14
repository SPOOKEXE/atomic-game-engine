// See `VehicleMethods.hpp`.

#include "VehicleMethods.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>
#include <engine/script/ScriptCall.hpp>

#include <string>

namespace engine::script {
	namespace {
		constexpr const char *VEHICLE_CLASS = "VehicleController";

		// Method names are found on every instance, so each body checks its own.
		void RequireVehicle(ScriptCall &call, const char *method) {
			if (!call.World().IsA(call.Subject(), ecs::Classes::Find(core::Name(VEHICLE_CLASS))))
				call.Raise((std::string(method) + " is a VehicleController method").c_str());
			if ((call.Role().Client && !call.Role().Server) || call.World().AdoptOnly())
				call.Raise((std::string(method) + " is the server's; a client drives from a Seat").c_str());
		}

		void Drive(ScriptCall &call) {
			RequireVehicle(call, "Drive");
			scene::VehicleCommand command;
			command.Steering = static_cast<float>(call.AsNumber(0));
			command.Throttle = static_cast<float>(call.AsNumber(1));
			if (call.Arguments() > 2 && !call.IsNil(2)) command.Brake = static_cast<float>(call.AsNumber(2));
			command.Handbrake = call.OptionalBoolean(3, false);
			const uint32_t lease = scene::ImplicitVehicleScriptDriver(call.World(), call.Subject());
			call.ReturnBoolean(
				lease != 0 && scene::WriteVehicleIntent(call.World(), call.Subject(), lease, command)
			);
		}

		void StopDriving(ScriptCall &call) {
			RequireVehicle(call, "StopDriving");
			const bool script =
				scene::VehicleDriverOf(call.World(), call.Subject()) == scene::DriverKind::Script;
			const uint32_t lease =
				script ? scene::ImplicitVehicleScriptDriver(call.World(), call.Subject()) : 0;
			call.ReturnBoolean(scene::ReleaseVehicleDriver(call.World(), call.Subject(), lease));
		}
	}

	std::span<const InstanceMethod> VehicleInstanceMethods() {
		static constexpr InstanceMethod METHODS[] = {
			{"Drive", Drive, VEHICLE_CLASS},
			{"StopDriving", StopDriving, VEHICLE_CLASS},
		};
		return METHODS;
	}
}
