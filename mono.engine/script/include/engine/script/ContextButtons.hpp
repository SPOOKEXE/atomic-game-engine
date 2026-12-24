#pragma once

// The buttons `ContextActionService` puts on a touch screen for bound actions.
//
// An `ImageButton` each, in a `ScreenGui` called `ContextActionGui` of the local
// player's `PlayerGui`: in the first free place around the engine's jump button, unless
// a script puts it elsewhere. A finger on it is found as on any other button of the
// interface, and `ButtonPressOf` says whose press that is.
//
// @tier L9 · shared

#include <engine/core/types/UDim.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/script/Actions.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::script {

	// The interface that holds the buttons.
	inline constexpr std::string_view CONTEXT_GUI = "ContextActionGui";

	// Makes the button of an action that has just been bound.
	//
	// @param client Whether a client's script asks, whose instances are its own.
	// @return False without a local player, or when every place is taken.
	bool AddTouchButton(ecs::Store &store, ActionStack &actions, std::string_view name, bool client);

	// Takes away the buttons of actions that are gone, and lays the others out again for
	// the screen as it is. Once a beat, and at once where actions are unbound.
	void KeepTouchButtons(ecs::Store &store, ActionStack &actions);

	// One press or release of an action's button.
	struct ButtonPress {
		// The action, valid until the stack changes.
		const BoundAction *Action = nullptr;
		// What its handler is told.
		InputReport Report;
	};

	// The press an interface event is, if it is one of an action's button.
	std::optional<ButtonPress>
	ButtonPressOf(const ecs::Store &store, const ActionStack &actions, const gui::GuiEvent &event);

	// What a script changes about a button. Nothing without one.
	//@{
	void SetButtonTitle(ecs::Store &store, BoundAction &action, std::string title);
	void SetButtonImage(ecs::Store &store, BoundAction &action, std::string image);
	void SetButtonPosition(ecs::Store &store, BoundAction &action, const core::UDim2 &position);
	//@}
}
