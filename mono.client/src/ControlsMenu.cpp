#include "MenuPanel.hpp"

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/render/interface/Overlay.hpp>

#include <algorithm>
#include <array>
#include <client/ControlsMenu.hpp>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>

namespace client {

	namespace {
		using engine::inputactions::Accessibility;
		using engine::inputactions::ActionDefinition;
		using engine::inputactions::BindingDefinition;
		using engine::inputactions::BindingShape;
		using engine::inputactions::ConflictPolicy;
		using engine::inputactions::DeviceKind;
		using engine::inputactions::InputActions;
		using engine::inputactions::InputProfile;
		using engine::inputactions::MapDefinition;
		using engine::inputactions::RebindPhase;
		using engine::inputactions::SlotState;
		using Purpose = ControlsRow::Purpose;

		// A setting a person steps through. A yes or no has no steps.
		struct Setting {
			std::string_view Label;
			bool Accessibility::*Flag = nullptr;
			float Accessibility::*Number = nullptr;
			std::span<const float> Steps{};
			// Whether the number is a time. The others are parts of the game's own.
			bool Seconds = false;
		};
		constexpr std::array<float, 6> DEADZONES{-1.0f, 0.05f, 0.1f, 0.2f, 0.3f, 0.4f};
		constexpr std::array<float, 7> SENSITIVITIES{0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f};
		constexpr std::array<float, 5> STRETCHES{0.5f, 1.0f, 1.5f, 2.0f, 4.0f};
		constexpr std::array<float, 6> CHORD_TIMES{0.0f, 0.1f, 0.2f, 0.3f, 0.5f, 1.0f};
		constexpr std::array<float, 5> STRENGTHS{0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
		constexpr std::array<Setting, 11> SETTINGS{{
			{"SWAP STICKS", &Accessibility::SwapSticks},
			{"INVERT STICK UP/DOWN", &Accessibility::InvertStickY},
			{"INVERT MOUSE UP/DOWN", &Accessibility::InvertMouseY},
			{"STICK DEAD ZONE", nullptr, &Accessibility::StickDeadzone, DEADZONES},
			{"STICK SENSITIVITY", nullptr, &Accessibility::StickSensitivity, SENSITIVITIES},
			{"MOUSE SENSITIVITY", nullptr, &Accessibility::MouseSensitivity, SENSITIVITIES},
			{"HOLD AND TAP TIME", nullptr, &Accessibility::HoldScale, STRETCHES},
			{"REPEAT TIME", nullptr, &Accessibility::RepeatScale, STRETCHES},
			{"TAP A MODIFIER TO HOLD IT", &Accessibility::StickyModifiers},
			{"MODIFIER COUNTS AFTER RELEASE", nullptr, &Accessibility::ChordSeconds, CHORD_TIMES, true},
			{"RUMBLE", nullptr, &Accessibility::RumbleStrength, STRENGTHS},
		}};

		std::string Upper(std::string_view text) {
			std::string out(text);
			std::ranges::transform(out, out.begin(), [](char letter) {
				return letter >= 'a' && letter <= 'z' ? static_cast<char>(letter - 'a' + 'A') : letter;
			});
			return out;
		}

		std::string Shown(const Accessibility &access, const Setting &setting) {
			if (setting.Flag != nullptr) return access.*setting.Flag ? "ON" : "OFF";
			const float value = access.*setting.Number;
			if (value < 0.0f) return "GAME DEFAULT";
			if (value == 0.0f && setting.Steps.front() == 0.0f) return "OFF";
			char text[24];
			if (setting.Seconds)
				(void)std::snprintf(text, sizeof(text), "%.1f S", static_cast<double>(value));
			else
				(void)std::snprintf(text, sizeof(text), "%.0f%%", static_cast<double>(value) * 100.0);
			return text;
		}

		std::string ControlText(const std::vector<std::string> &paths, size_t index) {
			if (index >= paths.size() || paths[index].empty()) return "NONE";
			return Upper(engine::inputactions::DisplayOf(engine::inputactions::FindControl(paths[index])));
		}

		// Whether one control goes both ways from rest, as a stick's axis or a wheel does.
		bool GoesBothWays(const std::string &path) {
			const auto *row = engine::inputactions::DescriptionOf(engine::inputactions::FindControl(path));
			return row != nullptr && row->Kind == engine::inputactions::ValueKind::Scalar &&
				   row->Device != DeviceKind::Touch && !row->Path.starts_with("gamepad/trigger/");
		}

		// The part that alone drives this part and the one it is opposed to, or none.
		std::optional<size_t> SharedPart(const BindingDefinition &binding, size_t part) {
			// A composite lists its parts in opposed pairs.
			const size_t other = part ^ 1;
			if (binding.Shape != BindingShape::Axis && binding.Shape != BindingShape::Composite2D &&
				binding.Shape != BindingShape::Composite3D)
				return std::nullopt;
			if (std::max(part, other) >= binding.Controls.size()) return std::nullopt;
			const size_t used = binding.Controls[part].empty() ? other : part;
			if (!binding.Controls[used ^ 1].empty() || !GoesBothWays(binding.Controls[used]))
				return std::nullopt;
			return used;
		}

		std::string ModifierText(const BindingDefinition &binding) {
			std::string text;
			for (const std::string &path : binding.Modifiers)
				text +=
					Upper(engine::inputactions::DisplayOf(engine::inputactions::FindControl(path))) + " + ";
			return text;
		}

		void AddBindings(
			std::vector<ControlsRow> &rows,
			const ActionDefinition &action,
			const ActionDefinition &bound,
			const InputProfile &profile
		) {
			for (size_t at = 0; at < action.Bindings.size() && at < bound.Bindings.size(); at++) {
				const BindingDefinition &binding = bound.Bindings[at];
				// A screen's own buttons are not pressed on a device, and an action read
				// by another has no control.
				if (binding.Shape == BindingShape::Action || binding.Scheme == "Touch" ||
					binding.Scheme == "Virtual")
					continue;
				const std::string name = Upper(action.DisplayName.empty() ? action.Name : action.DisplayName);
				const auto parts = engine::inputactions::PartNamesOf(binding.Shape);
				for (size_t part = 0; part < action.Bindings[at].Controls.size(); part++) {
					// One axis is one row, at the place of the pair's first part.
					const std::optional<size_t> shared = SharedPart(binding, part);
					if (shared && part % 2 != 0) continue;
					const size_t shown = shared.value_or(part);
					std::string text = name;
					if (binding.Shape == BindingShape::Sequence)
						text += " STEP " + std::to_string(part + 1);
					else if (parts.size() > 1)
						text += " " + Upper(parts[part]);
					if (shared) text += "/" + Upper(parts[part + 1]);
					text += ": " + ModifierText(binding) + ControlText(binding.Controls, shown);
					if (profile.Find(action.Name, binding.Id) != nullptr) text += " *";
					rows.push_back(
						{Purpose::Rebind,
						 std::move(text),
						 action.Name,
						 binding.Id,
						 static_cast<uint8_t>(shown)}
					);
				}
			}
		}

		void Change(InputActions &actions, uint8_t slot, const Accessibility &access) {
			InputProfile profile = actions.Slot(slot)->Profile;
			profile.Access = access;
			(void)actions.SetProfile(slot, std::move(profile));
		}

		void Step(Accessibility &access, const Setting &setting) {
			if (setting.Flag != nullptr) {
				access.*setting.Flag = !(access.*setting.Flag);
				return;
			}
			float &value = access.*setting.Number;
			// A profile written by hand may be between two steps.
			const auto next =
				std::ranges::find_if(setting.Steps, [&](float step) { return step > value + 0.001f; });
			value = next == setting.Steps.end() ? setting.Steps.front() : *next;
		}
	}

