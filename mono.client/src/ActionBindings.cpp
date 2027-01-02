#include "ActionBindings.hpp"

namespace client {

	namespace {
		constexpr ActionBinding BINDINGS[] = {
			{Action::Quit, SDLK_F12, "F12"},
			{Action::ToggleSettings, SDLK_ESCAPE, "Esc"},
			{Action::SettingsUp, SDLK_UP, "Up"},
			{Action::SettingsDown, SDLK_DOWN, "Down"},
			{Action::SettingsActivate, SDLK_RETURN, "Enter"},
			{Action::SettingsClear, SDLK_DELETE, "Delete"},
			{Action::ToggleStatistics, SDLK_F3, "F3"},
			{Action::ToggleNetwork, SDLK_F4, "F4"},
			{Action::ToggleFrameGraph, SDLK_F5, "F5"},
			{Action::NextProfilerTab, SDLK_F6, "F6"},
			{Action::PreviousProfilerTab, SDLK_F7, "F7"},
			{Action::ScrollProfilerUp, SDLK_PAGEUP, "PgUp"},
			{Action::ScrollProfilerDown, SDLK_PAGEDOWN, "PgDn"},
			{Action::DecreaseProfilerDepth, SDLK_MINUS, "-"},
			{Action::IncreaseProfilerDepth, SDLK_EQUALS, "="},
			{Action::WriteProfilerSnapshot, SDLK_F8, "F8"},
			{Action::NextProfilerStatistic, SDLK_E, "E", true},
			{Action::PreviousProfilerStatistic, SDLK_Q, "Q", true},
			{Action::WriteProfilerReport, SDLK_F1, "F1", true},
			{Action::ToggleWireframe, SDLK_F10, "F10"},
			{Action::ToggleDebugPanel, SDLK_F9, "F9"},
			{Action::TakeScreenshot, SDLK_F2, "F2"},
			{Action::ToggleScriptInput, SDLK_F11, "F11"},
		};
	}

	std::span<const ActionBinding> ActionBindings() {
		return BINDINGS;
	}
}
