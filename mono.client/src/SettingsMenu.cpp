#include "MenuPanel.hpp"

#include <engine/render/interface/Overlay.hpp>

#include <algorithm>
#include <client/SettingsMenu.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace client {

	namespace {
		// The first of the three upscaling rows.
		constexpr size_t UPSCALER_ROW = 4;

		std::string ToggleRow(std::string_view name, bool enabled) {
			return std::string(name) + ": " + (enabled ? "ON" : "OFF");
		}
	}

	void SettingsMenu::SetLocales(std::vector<std::string> locales, std::string_view system) {
		Locales = std::move(locales);
		System = system;
	}

	std::string SettingsMenu::LanguageRow(const Options &settings) const {
		return "LANGUAGE: " + (settings.Locale.empty() ? "SYSTEM (" + System + ")" : settings.Locale);
	}

	void SettingsMenu::SetUpscalers(std::vector<UpscalerChoice> choices, PixelSize window) {
		Choices = std::move(choices);
		Window = window;
	}

	std::vector<std::string> SettingsMenu::UpscaleRows(const Options &settings) const {
		const engine::scene::UpscaleOptions &upscale = settings.Upscale;
		std::vector<std::string> rows{"UPSCALER: " + std::string(engine::scene::NameOf(upscale.Method))};
		if (upscale.Method == engine::scene::Upscaler::Default) {
			rows.push_back("RENDER SIZE: SET BY THE GAME");
			rows.push_back("UPSCALE TO: SET BY THE GAME");
			return rows;
		}
		rows.push_back(
			"RENDER SIZE: " + RenderSizeText(upscale.Method, upscale.RenderScale, upscale.TargetLines, Window)
		);
		rows.push_back("UPSCALE TO: " + TargetSizeText(upscale.TargetLines, Window));
		return rows;
	}

	std::vector<std::string> SettingsMenu::Notes(const Options &settings, size_t actionCount) const {
		std::vector<std::string> notes;
		if (Selected(actionCount) != UPSCALER_ROW) return notes;
		for (const UpscalerChoice &choice : Choices) {
			if (choice.Refusal.empty()) continue;
			const std::string name(engine::scene::NameOf(choice.Method));
			// One a settings file asked for stays chosen, and another one draws.
			if (choice.Method == settings.Upscale.Method)
				notes.push_back("the next best draws in place of " + name);
			notes.push_back("no " + name + ": " + choice.Refusal);
		}
		return notes;
	}

	void SettingsMenu::Toggle() {
		Open = !Open;
	}

	void SettingsMenu::Move(int direction, size_t actionCount) {
		if (!Open || direction == 0) {
			return;
		}
		const size_t rows = FIXED_ROWS + actionCount;
		Selection %= rows;
		if (direction < 0) {
			Selection = (Selection + rows - 1) % rows;
		} else {
			Selection = (Selection + 1) % rows;
		}
	}

	SettingsMenuActivation
	SettingsMenu::Activate(Options &settings, std::span<const engine::gui::SettingsMenuAction> actions) {
		if (!Open) {
			return {};
		}
		Selection %= FIXED_ROWS + actions.size();

		switch (Selection) {
		case 0:
			settings.EnableEditableMeshes = !settings.EnableEditableMeshes;
			return {SettingsMenuResult::Changed, {}};
		case 1:
			settings.EnableEditableImages = !settings.EnableEditableImages;
			return {SettingsMenuResult::Changed, {}};
		case 2:
			settings.EnableParticles = !settings.EnableParticles;
			return {SettingsMenuResult::Changed, {}};
		case 3:
			settings.EnablePostProcessing = !settings.EnablePostProcessing;
			return {SettingsMenuResult::Changed, {}};
		case UPSCALER_ROW:
			settings.Upscale.Method = NextUpscaler(settings.Upscale.Method, Choices);
			return {SettingsMenuResult::Changed, {}};
		case UPSCALER_ROW + 1:
			// Neither size does anything while the game decides.
			if (settings.Upscale.Method == engine::scene::Upscaler::Default) return {};
			settings.Upscale.RenderScale = NextRenderScale(settings.Upscale);
			return {SettingsMenuResult::Changed, {}};
		case UPSCALER_ROW + 2:
			if (settings.Upscale.Method == engine::scene::Upscaler::Default) return {};
			settings.Upscale.TargetLines = NextUpscaleTarget(settings.Upscale.TargetLines);
			return {SettingsMenuResult::Changed, {}};
		case 7: {
			// The system, then each locale, then the system again. A choice no
			// table has goes back to the system.
			const auto held = std::ranges::find(Locales, settings.Locale);
			const bool last = held == Locales.end() || held + 1 == Locales.end();
			if (settings.Locale.empty())
				settings.Locale = Locales.empty() ? std::string() : Locales.front();
			else
				settings.Locale = last ? std::string() : *(held + 1);
			return {SettingsMenuResult::Changed, {}};
		}
		case 8:
			return {SettingsMenuResult::Controls, {}};
		default:
			break;
		}

		const size_t action = Selection - BUILTIN_ROWS;
		if (action < actions.size()) {
			return {SettingsMenuResult::Action, actions[action].Id};
		}
		if (action == actions.size()) {
			Open = false;
			return {SettingsMenuResult::Closed, {}};
		}
		return {SettingsMenuResult::Quit, {}};
	}

	void DrawSettingsMenu(
		engine::render::OverlayImage &image,
		const Options &settings,
		const SettingsMenu &menu,
		std::span<const engine::gui::SettingsMenuAction> actions
	) {
		if (!menu.IsOpen() || image.IsEmpty()) {
			return;
		}

		std::vector<std::string> rows{
			ToggleRow("EDITABLE MESH UPDATES", settings.EnableEditableMeshes),
			ToggleRow("EDITABLE IMAGE UPDATES", settings.EnableEditableImages),
			ToggleRow("PARTICLES", settings.EnableParticles),
			ToggleRow("POST PROCESSING", settings.EnablePostProcessing),
		};
		for (std::string &row : menu.UpscaleRows(settings))
			rows.push_back(std::move(row));
		rows.push_back(menu.LanguageRow(settings));
		rows.push_back("CONTROLS");
		rows.reserve(SettingsMenu::FIXED_ROWS + actions.size());
		for (const engine::gui::SettingsMenuAction &action : actions) {
			rows.push_back(action.Label);
		}
		rows.push_back("RESUME");
		rows.push_back("QUIT");
		DrawMenuPanel(
			image,
			"SETTINGS",
			rows,
			menu.Selected(actions.size()),
			"UP/DOWN  ENTER  ESC",
			260,
			menu.Notes(settings, actions.size())
		);
	}
}