	std::vector<ControlsRow> ControlsRows(InputActions &actions, uint8_t slot) {
		std::vector<ControlsRow> rows;
		const SlotState *player = actions.Slot(slot);
		if (player == nullptr) return {{Purpose::Back, "BACK", {}, {}, 0}};

		if (player->Rebind.Phase == RebindPhase::Conflicted) {
			const auto answer = [&rows](std::string text, ConflictPolicy policy) {
				rows.push_back({Purpose::Resolve, std::move(text), {}, {}, static_cast<uint8_t>(policy)});
			};
			answer("TAKE IT FROM THE OTHER", ConflictPolicy::Replace);
			answer("SWAP THE TWO", ConflictPolicy::Swap);
			answer("USE IT FOR BOTH", ConflictPolicy::KeepBoth);
			answer("CHANGE NOTHING", ConflictPolicy::Cancel);
			return rows;
		}

		size_t players = 0;
		for (uint8_t index = 0; index < engine::inputactions::MAXIMUM_SLOTS; index++)
			players += actions.Slot(index) != nullptr;
		if (players > 1) rows.push_back({Purpose::Player, "PLAYER: " + std::to_string(slot + 1), {}, {}, 0});

		// The game's own order of bindings, as the person has them now.
		const MapDefinition &map = actions.Map();
		const MapDefinition &bound = actions.MapOf(slot);
		std::vector<const ActionDefinition *> listed;
		for (const ActionDefinition &action : map.Actions) {
			if (action.Rebindable) listed.push_back(&action);
		}
		std::ranges::stable_sort(listed, {}, [](const ActionDefinition *action) -> std::string_view {
			return action->Category;
		});
		for (const ActionDefinition *action : listed) {
			if (const ActionDefinition *now = bound.FindAction(action->Name); now != nullptr)
				AddBindings(rows, *action, *now, player->Profile);
		}

		const Accessibility &access = player->Profile.Access;
		for (const ActionDefinition &action : map.Actions) {
			if (!action.Toggleable) continue;
			const bool toggles = std::ranges::count(access.Toggles, action.Name) != 0;
			rows.push_back(
				{Purpose::Toggle,
				 "PRESS " + Upper(action.DisplayName.empty() ? action.Name : action.DisplayName) + " TO " +
					 (toggles ? "TURN IT ON AND OFF" : "HOLD IT"),
				 action.Name,
				 {},
				 0}
			);
		}
		for (size_t index = 0; index < SETTINGS.size(); index++) {
			rows.push_back(
				{Purpose::Setting,
				 std::string(SETTINGS[index].Label) + ": " + Shown(access, SETTINGS[index]),
				 {},
				 {},
				 static_cast<uint8_t>(index)}
			);
		}
		rows.push_back({Purpose::ResetAll, "RESET ALL", {}, {}, 0});
		rows.push_back({Purpose::Back, "BACK", {}, {}, 0});
		return rows;
	}

