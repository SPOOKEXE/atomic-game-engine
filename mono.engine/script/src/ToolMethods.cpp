#include "ToolMethods.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/script/ScriptCall.hpp>

#include <array>

namespace engine::script {

	namespace {
		// `tool:Activate()`, which is what a click does. It answers nothing: a
		// tool that is disabled or in nobody's hand is not used, and on a client
		// so is one another player holds.
		void ActivateMethod(ScriptCall &call) {
			if (!call.World().Has<scene::Tool>(call.Subject())) call.Raise("Activate is a Tool method");
			(void)scene::ActivateTool(call.World(), call.Subject());
		}

		// `tool:Deactivate()`, which is the button coming up.
		void DeactivateMethod(ScriptCall &call) {
			if (!call.World().Has<scene::Tool>(call.Subject())) call.Raise("Deactivate is a Tool method");
			(void)scene::DeactivateTool(call.World(), call.Subject());
		}

		constexpr std::array<InstanceMethod, 2> TOOL_METHODS{{
			{"Activate", ActivateMethod, "Tool"},
			{"Deactivate", DeactivateMethod, "Tool"},
		}};
	}

	std::span<const InstanceMethod> ToolInstanceMethods() {
		return TOOL_METHODS;
	}
}
