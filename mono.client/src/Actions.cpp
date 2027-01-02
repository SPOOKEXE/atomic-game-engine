#include "ActionBindings.hpp"

#include <client/Actions.hpp>

namespace client {

	namespace {

		// Whether a key writes a character, and so belongs to a text box that is
		// being typed in.
		bool IsCharacter(SDL_Keycode key) {
			return key >= SDLK_SPACE && key <= SDLK_TILDE;
		}
	}

	std::string_view GetActionName(client::Action action) {
		switch (action) {
		case client::Action::Quit:
			return "quit";
		case client::Action::ToggleSettings:
			return "toggle settings";
		case client::Action::SettingsUp:
			return "settings up";
		case client::Action::SettingsDown:
			return "settings down";
		case client::Action::SettingsActivate:
			return "activate setting";
		case client::Action::SettingsClear:
			return "clear setting";
		case client::Action::ToggleStatistics:
			return "toggle statistics";
		case client::Action::ToggleNetwork:
			return "toggle network";
		case client::Action::ToggleFrameGraph:
			return "toggle frame graph";
		case client::Action::PreviousProfilerTab:
			return "previous tab";
		case client::Action::NextProfilerTab:
			return "next tab";
		case client::Action::ScrollProfilerUp:
			return "scroll up";
		case client::Action::ScrollProfilerDown:
			return "scroll down";
		case client::Action::DecreaseProfilerDepth:
			return "shallower graph";
		case client::Action::IncreaseProfilerDepth:
			return "deeper graph";
		case client::Action::WriteProfilerSnapshot:
			return "write profiler snapshot";
		case client::Action::NextProfilerStatistic:
			return "next frame statistic";
		case client::Action::PreviousProfilerStatistic:
			return "previous frame statistic";
		case client::Action::WriteProfilerReport:
			return "write frame report";
		case client::Action::ToggleWireframe:
			return "toggle wireframe";
		case client::Action::ToggleDebugPanel:
			return "toggle debug panel";
		case client::Action::TakeScreenshot:
			return "take screenshot";
		case client::Action::ToggleScriptInput:
			return "toggle script input";
		case client::Action::Count:
			break;
		}
		return "?";
	}

	std::string_view GetActionBinding(client::Action action) {
		for (const auto &binding : ActionBindings()) {
			if (binding.Bound == action) {
				return binding.Display;
			}
		}
		return "";
	}

	void Actions::BeginFrame() {
		for (auto &fired : PhysicalFired)
			fired = false;
		for (auto &fired : SyntheticFired)
			fired = false;
	}

	bool Actions::HandleEvent(const SDL_Event &event) {
		return HandleEventFrom(event, false);
	}

	bool Actions::HandleSyntheticEvent(const SDL_Event &event) {
		return HandleEventFrom(event, true);
	}

	void Actions::SetProfilerKeys(bool enabled) {
		ProfilerKeys = enabled;
	}

	void Actions::SetTyping(bool typing) {
		Typing = typing;
	}

	void Actions::CancelSyntheticInput() {
		for (auto &held : SyntheticHeld)
			held = false;
		for (auto &fired : SyntheticFired)
			fired = false;
	}

	bool Actions::HandleEventFrom(const SDL_Event &event, const bool synthetic) {
		if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
			for (auto &held : PhysicalHeld)
				held = false;
			for (auto &held : SyntheticHeld)
				held = false;
			return false;
		}
		if (event.type == SDL_EVENT_QUIT) {
			(synthetic ? SyntheticFired : PhysicalFired)[static_cast<size_t>(client::Action::Quit)] = true;
			return true;
		}

		const bool down = event.type == SDL_EVENT_KEY_DOWN;
		const bool up = event.type == SDL_EVENT_KEY_UP;
		if (!down && !up) {
			return false;
		}

		for (const auto &binding : ActionBindings()) {
			if (binding.Key != event.key.key) {
				continue;
			}
			// A release still counts, so a key held while the panel closes does
			// not stay held.
			if (binding.ProfilerOnly && !ProfilerKeys && down) {
				return false;
			}
			// A letter somebody types, or one half of a shortcut such as Ctrl+P,
			// asks for nothing here.
			constexpr SDL_Keymod SHORTCUT = SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI;
			if (down && IsCharacter(binding.Key) && (Typing || (event.key.mod & SHORTCUT) != 0)) {
				return false;
			}

			// Autorepeat is the OS deciding a held key is many presses. An action
			// is an intent, and holding F5 is one intent.
			if (down && event.key.repeat) {
				return true;
			}

			const auto index = static_cast<size_t>(binding.Bound);
			(synthetic ? SyntheticHeld : PhysicalHeld)[index] = down;
			if (down) {
				(synthetic ? SyntheticFired : PhysicalFired)[index] = true;
			}
			return true;
		}

		return false;
	}

	bool Actions::Fired(client::Action action) const {
		const auto index = static_cast<size_t>(action);
		return PhysicalFired[index] || SyntheticFired[index];
	}

	bool Actions::Held(client::Action action) const {
		const auto index = static_cast<size_t>(action);
		return PhysicalHeld[index] || SyntheticHeld[index];
	}
}