	void ControlsMenu::Read(InputActions &actions) {
		if (actions.Slot(Slot) == nullptr) Slot = 0;
		Held = ControlsRows(actions, Slot);
		Selection = std::min(Selection, Held.size() - 1);
	}

	void ControlsMenu::Move(int direction) {
		if (!Shown || Listening() || Held.empty() || direction == 0) return;
		Selection = (Selection + (direction < 0 ? Held.size() - 1 : 1)) % Held.size();
		Said.clear();
	}

	void ControlsMenu::Activate(InputActions &actions) {
		if (!Shown || Listening()) return;
		Read(actions);
		const ControlsRow row = Held[Selection];
		Accessibility access = actions.Slot(Slot)->Profile.Access;
		Said.clear();
		switch (row.Does) {
		case Purpose::Rebind:
			// Not yet: the key that chose the row is still down, and would answer.
			Wanted = row;
			Asked = true;
			break;
		case Purpose::Toggle:
			if (std::erase(access.Toggles, row.Action) == 0) access.Toggles.push_back(row.Action);
			Change(actions, Slot, access);
			break;
		case Purpose::Setting:
			Step(access, SETTINGS[row.Index]);
			Change(actions, Slot, access);
			break;
		case Purpose::Resolve:
			(void)actions.ResolveRebind(Slot, static_cast<ConflictPolicy>(row.Index));
			Selection = 0;
			for (Read(actions); Selection + 1 < Held.size(); Selection++) {
				if (Held[Selection].Action == Wanted.Action && Held[Selection].Binding == Wanted.Binding &&
					Held[Selection].Index == Wanted.Index)
					break;
			}
			break;
		case Purpose::Player:
			do {
				Slot = static_cast<uint8_t>((Slot + 1) % engine::inputactions::MAXIMUM_SLOTS);
			} while (actions.Slot(Slot) == nullptr);
			break;
		case Purpose::ResetAll:
			(void)actions.SetProfile(Slot, {});
			Said = "EVERYTHING IS THE GAME DEFAULT AGAIN";
			break;
		case Purpose::Back:
			Shown = false;
			break;
		}
		Read(actions);
	}

