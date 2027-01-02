#pragma once

// A program without a game: every kind of row, and a note of what the menu asked of it.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <client/EngineMenu.hpp>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace client::tests {

	struct MenuHost final : EngineMenuHost {
		std::vector<SettingRow> Table;
		std::vector<engine::gui::SettingsMenuAction> Game;
		std::vector<std::string> Asked;
		std::string Refuse;
		size_t Left = 0;

		MenuHost() {
			SettingRow row = Make("quality", "Graphics", "Quality", SettingKind::Choice);
			row.Value = row.Shown = "high";
			row.Shown = "High";
			row.Choices = {{"low", "Low", ""}, {"medium", "Medium", ""}, {"high", "High", ""}};
			row.Note = "Drawn at 2560 x 1440, half of them traced.";
			Table.push_back(row);
			row = Make("upscaler", "Graphics", "Upscaler", SettingKind::Choice);
			row.Changed = true;
			row.Value = "fsr";
			row.Shown = "FSR 3";
			row.Choices = {
				{"none", "None", ""},
				{"dlss", "DLSS", "This card has no DLSS."},
				{"fsr", "FSR 3", ""},
				{"own", "Neural", ""}
			};
			Table.push_back(row);
			row = Make("rays", "Graphics", "Ray tracing", SettingKind::Toggle);
			row.Value = "on";
			row.Shown = "On";
			Table.push_back(row);
			row.Id = "glass";
			row.Label = "Ray traced glass";
			row.Refusal = "This game chose it.";
			Table.push_back(row);
			row = Make("scale", "Graphics", "Render scale", SettingKind::Range);
			row.Value = "0.75";
			row.Shown = "75 %";
			row.Changed = true;
			row.Minimum = 0.5f;
			row.Maximum = 1.0f;
			row.Step = 0.05f;
			Table.push_back(row);
			row = Make("fps-head", "Graphics", "FRAME RATE", SettingKind::Text);
			Table.push_back(row);
			row = Make("fps", "Graphics", "Frame limit", SettingKind::Range);
			row.Value = "144";
			row.Shown = "144 fps";
			row.Minimum = 30.0f;
			row.Maximum = 240.0f;
			row.Step = 1.0f;
			Table.push_back(row);
			row = Make("sync", "Graphics", "Vertical sync", SettingKind::Toggle);
			row.Value = "off";
			row.Shown = "Off";
			row.Note = "Seen after a restart.";
			Table.push_back(row);
			row = Make("volume", "Sound", "Volume", SettingKind::Range);
			row.Value = "50";
			row.Shown = "50";
			row.Maximum = 100.0f;
			row.Step = 5.0f;
			Table.push_back(row);
			row = Make("bind.jump", "Controls", "Jump", SettingKind::Press);
			row.Shown = "Space";
			Table.push_back(row);
			Game.push_back({.Id = engine::core::Name("garage"), .Label = "Garage"});
		}

		static SettingRow
		Make(std::string_view id, std::string_view page, std::string_view label, SettingKind kind) {
			SettingRow row;
			row.Id = id;
			row.Page = page;
			row.Label = label;
			row.Kind = kind;
			return row;
		}

		SettingRow &Row(std::string_view id) {
			for (SettingRow &row : Table)
				if (row.Id == id) return row;
			FAIL("no row " << id);
			return Table.front();
		}

		std::vector<SettingRow> Rows() override {
			return Table;
		}
		bool Set(std::string_view id, std::string_view value, std::string &failure) override {
			Asked.push_back(std::string(id) + "=" + std::string(value));
			if (id == Refuse) {
				failure = "not today";
				return false;
			}
			SettingRow &row = Row(id);
			row.Value = row.Shown = value;
			for (const SettingChoice &choice : row.Choices)
				if (choice.Value == value) row.Shown = choice.Label;
			row.Changed = true;
			return true;
		}
		bool Reset(std::string_view id, std::string &) override {
			Asked.push_back("reset " + std::string(id));
			Row(id).Changed = false;
			return true;
		}
		std::vector<engine::gui::SettingsMenuAction> GameRows() override {
			return Game;
		}
		void PressGameRow(engine::core::Name id) override {
			Asked.push_back("game " + std::string(id.Text()));
		}
		std::string LeaveLabel() const override {
			return "Quit";
		}
		void Leave() override {
			Left++;
		}

		// The last thing it was asked, and nothing when there was none since the last look.
		std::string Last() {
			const std::string last = Asked.empty() ? std::string{} : Asked.back();
			Asked.clear();
			return last;
		}
	};

	// A person in front of the menu.
	struct MenuHand {
		EngineMenu &Menu;
		EngineMenuFrame Frame;
		std::vector<engine::input::PrimaryPointerSample> Samples;
		std::vector<engine::scene::KeyCode> Keys;

		explicit MenuHand(EngineMenu &menu, float width = 1280.0f, float height = 720.0f, float scale = 1.0f)
			: Menu(menu) {
			Frame.Display.Width = width;
			Frame.Display.Height = height;
			Frame.Display.InterfaceScale = scale;
			Frame.PixelWidth = static_cast<uint32_t>(width);
			Frame.PixelHeight = static_cast<uint32_t>(height);
			Frame.Seconds = 1.0;
		}

		// One frame, with what was put into `Samples` and `Keys`.
		bool Step(double seconds = 1.0 / 60.0) {
			Frame.Seconds += seconds;
			Frame.Input.Samples = Samples;
			Frame.Input.KeyPresses = Keys;
			const bool changed = Menu.Update(Frame);
			Samples.clear();
			Keys.clear();
			for (auto &pad : Frame.Input.Controllers.Slots)
				pad.Buttons = pad.PreviousButtons = 0;
			return changed;
		}
		void Settle() {
			for (int frame = 0; frame < 6; ++frame)
				Step();
		}

		void Key(engine::scene::KeyCode key) {
			Keys.push_back(key);
			Step();
			Step();
		}
		void Pad(engine::scene::ControllerButton button) {
			auto &pad = Frame.Input.Controllers.Slots[0];
			pad.Connected = true;
			pad.Buttons = 1u << static_cast<uint8_t>(button);
			Step();
			Step();
		}

		// Where the element at the end of a path of names stands, in window units.
		engine::core::Rect Find(std::initializer_list<std::string_view> path) {
			engine::core::Rect found;
			bool rendered = false;
			REQUIRE(Menu.World() != nullptr);
			(void)Menu.World()->Enter(Menu.WorldId(), [&](engine::ecs::Store &store) {
				using namespace engine;
				ecs::Entity at = store.FindFirstChild(
					scene::ServiceOf(store, ecs::Classes::Find(core::Name("Players"))), "Player"
				);
				at = store.FindFirstChild(at, gui::PLAYER_GUI);
				at = store.FindFirstChild(at, "EngineMenu");
				at = store.FindFirstChild(at, "Panel");
				for (const std::string_view name : path) {
					if (at != ecs::NULL_ENTITY) at = store.FindFirstChild(at, name);
				}
				const auto *resolved = at == ecs::NULL_ENTITY ? nullptr : store.Get<gui::Resolved>(at);
				if (resolved == nullptr || !resolved->Rendered) return;
				rendered = true;
				const float scale = Frame.Display.InterfaceScale;
				found = {
					resolved->AbsolutePosition.X * scale,
					resolved->AbsolutePosition.Y * scale,
					(resolved->AbsolutePosition.X + resolved->AbsoluteSize.X) * scale,
					(resolved->AbsolutePosition.Y + resolved->AbsoluteSize.Y) * scale
				};
			});
			if (!rendered) return {};
			return found;
		}

		void Press(engine::core::Vector2 at, bool down, uint32_t finger = 0, bool motion = false) {
			Samples.push_back({.Position = at, .Down = down, .Motion = motion, .Finger = finger});
			Frame.Input.Pointer.Inside = finger == 0;
			Frame.Input.Pointer.Down = down && finger == 0;
			if (finger == 0) Frame.Input.Pointer.Position = at;
			Step();
		}
		// A click on a spot of an element, as a share of its width.
		void Click(std::initializer_list<std::string_view> path, float across = 0.5f, uint32_t finger = 0) {
			const engine::core::Rect box = Find(path);
			INFO(std::string(path.size() ? *(path.end() - 1) : "panel"));
			REQUIRE(box.Max.X > box.Min.X);
			const engine::core::Vector2 at{
				box.Min.X + (box.Max.X - box.Min.X) * across, (box.Min.Y + box.Max.Y) * 0.5f
			};
			Press(at, false, finger);
			Press(at, true, finger);
			Press(at, false, finger);
			Step();
		}
	};
}
