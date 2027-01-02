#pragma once

// arch-waiver public-header: forward client API. Studio shows the same rows.

// One row of the engine menu as plain copied values, and what the menu asks of the
// program it runs in.
//
// The menu's scripts get rows and give back an id and a value. They hold no handle to the
// game's world, and the host checks each value again.
//
// @tier L13 · client

#include <engine/core/Name.hpp>
#include <engine/gui/SettingsMenu.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace client {

	// How a row is changed.
	//
	// @since v0.29
	enum class SettingKind : uint8_t {
		// One of `SettingRow::Choices`.
		Choice,
		// A number from `Minimum` to `Maximum` in steps of `Step`.
		Range,
		// `on` or `off`.
		Toggle,
		// Something to press, with no value.
		Press,
		// A line of text, such as the head of a group.
		Text,
	};

	// One choice of a row.
	//
	// @since v0.29
	struct SettingChoice {
		// What `EngineMenuHost::Set` takes.
		std::string Value;
		// What a person reads.
		std::string Label;
		// Why this machine or this game cannot have it, or empty when it can.
		std::string Refusal;

		bool operator==(const SettingChoice &) const = default;
	};

	// One row as a person sees it.
	//
	// @since v0.29
	struct SettingRow {
		// Names the row in the file, on a press and in the log. It never changes.
		std::string Id;
		// The page it stands on: `Graphics`, `Display`, `Sound`, `Controls` or `Game`.
		std::string Page;
		std::string Label;
		SettingKind Kind = SettingKind::Choice;
		// The value as `Set` takes it.
		std::string Value;
		// The value as a person reads it.
		std::string Shown;
		// What the row says under it: what is really drawn, or when a change is seen.
		std::string Note;
		// Why the whole row is grey, or empty.
		std::string Refusal;
		// Whether `Reset` would change anything.
		bool Changed = false;
		float Minimum = 0.0f;
		float Maximum = 0.0f;
		float Step = 0.0f;
		std::vector<SettingChoice> Choices;

		bool operator==(const SettingRow &) const = default;
	};

	// What the engine menu asks of its program. Every call comes on the frame's own thread, out of
	// `EngineMenu::Update`, with no world entered.
	//
	// @since v0.29
	class EngineMenuHost {
	  public:
		virtual ~EngineMenuHost() = default;

		// Every row but the game's own, page by page in the order shown. Asked while the menu is
		// open, each frame.
		virtual std::vector<SettingRow> Rows() = 0;

		// Changes one row, or presses a `Press` row with an empty value.
		//
		// @param failure Filled on a refusal, for the log and the row.
		// @return `false` when the value is refused, and then nothing changed.
		virtual bool Set(std::string_view id, std::string_view value, std::string &failure) = 0;

		// Puts one row back to its start value.
		virtual bool Reset(std::string_view id, std::string &failure) = 0;

		// The rows the running game added with `SettingsService:SetMenuAction`, and a press on one.
		//@{
		virtual std::vector<engine::gui::SettingsMenuAction> GameRows() = 0;
		virtual void PressGameRow(engine::core::Name id) = 0;
		//@}

		// What the last row says (`Quit`, or `Stop` in Studio), and what it does.
		//@{
		virtual std::string LeaveLabel() const = 0;
		virtual void Leave() = 0;
		//@}
	};
}
