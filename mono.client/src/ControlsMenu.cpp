#include "MenuPanel.hpp"

#include <engine/gui/Folding.hpp>
#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/inputactions/Names.hpp>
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
		using engine::inputactions::CalibrationSession;
		using engine::inputactions::ConflictPolicy;
		using engine::inputactions::DeviceKind;
		using engine::inputactions::DeviceRecord;
		using engine::inputactions::InputActions;
		using engine::inputactions::InputNames;
		using engine::inputactions::InputProfile;
		using engine::inputactions::MapDefinition;
		using engine::inputactions::PadProfile;
		using engine::inputactions::PadSettings;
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
			// The same one kept for a model of pad, for those a pad can have.
			//@{
			std::optional<bool> PadSettings::*PadFlag = nullptr;
			std::optional<float> PadSettings::*PadNumber = nullptr;
			//@}

			bool IsForPads() const {
				return PadFlag != nullptr || PadNumber != nullptr;
			}
			bool IsKept(const PadSettings &settings) const {
				return PadFlag != nullptr ? (settings.*PadFlag).has_value()
										  : PadNumber != nullptr && (settings.*PadNumber).has_value();
			}
		};
		constexpr std::array<float, 6> DEADZONES{-1.0f, 0.05f, 0.1f, 0.2f, 0.3f, 0.4f};
		constexpr std::array<float, 7> SENSITIVITIES{0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f};
		constexpr std::array<float, 5> STRETCHES{0.5f, 1.0f, 1.5f, 2.0f, 4.0f};
		constexpr std::array<float, 6> CHORD_TIMES{0.0f, 0.1f, 0.2f, 0.3f, 0.5f, 1.0f};
		constexpr std::array<float, 5> STRENGTHS{0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
		constexpr std::array<float, 5> TOUCH_SIZES{0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
		constexpr std::array<float, 4> OPACITIES{0.25f, 0.5f, 0.75f, 1.0f};
		constexpr std::array<Setting, 14> SETTINGS{{
			{"SWAP STICKS", &Accessibility::SwapSticks, nullptr, {}, false, &PadSettings::SwapSticks},
			{"INVERT STICK UP/DOWN",
			 &Accessibility::InvertStickY,
			 nullptr,
			 {},
			 false,
			 &PadSettings::InvertStickY},
			{"INVERT MOUSE UP/DOWN", &Accessibility::InvertMouseY},
			{"STICK DEAD ZONE",
			 nullptr,
			 &Accessibility::StickDeadzone,
			 DEADZONES,
			 false,
			 nullptr,
			 &PadSettings::StickDeadzone},
			{"STICK SENSITIVITY",
			 nullptr,
			 &Accessibility::StickSensitivity,
			 SENSITIVITIES,
			 false,
			 nullptr,
			 &PadSettings::StickSensitivity},
			{"MOUSE SENSITIVITY", nullptr, &Accessibility::MouseSensitivity, SENSITIVITIES},
			{"HOLD AND TAP TIME", nullptr, &Accessibility::HoldScale, STRETCHES},
			{"REPEAT TIME", nullptr, &Accessibility::RepeatScale, STRETCHES},
			{"TAP A MODIFIER TO HOLD IT", &Accessibility::StickyModifiers},
			{"MODIFIER COUNTS AFTER RELEASE", nullptr, &Accessibility::ChordSeconds, CHORD_TIMES, true},
			{"RUMBLE",
			 nullptr,
			 &Accessibility::RumbleStrength,
			 STRENGTHS,
			 false,
			 nullptr,
			 &PadSettings::RumbleStrength},
			{"TOUCH CONTROL SIZE", nullptr, &Accessibility::TouchScale, TOUCH_SIZES},
			{"TOUCH CONTROL OPACITY", nullptr, &Accessibility::TouchOpacity, OPACITIES},
			{"TOUCH CONTROLS ON THE OTHER SIDE", &Accessibility::TouchMirrored},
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

		// A name as the page's face can show it: in the player's language when that can be
		// written in ASCII, and as the game wrote it otherwise.
		std::string Legible(const std::string &translated, const std::string &written) {
			return Upper(engine::gui::FoldToAscii(translated).value_or(written));
		}

		std::string ActionText(const ActionDefinition &action, const InputNames *names) {
			const std::string &written = action.DisplayName.empty() ? action.Name : action.DisplayName;
			return Legible(names != nullptr ? names->Action(action) : written, written);
		}

		std::string ActionText(const MapDefinition &map, const std::string &name, const InputNames *names) {
			const ActionDefinition *action = map.FindAction(name);
			return action != nullptr ? ActionText(*action, names) : Upper(name);
		}

		std::string ControlText(const std::string &path, const InputNames *names) {
			if (path.empty()) return "NONE";
			const auto control = engine::inputactions::FindControl(path);
			const std::string written = engine::inputactions::DisplayOf(control);
			return Legible(names != nullptr ? names->Control(control) : written, written);
		}

		// Whether one control goes both ways from rest, as a stick's axis or a wheel does.
		bool GoesBothWays(const std::string &path) {
			const auto *row = engine::inputactions::DescriptionOf(engine::inputactions::FindControl(path));
			return row != nullptr && row->Kind == engine::inputactions::ValueKind::Scalar &&
				   row->Device != DeviceKind::Touch && row->Device != DeviceKind::Pen &&
				   !row->Path.starts_with("gamepad/trigger/");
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

		std::string ModifierText(const BindingDefinition &binding, const InputNames *names) {
			std::string text;
			for (const std::string &path : binding.Modifiers)
				text += ControlText(path, names) + " + ";
			return text;
		}

		void AddBindings(
			std::vector<ControlsRow> &rows,
			const ActionDefinition &action,
			const ActionDefinition &bound,
			const InputProfile &profile,
			const std::string &model,
			const InputNames *names
		) {
			for (size_t at = 0; at < action.Bindings.size() && at < bound.Bindings.size(); at++) {
				const BindingDefinition &binding = bound.Bindings[at];
				// A screen's own buttons are not pressed on a device, and an action read
				// by another has no control.
				if (binding.Shape == BindingShape::Action || binding.Scheme == "Touch" ||
					binding.Scheme == "Virtual")
					continue;
				if (!model.empty() && !binding.Scheme.empty() && binding.Scheme != "Gamepad") continue;
				const std::string name = ActionText(action, names);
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
					text += ": " + ModifierText(binding, names) +
							(shown < binding.Controls.size() ? ControlText(binding.Controls[shown], names)
															 : "NONE");
					if (profile.Find(action.Name, binding.Id, model) != nullptr) text += " *";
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

		// A model of pad a person can keep something for.
		struct PadModel {
			std::string Model;
			std::string Name;
			// One that is plugged in, or null.
			const DeviceRecord *Device = nullptr;
		};

		// The ones the player has here, then the ones their profile knows.
		std::vector<PadModel> PadModels(const InputActions &actions, uint8_t slot) {
			std::vector<PadModel> models;
			const auto add = [&models](std::string model, const std::string &name, const DeviceRecord *pad) {
				if (model.empty() || std::ranges::count(models, model, &PadModel::Model) != 0) return;
				models.push_back({model, name.empty() ? model : name, pad});
			};
			for (const DeviceRecord &device : actions.Devices().All())
				if (device.Connected && device.Slot == slot)
					add(ModelOf(device), device.DisplayName, &device);
			for (const PadProfile &pad : actions.Slot(slot)->Profile.Pads)
				add(pad.Model, pad.Name, nullptr);
			return models;
		}

		// The row of the model a page is about. One without a name is every device.
		PadModel ModelRow(const InputActions &actions, uint8_t slot, const std::string &model) {
			const std::vector<PadModel> models = PadModels(actions, slot);
			const auto found = std::ranges::find(models, model, &PadModel::Model);
			return found == models.end() ? PadModel{} : *found;
		}

		// The calibration that runs for a player, or null.
		const CalibrationSession *CalibrationOf(const InputActions &actions, uint8_t slot) {
			const CalibrationSession *session = actions.Calibrating();
			if (session == nullptr) return nullptr;
			const DeviceRecord *pad = actions.Devices().Find(session->Device());
			return pad != nullptr && pad->Slot == slot ? session : nullptr;
		}

		void ForgetCalibration(InputActions &actions, const std::string &model) {
			auto calibrations = actions.Calibrations();
			std::erase_if(calibrations, [&model](const auto &row) { return row.Model == model; });
			actions.SetCalibrations(std::move(calibrations));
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

		// Moves a setting to its next step, or back to where it was before anybody changed
		// it, for every device or for one model of pad.
		void ChangeSetting(
			InputActions &actions, uint8_t slot, const PadModel &pad, const Setting &setting, bool reset
		) {
			InputProfile profile = actions.Slot(slot)->Profile;
			Accessibility access = reset ? Accessibility{} : profile.For(pad.Model).Access;
			if (!reset) Step(access, setting);
			if (pad.Model.empty()) {
				if (setting.Flag != nullptr)
					profile.Access.*setting.Flag = access.*setting.Flag;
				else
					profile.Access.*setting.Number = access.*setting.Number;
			} else if (PadProfile *row = profile.EditPad(pad.Model, pad.Name); row != nullptr) {
				std::optional<bool> flag;
				std::optional<float> number;
				if (!reset && setting.Flag != nullptr) flag = access.*setting.Flag;
				if (!reset && setting.Number != nullptr) number = access.*setting.Number;
				if (setting.PadFlag != nullptr) row->Settings.*setting.PadFlag = flag;
				if (setting.PadNumber != nullptr) row->Settings.*setting.PadNumber = number;
				profile.Tidy();
			}
			(void)actions.SetProfile(slot, std::move(profile));
		}
	}

	std::vector<ControlsRow>
	ControlsRows(InputActions &actions, uint8_t slot, const std::string &model, const InputNames *names) {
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

		if (const CalibrationSession *session = CalibrationOf(actions, slot); session != nullptr) {
			if (session->Stage() == CalibrationSession::Phase::Moving)
				rows.push_back({Purpose::KeepCalibration, "KEEP WHAT WAS FOUND", {}, {}, 0});
			rows.push_back({Purpose::StopCalibration, "CHANGE NOTHING", {}, {}, 0});
			return rows;
		}

		size_t players = 0;
		for (uint8_t index = 0; index < engine::inputactions::MAXIMUM_SLOTS; index++)
			players += actions.Slot(index) != nullptr;
		if (players > 1) rows.push_back({Purpose::Player, "PLAYER: " + std::to_string(slot + 1), {}, {}, 0});

		const std::vector<PadModel> pads = PadModels(actions, slot);
		const auto pad = std::ranges::find(pads, model, &PadModel::Model);
		if (!pads.empty())
			rows.push_back(
				{Purpose::Pad,
				 pad == pads.end() ? std::string("CHANGES COUNT FOR: EVERY DEVICE")
								   : "CHANGES COUNT ONLY FOR: " + Upper(pad->Name),
				 {},
				 {},
				 0}
			);

		// The game's own order of bindings, as the person has them now.
		const MapDefinition &map = actions.Map();
		// The map as it is played is kept, and is this one unless the pad in use has rows
		// of its own.
		const bool played = model.empty() && player->Profile.PadOf(player->Model) == nullptr;
		const MapDefinition other = played ? MapDefinition{} : actions.MapFor(slot, model);
		const MapDefinition &bound = played ? actions.MapOf(slot) : other;
		std::vector<const ActionDefinition *> listed;
		for (const ActionDefinition &action : map.Actions) {
			if (action.Rebindable) listed.push_back(&action);
		}
		std::ranges::stable_sort(listed, {}, [](const ActionDefinition *action) -> std::string_view {
			return action->Category;
		});
		for (const ActionDefinition *action : listed) {
			if (const ActionDefinition *now = bound.FindAction(action->Name); now != nullptr)
				AddBindings(rows, *action, *now, player->Profile, model, names);
		}

		const Accessibility access = player->Profile.For(model).Access;
		for (const ActionDefinition &action : map.Actions) {
			if (!action.Toggleable || !model.empty()) continue;
			const bool toggles = std::ranges::count(access.Toggles, action.Name) != 0;
			rows.push_back(
				{Purpose::Toggle,
				 "PRESS " + ActionText(action, names) + " TO " + (toggles ? "TURN IT ON AND OFF" : "HOLD IT"),
				 action.Name,
				 {},
				 0}
			);
		}
		const PadProfile *own = player->Profile.PadOf(model);
		for (size_t index = 0; index < SETTINGS.size(); index++) {
			const Setting &setting = SETTINGS[index];
			if (!model.empty() && !setting.IsForPads()) continue;
			std::string text = std::string(setting.Label) + ": " + Shown(access, setting);
			if (own != nullptr && setting.IsKept(own->Settings)) text += " *";
			rows.push_back({Purpose::Setting, std::move(text), {}, {}, static_cast<uint8_t>(index)});
		}
		if (pad != pads.end() && pad->Device != nullptr) {
			const bool known = std::ranges::count(
								   actions.Calibrations(), model, &engine::inputactions::PadCalibration::Model
							   ) != 0;
			rows.push_back(
				{Purpose::Calibrate, std::string("CALIBRATE THIS PAD") + (known ? " *" : ""), {}, {}, 0}
			);
		}
		rows.push_back({Purpose::ResetAll, model.empty() ? "RESET ALL" : "RESET THIS PAD", {}, {}, 0});
		rows.push_back({Purpose::Back, "BACK", {}, {}, 0});
		return rows;
	}

	void ControlsMenu::Read(InputActions &actions) {
		if (actions.Slot(Slot) == nullptr) Slot = 0;
		// A pad that was unplugged, with nothing kept for it, is no longer to be had.
		if (!Model.empty() && std::ranges::count(PadModels(actions, Slot), Model, &PadModel::Model) == 0)
			Model.clear();
		Held = ControlsRows(actions, Slot, Model, Words ? &*Words : nullptr);
		Selection = std::min(Selection, Held.size() - 1);
	}

	void ControlsMenu::NextPad(const InputActions &actions) {
		const std::vector<PadModel> pads = PadModels(actions, Slot);
		const auto now = std::ranges::find(pads, Model, &PadModel::Model);
		// Every device comes before the first and after the last.
		const size_t next = now == pads.end() ? 0 : static_cast<size_t>(now - pads.begin()) + 1;
		Model = next < pads.size() ? pads[next].Model : std::string();
	}

	void ControlsMenu::ResetAll(InputActions &actions) {
		InputProfile profile;
		if (!Model.empty()) {
			profile = actions.Slot(Slot)->Profile;
			std::erase_if(profile.Pads, [this](const PadProfile &pad) { return pad.Model == Model; });
			ForgetCalibration(actions, Model);
		}
		(void)actions.SetProfile(Slot, std::move(profile));
		Said = Model.empty() ? "EVERYTHING IS THE GAME DEFAULT AGAIN" : "THIS PAD IS LIKE EVERY OTHER AGAIN";
	}

	void ControlsMenu::BeginCalibration(InputActions &actions) {
		const std::vector<PadModel> pads = PadModels(actions, Slot);
		const auto pad = std::ranges::find(pads, Model, &PadModel::Model);
		if (pad == pads.end() || pad->Device == nullptr) return;
		std::string reason;
		Calibrating = actions.BeginCalibration(pad->Device->Handle, reason);
		if (!Calibrating) Said = Upper(reason);
		if (Calibrating) Selection = 0;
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
			ChangeSetting(actions, Slot, ModelRow(actions, Slot, Model), SETTINGS[row.Index], false);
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
		case Purpose::Pad:
			NextPad(actions);
			break;
		case Purpose::Calibrate:
			BeginCalibration(actions);
			break;
		case Purpose::KeepCalibration:
		case Purpose::StopCalibration:
			(void)actions.EndCalibration(row.Does == Purpose::KeepCalibration);
			break;
		case Purpose::ResetAll:
			ResetAll(actions);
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
			(void)profile.Reset(row.Action, row.Binding, Model);
			profile.Tidy();
		} else if (row.Does == Purpose::Toggle) {
			std::erase(profile.Access.Toggles, row.Action);
		} else if (row.Does == Purpose::Setting) {
			ChangeSetting(actions, Slot, ModelRow(actions, Slot, Model), SETTINGS[row.Index], true);
			return Read(actions);
		} else if (row.Does == Purpose::Calibrate) {
			ForgetCalibration(actions, Model);
			return Read(actions);
		} else {
			return;
		}
		(void)actions.SetProfile(Slot, std::move(profile));
		Read(actions);
	}

	void ControlsMenu::Leave(InputActions &actions) {
		if (!Shown || Listening()) return;
		Said.clear();
		const bool answered = CalibrationOf(actions, Slot) != nullptr
								  ? actions.EndCalibration(false)
								  : actions.ResolveRebind(Slot, ConflictPolicy::Cancel);
		if (!answered) Shown = false;
		Read(actions);
	}

	void ControlsMenu::Follow(InputActions &actions, bool quiet) {
		if (!Shown) return;
		const InputNames *names = Words ? &*Words : nullptr;
		if (Asked && quiet) {
			Asked = false;
			InputActions::RebindOptions options;
			options.Part = Wanted.Index;
			options.Model = Model;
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
				Said = ControlText(session.Captured, names) + " IS ALREADY " +
					   ActionText(actions.Map(), conflict.OtherAction, names);
			} else if (session.Phase == RebindPhase::TimedOut) {
				Said = "NOTHING WAS PRESSED";
			}
		}
		const CalibrationSession *session = CalibrationOf(actions, Slot);
		if (session != nullptr && session->Stage() == CalibrationSession::Phase::Resting) {
			Said = "PUT THE PAD DOWN AND LEAVE IT ALONE";
		} else if (session != nullptr) {
			Said = "TURN EACH STICK ALL THE WAY ROUND, PULL EACH TRIGGER, THEN ENTER: " +
				   std::to_string(session->AxesMoved()) + " OF " + std::to_string(session->AxisCount());
		} else if (std::exchange(Calibrating, false)) {
			// Back to the row that asked, whoever ended it.
			Said.clear();
			Read(actions);
			const auto asked = std::ranges::find(Held, Purpose::Calibrate, &ControlsRow::Does);
			Selection = asked == Held.end() ? 0 : static_cast<size_t>(asked - Held.begin());
		}
		Read(actions);
		if (Listening())
			Said = "PRESS A CONTROL FOR " + ActionText(actions.Map(), Wanted.Action, names) + ", OR ESC";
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
