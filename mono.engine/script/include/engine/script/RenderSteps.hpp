#pragma once

// `RunService:BindToRenderStep`'s table: named functions run once per presented
// frame on a client, in priority order.
//
// Shared machinery in `SignalTable`'s shape: the order lives here and the
// callables stay opaque `CallbackRef`s, so the Luau and JavaScript render pumps
// walk one list and neither VM holds a second copy of the rule.
//
// **The frame's order is Roblox's.** Bound functions run lowest priority first
// (`Enum.RenderPriority`: `First` 0, `Input` 100, `Camera` 200, `Character` 300,
// `Last` 2000), and `RunService.RenderStepped` connections fire after all of
// them. Equal priorities run in bind order.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/script/Signals.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// One function bound with `BindToRenderStep`.
	//
	// @since v0.26
	struct RenderStepBinding {
		// What the script bound it as; `UnbindFromRenderStep` names it.
		std::string Name;

		// Lower runs first.
		int Priority = 0;

		// The VM's name for the function.
		CallbackRef Callback = 0;
	};

	// The number an `Enum.RenderPriority` member stands for, or nothing for a
	// name that is not one. `EnumItem` carries no number in this engine, so the
	// method takes the member itself and this is where its value lives.
	std::optional<int> RenderPriorityValue(core::Name member);

	// Every function one VM has bound, in run order.
	//
	// @since v0.26
	class RenderStepBindings {
	  public:
		// Binds a function, replacing one of the same name, as Roblox does.
		//
		// @param released Filled with the callable a replaced binding held.
		// @return `true` when something was replaced and `released` is set.
		bool Bind(RenderStepBinding binding, CallbackRef &released);

		// Drops one binding by name.
		//
		// @param released Filled with the callable it held.
		// @return `false` when nothing of that name is bound.
		bool Unbind(std::string_view name, CallbackRef &released);

		// Drops whatever holds `callback`, for a script that stopped.
		bool DropCallback(CallbackRef callback);

		// Every binding, lowest priority first. A pump copies this before
		// calling, because a bound function may bind or unbind.
		std::span<const RenderStepBinding> Entries() const;

	  private:
		std::vector<RenderStepBinding> Bound;
	};
}
