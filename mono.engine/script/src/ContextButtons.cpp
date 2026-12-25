#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Event.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/ContextButtons.hpp>
#include <engine/script/InstanceShim.hpp>

#include <algorithm>
#include <span>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using inputactions::PlacedTouchControl;

		constexpr std::string_view TITLE = "ActionTitle";

		template <typename Value>
		void Write(ecs::Store &store, ecs::Entity instance, std::string_view property, const Value &value) {
			(void)store.SetProperty(instance, core::Name(property), &value, sizeof(value));
		}

		ecs::Entity Make(
			ecs::Store &store,
			std::string_view className,
			std::string_view name,
			ecs::Entity parent,
			bool client
		) {
			const ecs::Entity made = CreateScriptInstance(store, className, parent, client).Instance;
			if (made != ecs::NULL_ENTITY) (void)store.SetInstanceName(made, name);
			return made;
		}

		// The interface that holds the buttons, made when `make` says so.
		ecs::Entity Holder(ecs::Store &store, bool make, bool client) {
			const auto *player = store.Resource<scene::LocalPlayer>();
			if (player == nullptr || !store.Alive(player->Instance)) return ecs::NULL_ENTITY;
			const ecs::Entity playerGui = store.FindFirstChild(player->Instance, "PlayerGui");
			if (playerGui == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
			const ecs::Entity found = store.FindFirstChild(playerGui, std::string(CONTEXT_GUI));
			if (found != ecs::NULL_ENTITY || !make) return found;
			const ecs::Entity gui = Make(store, "ScreenGui", CONTEXT_GUI, playerGui, client);
			if (gui != ecs::NULL_ENTITY) Write(store, gui, "ResetOnSpawn", false);
			return gui;
		}

		// Where a button of this class is, as `LayOut` wrote it.
		PlacedTouchControl PlaceOf(const ecs::Store &store, ecs::Entity button, const core::Vector2 &low) {
			core::UDim2 at;
			core::UDim2 size;
			(void)store.GetProperty(button, core::Name("Position"), &at, sizeof(at));
			(void)store.GetProperty(button, core::Name("Size"), &size, sizeof(size));
			PlacedTouchControl place;
			place.Centre = core::Vector2{at.X.Offset, at.Y.Offset} + low;
			place.Size = size.X.Offset;
			return place;
		}

		// Puts every button a script did not place in the first place that is free.
		//
		// @return How many found none.
		size_t LayOut(ecs::Store &store, const ActionStack &actions, ecs::Entity gui) {
			std::vector<PlacedTouchControl> taken;
			inputactions::TouchScreen screen;
			if (const auto *input = inputactions::ActionsOf(std::as_const(store))) {
				screen = input->Touch().Screen();
				// Bound before the first tick, which lays them out again.
				if (screen.Size == core::Vector2{}) screen = inputactions::TouchScreenOf(store);
				// Nobody shows this world yet, so any screen does until somebody does.
				if (screen.Size == core::Vector2{}) screen.Size = {800.0f, 400.0f};
				for (const inputactions::TouchControlState &control : input->Touch().Controls())
					if (control.Shown) taken.push_back(control.Place);
			}
			const auto mine = [&](ecs::Entity button) {
				return std::ranges::count(actions.Entries(), button, &BoundAction::Button) != 0;
			};
			// Another language's scripts have a stack of their own.
			store.EachChild(gui, [&](ecs::Entity button) {
				if (!mine(button)) taken.push_back(PlaceOf(store, button, screen.Low));
			});
			// In the order they were bound, whichever hears a key first.
			std::vector<const BoundAction *> buttons;
			for (const BoundAction &action : actions.Entries())
				if (store.Alive(action.Button) && !action.ButtonMoved) buttons.push_back(&action);
			std::ranges::sort(buttons, {}, &BoundAction::ButtonOrder);

			size_t left = 0;
			for (const BoundAction *action : buttons) {
				bool placed = false;
				for (size_t index = 0; index < inputactions::MAXIMUM_CONTEXT_BUTTONS && !placed; index++) {
					const PlacedTouchControl place =
						inputactions::PlaceTouchControl(inputactions::ContextButtonPlace(index), screen);
					if (std::ranges::any_of(taken, [&](const PlacedTouchControl &other) {
							return inputactions::TouchControlsOverlap(place, other);
						}))
						continue;
					placed = true;
					taken.push_back(place);
					const core::Vector2 at = place.Centre - screen.Low;
					const core::UDim2 position{0.0f, at.X, 0.0f, at.Y};
					const core::UDim2 size{0.0f, place.Size, 0.0f, place.Size};
					core::UDim2 before;
					(void)store.GetProperty(action->Button, core::Name("Position"), &before, sizeof(before));
					if (before != position) Write(store, action->Button, "Position", position);
					(void)store.GetProperty(action->Button, core::Name("Size"), &before, sizeof(before));
					if (before != size) Write(store, action->Button, "Size", size);
				}
				if (!placed) left++;
			}
			return left;
		}

		// A button is for a screen that is touched.
		void ShowWhenTouched(ecs::Store &store, ecs::Entity gui) {
			const auto *touches = store.Resource<scene::TouchState>();
			const bool wanted = touches != nullptr && touches->Enabled;
			bool shown = false;
			(void)store.GetProperty(gui, core::Name("Enabled"), &shown, sizeof(shown));
			if (shown != wanted) Write(store, gui, "Enabled", wanted);
		}
	}

	bool AddTouchButton(ecs::Store &store, ActionStack &actions, std::string_view name, bool client) {
		KeepTouchButtons(store, actions);
		BoundAction *action = actions.FindMutable(name);
		const ecs::Entity gui = action == nullptr ? ecs::NULL_ENTITY : Holder(store, true, client);
		if (gui == ecs::NULL_ENTITY) return false;
		const ecs::Entity button = Make(store, "ImageButton", std::string(name) + "Button", gui, client);
		if (button == ecs::NULL_ENTITY) return false;
		float opacity = 1.0f;
		if (const auto *input = inputactions::ActionsOf(std::as_const(store)))
			if (const auto *slot = input->Slot(0)) opacity = slot->Profile.Access.TouchOpacity;
		Write(store, button, "AnchorPoint", core::Vector2{0.5f, 0.5f});
		Write(store, button, "BackgroundColor3", core::Color3{});
		Write(store, button, "BackgroundTransparency", 1.0f - 0.5f * opacity);
		const ecs::Entity corner = Make(store, "UICorner", "UICorner", button, client);
		Write(store, corner, "CornerRadius", core::UDim{0.5f, 0.0f});
		const ecs::Entity title = Make(store, "TextLabel", TITLE, button, client);
		Write(store, title, "Size", core::UDim2{1.0f, 0.0f, 1.0f, 0.0f});
		Write(store, title, "BackgroundTransparency", 1.0f);
		Write(store, title, "TextColor3", core::Color3{1.0f, 1.0f, 1.0f});
		Write(store, title, "TextSize", int32_t{16});
		Write(store, title, "Text", action->Title);

		action->Button = button;
		action->ButtonOrder = actions.NextButton();
		if (LayOut(store, actions, gui) != 0) {
			store.DestroyInstance(button);
			action->Button = ecs::NULL_ENTITY;
			return false;
		}
		ShowWhenTouched(store, gui);
		return true;
	}

	void KeepTouchButtons(ecs::Store &store, ActionStack &actions) {
		for (const ecs::Entity button : actions.TakeOrphans())
			if (store.Alive(button)) store.DestroyInstance(button);
		const bool any = std::ranges::any_of(actions.Entries(), [&store](const BoundAction &action) {
			return action.Button != ecs::NULL_ENTITY && store.Alive(action.Button);
		});
		if (!any) return;
		const ecs::Entity gui = Holder(store, false, false);
		if (gui == ecs::NULL_ENTITY) return;
		(void)LayOut(store, actions, gui);
		ShowWhenTouched(store, gui);
	}

	std::optional<ButtonPress>
	ButtonPressOf(const ecs::Store &store, const ActionStack &actions, const gui::GuiEvent &event) {
		if (event.Kind != gui::EventKind::InputBegan && event.Kind != gui::EventKind::InputEnded)
			return std::nullopt;
		if (event.Passive || event.Instance == ecs::NULL_ENTITY) return std::nullopt;
		for (const BoundAction &action : actions.Entries()) {
			if (action.Button == event.Instance)
				return ButtonPress{&action, GuiReport(event, store.Resource<scene::InputState>())};
		}
		return std::nullopt;
	}

	void SetButtonTitle(ecs::Store &store, BoundAction &action, std::string title) {
		action.Title = std::move(title);
		if (!store.Alive(action.Button)) return;
		const ecs::Entity label = store.FindFirstChild(action.Button, std::string(TITLE));
		if (label != ecs::NULL_ENTITY) Write(store, label, "Text", action.Title);
	}

	void SetButtonImage(ecs::Store &store, BoundAction &action, std::string image) {
		action.Image = std::move(image);
		if (store.Alive(action.Button)) Write(store, action.Button, "Image", core::Name(action.Image));
	}

	void SetButtonPosition(ecs::Store &store, BoundAction &action, const core::UDim2 &position) {
		if (!store.Alive(action.Button)) return;
		action.ButtonMoved = true;
		Write(store, action.Button, "Position", position);
	}
}