	void ControlsMenu::Reset(InputActions &actions) {
		if (!Shown || Listening()) return;
		Read(actions);
		const ControlsRow row = Held[Selection];
		InputProfile profile = actions.Slot(Slot)->Profile;
		if (row.Does == Purpose::Rebind) {
			(void)profile.Reset(row.Action, row.Binding);
		} else if (row.Does == Purpose::Toggle) {
			std::erase(profile.Access.Toggles, row.Action);
		} else if (row.Does == Purpose::Setting) {
			const Accessibility plain;
			const Setting &setting = SETTINGS[row.Index];
			if (setting.Flag != nullptr)
				profile.Access.*setting.Flag = plain.*setting.Flag;
			else
				profile.Access.*setting.Number = plain.*setting.Number;
		} else {
			return;
		}
		(void)actions.SetProfile(Slot, std::move(profile));
		Read(actions);
	}

	void ControlsMenu::Leave(InputActions &actions) {
		if (!Shown || Listening()) return;
		Said.clear();
		if (!actions.ResolveRebind(Slot, ConflictPolicy::Cancel)) Shown = false;
		Read(actions);
	}

	void ControlsMenu::Follow(InputActions &actions, bool quiet) {
		if (!Shown) return;
		if (Asked && quiet) {
			Asked = false;
			InputActions::RebindOptions options;
			options.Part = Wanted.Index;
			std::string reason;
			Capturing = actions.BeginRebind(Slot, Wanted.Action, Wanted.Binding, options, reason);
			if (!Capturing) Said = Upper(reason);
		}
		if (Capturing) {
			const auto &session = actions.Slot(Slot)->Rebind;
			Capturing = session.Phase == RebindPhase::Capturing;
			if (!Capturing) Said.clear();
			if (session.Phase == RebindPhase::Conflicted) {
				Selection = 0;
				const auto &conflict = session.Conflicts.front();
				Said = ControlText({session.Captured}, 0) + " IS ALREADY " + Upper(conflict.OtherAction);
			} else if (session.Phase == RebindPhase::TimedOut) {
				Said = "NOTHING WAS PRESSED";
			}
		}
		Read(actions);
		if (Listening()) Said = "PRESS A CONTROL FOR " + Upper(Wanted.Action) + ", OR ESC";
	}

	void DrawControlsMenu(engine::render::OverlayImage &image, const ControlsMenu &menu) {
		if (!menu.IsOpen()) return;
		std::vector<std::string> rows;
		rows.reserve(menu.Rows().size());
		for (const ControlsRow &row : menu.Rows())
			rows.push_back(row.Text);
		const std::string footer(
			menu.Message().empty() ? std::string_view("UP/DOWN  ENTER  DELETE: GAME DEFAULT  ESC")
								   : menu.Message()
		);
		DrawMenuPanel(image, "CONTROLS", rows, menu.Selected(), footer, 420);
	}
}
