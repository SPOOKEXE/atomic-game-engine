#pragma once

// arch-waiver public-header: forward client API. The settings panel remains a
// complete reusable presentation contract for client-tier consumers.

// The shipped client's keyboard-driven ESC settings menu.
// @tier L13 · client

#include <engine/core/Name.hpp>
#include <engine/gui/SettingsMenu.hpp>

#include <client/Options.hpp>
#include <client/UpscaleChoices.hpp>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
	class OverlayImage;
}

namespace client {

	// What activating the selected settings-menu row asked the client to do.
	enum class SettingsMenuResult {
		None,
		Changed,
		// Show the controls page. See `ControlsMenu`.
		Controls,
		Action,
		Closed,
		Quit,
	};

	// The result and optional script action produced by one activation.
	struct SettingsMenuActivation {
		// The built-in operation selected by the row.
		SettingsMenuResult Result = SettingsMenuResult::None;

		// The script action identifier when `Result` is `Action`.
		engine::core::Name Action;
	};

	// Keyboard navigation state for the shipped client's ESC settings menu.
	class SettingsMenu {
	  public:
		// The number of built-in rows before the script-authored ones: the
		// presentation toggles, the upscaling, the language and the controls page.
		static constexpr size_t BUILTIN_ROWS = 9;

		// The number of fixed rows, including close and quit.
		static constexpr size_t FIXED_ROWS = 11;

		// Gives the language row what it cycles through.
		//
		// @param locales The locales the shown world has text in.
		// @param system  The locale an empty `Options::Locale` follows.
		void SetLocales(std::vector<std::string> locales, std::string_view system);

		// What the language row reads.
		std::string LanguageRow(const Options &settings) const;

		// Gives the upscaling rows what they cycle through.
		//
		// @param choices Every upscaler, with why this machine cannot run it.
		// @param window  The pixels the picture is shown in.
		void SetUpscalers(std::vector<UpscalerChoice> choices, PixelSize window);

		// What the three upscaling rows read: the upscaler, the size drawn and the size built up to.
		std::vector<std::string> UpscaleRows(const Options &settings) const;

		// What to say under the rows about the selected one: why an upscaler is not offered.
		std::vector<std::string> Notes(const Options &settings, size_t actionCount = 0) const;

		// Opens a closed menu or closes an open one.
		void Toggle();

		// Moves the selected row with wraparound.
		void Move(int direction, size_t actionCount = 0);

		// Activates the selected built-in or script-authored row.
		SettingsMenuActivation
		Activate(Options &settings, std::span<const engine::gui::SettingsMenuAction> actions = {});

		// Reports whether the menu currently owns keyboard navigation.
		bool IsOpen() const {
			return Open;
		}

		// Returns the selected row after accounting for script-authored actions.
		size_t Selected(size_t actionCount = 0) const {
			return Selection % (FIXED_ROWS + actionCount);
		}

	  private:
		bool Open = false;
		size_t Selection = 0;
		std::vector<UpscalerChoice> Choices;
		PixelSize Window;
		std::vector<std::string> Locales;
		std::string System;
	};

	// Draws the menu into the renderer-independent host overlay.
	void DrawSettingsMenu(
		engine::render::OverlayImage &image,
		const Options &settings,
		const SettingsMenu &menu,
		std::span<const engine::gui::SettingsMenuAction> actions = {}
	);
}
