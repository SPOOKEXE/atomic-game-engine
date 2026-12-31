// The keys of a page. A browser reloads on F5, searches on F3 and opens its tools on F12, and it does
// so before the client hears of the key: the client runs on a worker, too late to refuse. So no action
// here is on a function key.
//
// Quit has no key. The settings menu has a row for it, and a tab can be closed.

#include "../../ActionBindings.hpp"

namespace client {

	namespace {
		constexpr ActionBinding BINDINGS[] = {
			{Action::ToggleSettings, SDLK_ESCAPE, "Esc"},
			{Action::SettingsUp, SDLK_UP, "Up"},
			{Action::SettingsDown, SDLK_DOWN, "Down"},
			{Action::SettingsActivate, SDLK_RETURN, "Enter"},
			{Action::SettingsClear, SDLK_DELETE, "Delete"},
			{Action::ToggleStatistics, SDLK_J, "J"},
			{Action::ToggleNetwork, SDLK_N, "N"},
			{Action::ToggleFrameGraph, SDLK_O, "O"},
			{Action::ToggleDebugPanel, SDLK_K, "K"},
			{Action::ToggleWireframe, SDLK_M, "M"},
			{Action::TakeScreenshot, SDLK_P, "P"},
			{Action::ToggleScriptInput, SDLK_L, "L"},
			{Action::ScrollProfilerUp, SDLK_PAGEUP, "PgUp"},
			{Action::ScrollProfilerDown, SDLK_PAGEDOWN, "PgDn"},
			{Action::DecreaseProfilerDepth, SDLK_MINUS, "-"},
			{Action::IncreaseProfilerDepth, SDLK_EQUALS, "="},
			// The game's own keys until the frame graph is open.
			{Action::NextProfilerTab, SDLK_RIGHTBRACKET, "]", true},
			{Action::PreviousProfilerTab, SDLK_LEFTBRACKET, "[", true},
			{Action::WriteProfilerSnapshot, SDLK_U, "U", true},
			{Action::WriteProfilerReport, SDLK_I, "I", true},
			{Action::NextProfilerStatistic, SDLK_E, "E", true},
			{Action::PreviousProfilerStatistic, SDLK_Q, "Q", true},
		};
	}

	std::span<const ActionBinding> ActionBindings() {
		return BINDINGS;
	}
}
