#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>

#include <array>
#include <string>
#include <vector>

namespace engine::script {
	namespace {
		std::vector<ecs::Entity> ServicesOf(ScriptCall &call) {
			const ecs::Store &store = call.World();
			std::vector<ecs::Entity> services;
			store.EachRoot([&](ecs::Entity root) {
				if (IsGameService(store, root)) services.push_back(root);
			});
			return services;
		}

		void GameIsA(ScriptCall &call) {
			const std::string name = call.AsString(0);
			call.ReturnBoolean(name == DATA_MODEL_CLASS || name == "ServiceProvider" || name == "Instance");
		}

		void GameGetChildren(ScriptCall &call) {
			call.ReturnInstances(ServicesOf(call));
		}

		void GameFindFirstChild(ScriptCall &call) {
			const std::string wanted = call.AsString(0);
			const bool recursive = call.OptionalBoolean(1, false);
			const bool client = call.Role().Client && !call.Role().Server;
			const std::vector<ecs::Entity> services = ServicesOf(call);
			for (const ecs::Entity service : services)
				if (call.World().InstanceNameOf(service).Text() == wanted)
					return call.ReturnInstance(service);
			if (recursive) {
				for (const ecs::Entity service : services) {
					const ecs::Entity found = FindInstanceChild(call.World(), service, wanted, true, client);
					if (found != ecs::NULL_ENTITY) return call.ReturnInstance(found);
				}
			}
			call.ReturnInstance(ecs::NULL_ENTITY);
		}

		void FindService(ScriptCall &call, bool derived) {
			const ecs::ClassId wanted = ecs::Classes::Find(core::Name(call.AsString(0)));
			if (wanted.IsValid()) {
				for (const ecs::Entity service : ServicesOf(call)) {
					if (derived ? call.World().IsA(service, wanted) : call.World().ClassOf(service) == wanted)
						return call.ReturnInstance(service);
				}
			}
			call.ReturnInstance(ecs::NULL_ENTITY);
		}

		void GameFindFirstChildOfClass(ScriptCall &call) {
			FindService(call, false);
		}

		void GameFindFirstChildWhichIsA(ScriptCall &call) {
			FindService(call, true);
		}

		constexpr std::array<ServiceMethod, 5> METHODS{{
			{"FindFirstChild", GameFindFirstChild},
			{"FindFirstChildOfClass", GameFindFirstChildOfClass},
			{"FindFirstChildWhichIsA", GameFindFirstChildWhichIsA},
			{"GetChildren", GameGetChildren},
			{"IsA", GameIsA},
		}};
	}

	std::span<const ServiceMethod> DataModelMethods() {
		return METHODS;
	}
}
