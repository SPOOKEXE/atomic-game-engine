#include <engine/control/HookClient.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/Universe.hpp>

#include <nlohmann/json.hpp>

namespace engine::control {

	bool SubscribeHooks(ecs::Store &store, core::HookFamily family, bool wanted) {
		const core::HookMask asked = store.Hooks().AskedBy(core::HookConsumer::Control);
		store.AskHooks(core::HookConsumer::Control, wanted ? asked | family : asked.Without(family));
		return asked.Has(family);
	}

	bool SubscribeArgument(const nlohmann::json &arguments, bool &subscribe, std::string &failure) {
		subscribe = true;
		const auto field = arguments.find("subscribe");
		if (field == arguments.end()) return true;
		if (!field->is_boolean()) {
			failure = "validation_failed: subscribe must be a boolean";
			return false;
		}
		subscribe = field->get<bool>();
		return true;
	}

	bool HookClient::Follow(bool connected, world::Universe &worlds) {
		const bool left = Attached && !connected;
		if (left) {
			for (const world::WorldId id : worlds.Worlds()) {
				if (worlds.IsRemote(id)) continue;
				(void)worlds.Enter(id, [](ecs::Store &store) {
					store.AskHooks(core::HookConsumer::Control, {});
				});
			}
		}
		Attached = connected;
		return left;
	}
}
