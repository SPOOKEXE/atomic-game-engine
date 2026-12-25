#include "Json.hpp"

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Profile.hpp>

#include <algorithm>
#include <map>

namespace engine::inputactions {

	using namespace json;

	namespace {
		constexpr std::string_view LEFT_STICK = "gamepad/stick/left";
		constexpr std::string_view RIGHT_STICK = "gamepad/stick/right";
		constexpr std::string_view MOUSE_DELTA = "mouse/delta";

		void ReadAccessibility(const Json &value, Accessibility &access, Reporter &report) {
			if (!value.is_object()) return report.Warn("accessibility", "must be an object");
			// Each setting is read with its own reporter, so a bad one keeps its
			// default and the rest stand.
			std::vector<MapIssue> found;
			Reporter inner(found);
			Fields fields(value, "accessibility", inner);
			Accessibility read;
			fields.Texts("toggles", read.Toggles, MAXIMUM_ACTIONS);
			fields.Flag("swapSticks", read.SwapSticks);
			fields.Number("stickDeadzone", read.StickDeadzone);
			fields.Number("stickSensitivity", read.StickSensitivity);
			fields.Number("mouseSensitivity", read.MouseSensitivity);
			fields.Flag("invertStickY", read.InvertStickY);
			fields.Flag("invertMouseY", read.InvertMouseY);
			fields.Number("holdScale", read.HoldScale);
			fields.Number("repeatScale", read.RepeatScale);
			fields.Flag("stickyModifiers", read.StickyModifiers);
			fields.Number("chordSeconds", read.ChordSeconds);
			fields.Number("rumbleStrength", read.RumbleStrength);
			fields.Number("touchScale", read.TouchScale);
			fields.Number("touchOpacity", read.TouchOpacity);
			fields.Flag("touchMirrored", read.TouchMirrored);
			fields.RefuseTheRest();
			for (MapIssue &issue : found)
				report.Warn(std::move(issue.Where), std::move(issue.Message));
			access = ClampAccessibility(std::move(read));
		}

		void ReadPadSettings(const Json &value, const std::string &where, PadProfile &pad, Reporter &report) {
			if (!value.is_object()) return report.Fail(where + ".settings", "must be an object");
			Fields fields(value, where + ".settings", report);
			Accessibility read;
			PadSettings &settings = pad.Settings;
			// One that is not what it should be is named and leaves the general one.
			const auto flag = [&](const char *name, bool Accessibility::*from, std::optional<bool> &to) {
				const Json *given = fields.Find(name);
				fields.Flag(name, read.*from);
				if (given != nullptr && given->is_boolean()) to = read.*from;
			};
			const auto number = [&](const char *name, float Accessibility::*from, std::optional<float> &to) {
				const Json *given = fields.Find(name);
				fields.Number(name, read.*from);
				if (given != nullptr && given->is_number()) to = ClampAccessibility(read).*from;
			};
			flag("swapSticks", &Accessibility::SwapSticks, settings.SwapSticks);
			number("stickDeadzone", &Accessibility::StickDeadzone, settings.StickDeadzone);
			number("stickSensitivity", &Accessibility::StickSensitivity, settings.StickSensitivity);
			flag("invertStickY", &Accessibility::InvertStickY, settings.InvertStickY);
			number("rumbleStrength", &Accessibility::RumbleStrength, settings.RumbleStrength);
			fields.RefuseTheRest();
		}

		// Reads each override of a list that makes sense, with where it stood.
		template <typename Take>
		void ReadOverrides(Fields &fields, std::string_view name, Reporter &report, Take &&take) {
			fields.Rows(name, MAXIMUM_OVERRIDES, [&](const Json &row, size_t index) {
				const std::string where = Indexed(fields.At(name), index);
				if (!row.is_object()) return report.Fail(where, "must be an object");
				std::vector<MapIssue> own;
				Reporter rowReport(own);
				Fields entry(row, where, rowReport);
				BindingOverride changed;
				entry.Text("action", changed.Action, MAXIMUM_NAME_BYTES);
				entry.Text("binding", changed.Binding, MAXIMUM_NAME_BYTES);
				// An empty list unbinds, so a missing one must not.
				if (entry.Find("controls") == nullptr) rowReport.Fail(where, "needs its controls");
				entry.Texts("controls", changed.Controls, MAXIMUM_SEQUENCE_STEPS);
				entry.Texts("modifiers", changed.Modifiers, MAXIMUM_MODIFIERS);
				for (const auto *paths : {&changed.Controls, &changed.Modifiers}) {
					for (const std::string &path : *paths) {
						if (!path.empty() && !FindControl(path).IsValid())
							rowReport.Fail(where, "'" + path + "' is not a control");
					}
				}
				if (!IsValidName(changed.Action) || !IsValidName(changed.Binding))
					rowReport.Fail(where, "needs an action and a binding");
				for (MapIssue &issue : own)
					report.Fail(std::move(issue.Where), std::move(issue.Message));
				if (!rowReport.Fatal) take(std::move(changed), where);
			});
		}

		Json WriteOverrides(const std::vector<BindingOverride> &overrides) {
			Json rows = Json::array();
			for (const BindingOverride &changed : overrides) {
				Json row = Json::object();
				row["action"] = changed.Action;
				row["binding"] = changed.Binding;
				row["controls"] = changed.Controls;
				if (!changed.Modifiers.empty()) row["modifiers"] = changed.Modifiers;
				rows.push_back(std::move(row));
			}
			return rows;
		}

		// The base path and the axis suffix, if any.
		bool OnControl(std::string_view path, std::string_view base) {
			return path.starts_with(base) && (path.size() == base.size() || path[base.size()] == '/');
		}

		uint32_t Stretched(uint32_t ticks, float by) {
			if (ticks == 0) return 0;
			const float scaled = std::round(static_cast<float>(ticks) * by);
			return static_cast<uint32_t>(
				std::clamp(scaled, 1.0f, static_cast<float>(MAXIMUM_INTERACTION_TICKS))
			);
		}

		void Append(BindingDefinition &binding, ProcessorKind kind, const core::Vector3 &amount) {
			if (binding.Processors.size() >= MAXIMUM_PROCESSORS) return;
			ProcessorDefinition processor;
			processor.Kind = kind;
			processor.Amount = amount;
			// Ahead of a threshold, which nothing may follow.
			const auto end =
				std::ranges::find(binding.Processors, ProcessorKind::Threshold, &ProcessorDefinition::Kind);
			binding.Processors.insert(end, std::move(processor));
		}

		void Transform(BindingDefinition &binding, const Accessibility &access) {
			const bool repeat = binding.Interaction.Kind == InteractionKind::Repeat;
			binding.Interaction.Ticks =
				Stretched(binding.Interaction.Ticks, repeat ? access.RepeatScale : access.HoldScale);
			binding.Interaction.IntervalTicks =
				Stretched(binding.Interaction.IntervalTicks, access.RepeatScale);
			if (binding.Shape == BindingShape::Sequence)
				binding.StepTicks = Stretched(binding.StepTicks, access.HoldScale);
			if (binding.Shape == BindingShape::Action) return;

			bool stick = false;
			bool mouse = false;
			bool vertical = false;
			for (std::string &path : binding.Controls) {
				const bool left = OnControl(path, LEFT_STICK);
				const bool right = OnControl(path, RIGHT_STICK);
				stick = stick || left || right;
				mouse = mouse || OnControl(path, MOUSE_DELTA);
				vertical = vertical || path.ends_with("/y");
				if (access.SwapSticks) SwapStick(path);
			}
			if (stick && access.StickDeadzone >= 0.0f) {
				for (ProcessorDefinition &processor : binding.Processors) {
					if (processor.Kind != ProcessorKind::Deadzone &&
						processor.Kind != ProcessorKind::RadialDeadzone)
						continue;
					processor.Minimum = std::min(access.StickDeadzone, processor.Maximum * 0.95f);
				}
			}
			// A bare axis has only an X, which is the vertical one of its stick.
			const bool single = binding.Shape == BindingShape::Control;
			const bool wide = single && !binding.Controls[0].ends_with("/x") && !vertical;
			const float scale = stick ? access.StickSensitivity : mouse ? access.MouseSensitivity : 1.0f;
			if (single && scale != 1.0f) Append(binding, ProcessorKind::Scale, {scale, scale, scale});
			const bool invert = (stick && access.InvertStickY) || (mouse && access.InvertMouseY);
			if (single && invert && (wide || vertical))
				Append(binding, ProcessorKind::Invert, {wide ? 0.0f : 1.0f, wide ? 1.0f : 0.0f, 0.0f});
		}

		// Whether some context holds both actions, and whether one could be live
		// with the other at all.
		bool ShareContext(const ActionDefinition &one, const ActionDefinition &other) {
			return std::ranges::any_of(one.Contexts, [&other](const std::string &context) {
				return std::ranges::count(other.Contexts, context) > 0;
			});
		}

		bool IsHard(
			const ActionDefinition &one,
			const BindingDefinition &a,
			const ActionDefinition &other,
			const BindingDefinition &b
		) {
			if (!ShareContext(one, other)) return false;
			if (one.Consume == ConsumeMode::Never && other.Consume == ConsumeMode::Never) return false;
			return a.Modifiers == b.Modifiers && a.Interaction.Kind == b.Interaction.Kind &&
				   a.Shape != BindingShape::Sequence && b.Shape != BindingShape::Sequence;
		}
	}

	bool IsForPads(const BindingOverride &changed) {
		for (const auto *paths : {&changed.Controls, &changed.Modifiers}) {
			for (const std::string &path : *paths) {
				const ControlDescription *row = DescriptionOf(FindControl(path));
				const bool pad = row != nullptr &&
								 (row->Device == DeviceKind::Gamepad || row->Device == DeviceKind::Joystick);
				if (!path.empty() && !pad) return false;
			}
		}
		return true;
	}

	void SwapStick(std::string &path) {
		const bool left = OnControl(path, LEFT_STICK);
		if (!left && !OnControl(path, RIGHT_STICK)) return;
		const std::string axis = path.substr(left ? LEFT_STICK.size() : RIGHT_STICK.size());
		path = std::string(left ? RIGHT_STICK : LEFT_STICK) + axis;
	}

	Accessibility ClampAccessibility(Accessibility access) {
		std::erase_if(access.Toggles, [](const std::string &name) { return !IsValidName(name); });
		std::ranges::sort(access.Toggles);
		access.Toggles.erase(std::ranges::unique(access.Toggles).begin(), access.Toggles.end());
		const auto within = [](float &value, float low, float high, float otherwise) {
			value = std::isfinite(value) ? std::clamp(value, low, high) : otherwise;
		};
		if (!(access.StickDeadzone >= 0.0f)) access.StickDeadzone = -1.0f;
		if (access.StickDeadzone > 0.9f) access.StickDeadzone = 0.9f;
		within(access.StickSensitivity, 0.05f, 10.0f, 1.0f);
		within(access.MouseSensitivity, 0.05f, 10.0f, 1.0f);
		within(access.HoldScale, 0.25f, 8.0f, 1.0f);
		within(access.RepeatScale, 0.25f, 8.0f, 1.0f);
		within(access.ChordSeconds, 0.0f, 2.0f, 0.0f);
		within(access.RumbleStrength, 0.0f, 1.0f, 1.0f);
		within(access.TouchScale, 0.5f, 2.0f, 1.0f);
		// Never so faint that nobody finds them.
		within(access.TouchOpacity, 0.1f, 1.0f, 1.0f);
		return access;
	}

	Accessibility PadSettings::Over(Accessibility access) const {
		access.SwapSticks = SwapSticks.value_or(access.SwapSticks);
		access.StickDeadzone = StickDeadzone.value_or(access.StickDeadzone);
		access.StickSensitivity = StickSensitivity.value_or(access.StickSensitivity);
		access.InvertStickY = InvertStickY.value_or(access.InvertStickY);
		access.RumbleStrength = RumbleStrength.value_or(access.RumbleStrength);
		return ClampAccessibility(std::move(access));
	}

	const PadProfile *InputProfile::PadOf(std::string_view model) const {
		if (model.empty()) return nullptr;
		const auto found = std::ranges::find(Pads, model, &PadProfile::Model);
		return found == Pads.end() ? nullptr : &*found;
	}

	PadProfile *InputProfile::EditPad(std::string_view model, std::string_view name) {
		const auto found = std::ranges::find(Pads, model, &PadProfile::Model);
		if (found != Pads.end()) return &*found;
		if (!IsModel(model) || Pads.size() >= MAXIMUM_PAD_MODELS) return nullptr;
		return &Pads.emplace_back(PadProfile{std::string(model), SanitizedDeviceName(name), {}, {}});
	}

	InputProfile InputProfile::For(std::string_view model) const {
		InputProfile result{MapName, Signature, Overrides, Access, {}};
		const PadProfile *pad = PadOf(model);
		if (pad == nullptr) return result;
		for (const BindingOverride &row : pad->Overrides)
			result.Set(row);
		result.Access = pad->Settings.Over(std::move(result.Access));
		return result;
	}

	const BindingOverride *
	InputProfile::Find(std::string_view action, std::string_view binding, std::string_view model) const {
		const PadProfile *pad = PadOf(model);
		if (!model.empty() && pad == nullptr) return nullptr;
		const std::vector<BindingOverride> &rows = pad == nullptr ? Overrides : pad->Overrides;
		const auto found = std::ranges::find_if(rows, [&](const BindingOverride &row) {
			return row.Action == action && row.Binding == binding;
		});
		return found == rows.end() ? nullptr : &*found;
	}

	void InputProfile::Set(BindingOverride changed, std::string_view model) {
		std::vector<BindingOverride> *rows = &Overrides;
		if (!model.empty()) {
			const auto pad = std::ranges::find(Pads, model, &PadProfile::Model);
			if (pad == Pads.end()) return;
			rows = &pad->Overrides;
		}
		for (BindingOverride &row : *rows) {
			if (row.Action != changed.Action || row.Binding != changed.Binding) continue;
			row = std::move(changed);
			return;
		}
		if (rows->size() < MAXIMUM_OVERRIDES) rows->push_back(std::move(changed));
	}

	bool InputProfile::Reset(std::string_view action, std::string_view binding, std::string_view model) {
		const auto erase = [&](std::vector<BindingOverride> &rows) {
			return std::erase_if(rows, [&](const BindingOverride &row) {
					   return row.Action == action && row.Binding == binding;
				   }) > 0;
		};
		if (model.empty()) return erase(Overrides);
		const auto pad = std::ranges::find(Pads, model, &PadProfile::Model);
		return pad != Pads.end() && erase(pad->Overrides);
	}

	void InputProfile::Tidy() {
		std::erase_if(Pads, [](const PadProfile &pad) {
			return pad.Overrides.empty() && pad.Settings == PadSettings{};
		});
	}

	std::optional<InputProfile> ParseProfile(std::string_view source, std::vector<MapIssue> &issues) {
		Reporter report(issues);
		const std::optional<Json> root = ReadJson(source, report);
		if (!root) return std::nullopt;
		const auto version = root->is_object() ? root->find("version") : root->end();
		if (!root->is_object() || version == root->end() || !version->is_number_unsigned()) {
			report.Fail("version", "is missing, so this is not an input profile");
			return std::nullopt;
		}
		if (version->get<uint64_t>() > InputProfile::VERSION)
			report.Warn("version", "is newer than this build, which reads what it knows");

		InputProfile profile;
		std::vector<MapIssue> found;
		Reporter inner(found);
		Fields fields(*root, "", inner);
		(void)fields.Find("version");
		fields.Text("map", profile.MapName);
		fields.Text("signature", profile.Signature);
		if (const Json *access = fields.Find("accessibility"))
			ReadAccessibility(*access, profile.Access, report);
		ReadOverrides(fields, "bindings", inner, [&](BindingOverride changed, const std::string &) {
			profile.Set(std::move(changed));
		});
		fields.Rows("pads", MAXIMUM_PAD_MODELS, [&](const Json &row, size_t index) {
			const std::string where = Indexed("pads", index);
			if (!row.is_object()) return inner.Fail(where, "must be an object");
			Fields entry(row, where, inner);
			std::string model;
			std::string name;
			entry.Text("model", model, MAXIMUM_MODEL_BYTES);
			entry.Text("name", name);
			if (!IsModel(model)) return inner.Fail(where, "needs the model of a pad");
			if (profile.PadOf(model) != nullptr) return inner.Fail(where, "names a model twice");
			PadProfile &pad = *profile.EditPad(model, name);
			if (const Json *settings = entry.Find("settings")) ReadPadSettings(*settings, where, pad, inner);
			ReadOverrides(entry, "bindings", inner, [&](BindingOverride changed, const std::string &at) {
				if (!IsForPads(changed)) return inner.Fail(at, "is not all on a pad");
				profile.Set(std::move(changed), model);
			});
			entry.RefuseTheRest();
		});
		profile.Tidy();
		fields.RefuseTheRest();
		for (MapIssue &issue : found)
			report.Warn(std::move(issue.Where), std::move(issue.Message));
		return profile;
	}

	std::string WriteProfile(const InputProfile &profile) {
		Json root = Json::object();
		root["version"] = InputProfile::VERSION;
		if (!profile.MapName.empty()) root["map"] = profile.MapName;
		if (!profile.Signature.empty()) root["signature"] = profile.Signature;
		const Accessibility &access = profile.Access;
		const Accessibility plain;
		Json settings = Json::object();
		if (!access.Toggles.empty()) settings["toggles"] = access.Toggles;
		const auto flag = [&settings](const char *name, bool value) {
			if (value) settings[name] = true;
		};
		const auto number = [&settings](const char *name, float value, float usual) {
			if (value != usual) settings[name] = Shortest(value);
		};
		flag("swapSticks", access.SwapSticks);
		number("stickDeadzone", access.StickDeadzone, plain.StickDeadzone);
		number("stickSensitivity", access.StickSensitivity, plain.StickSensitivity);
		number("mouseSensitivity", access.MouseSensitivity, plain.MouseSensitivity);
		flag("invertStickY", access.InvertStickY);
		flag("invertMouseY", access.InvertMouseY);
		number("holdScale", access.HoldScale, plain.HoldScale);
		number("repeatScale", access.RepeatScale, plain.RepeatScale);
		flag("stickyModifiers", access.StickyModifiers);
		number("chordSeconds", access.ChordSeconds, plain.ChordSeconds);
		number("rumbleStrength", access.RumbleStrength, plain.RumbleStrength);
		number("touchScale", access.TouchScale, plain.TouchScale);
		number("touchOpacity", access.TouchOpacity, plain.TouchOpacity);
		flag("touchMirrored", access.TouchMirrored);
		if (!settings.empty()) root["accessibility"] = std::move(settings);
		root["bindings"] = WriteOverrides(profile.Overrides);
		for (const PadProfile &pad : profile.Pads) {
			Json row = Json::object();
			row["model"] = pad.Model;
			if (!pad.Name.empty()) row["name"] = pad.Name;
			Json own = Json::object();
			const PadSettings &changed = pad.Settings;
			if (changed.SwapSticks) own["swapSticks"] = *changed.SwapSticks;
			if (changed.StickDeadzone) own["stickDeadzone"] = Shortest(*changed.StickDeadzone);
			if (changed.StickSensitivity) own["stickSensitivity"] = Shortest(*changed.StickSensitivity);
			if (changed.InvertStickY) own["invertStickY"] = *changed.InvertStickY;
			if (changed.RumbleStrength) own["rumbleStrength"] = Shortest(*changed.RumbleStrength);
			if (!own.empty()) row["settings"] = std::move(own);
			if (!pad.Overrides.empty()) row["bindings"] = WriteOverrides(pad.Overrides);
			root["pads"].push_back(std::move(row));
		}
		return root.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
	}

	MapDefinition ApplyProfile(
		const MapDefinition &map, const InputProfile &profile, std::vector<OrphanedOverride> &orphans
	) {
		MapDefinition result = map;
		std::map<std::string_view, std::string_view> renamed;
		for (const ActionDefinition &action : map.Actions) {
			for (const std::string &alias : action.Aliases)
				renamed.emplace(alias, action.Name);
		}
		const auto orphan = [&orphans](size_t index, std::string reason) {
			orphans.push_back({index, std::move(reason)});
		};
		for (size_t index = 0; index < profile.Overrides.size(); index++) {
			const BindingOverride &changed = profile.Overrides[index];
			std::string_view name = changed.Action;
			if (const auto alias = renamed.find(name); alias != renamed.end()) {
				// An override saved under the new name is newer than one under the old.
				if (profile.Find(alias->second, changed.Binding) != nullptr) {
					orphan(index, "replaced by an override of " + std::string(alias->second));
					continue;
				}
				name = alias->second;
			}
			ActionDefinition *action = result.FindAction(name);
			if (action == nullptr) {
				orphan(index, "the map has no action " + changed.Action);
				continue;
			}
			const auto binding = std::ranges::find(action->Bindings, changed.Binding, &BindingDefinition::Id);
			if (binding == action->Bindings.end()) {
				orphan(index, "the action has no binding " + changed.Binding);
				continue;
			}
			if (!action->Rebindable) {
				orphan(index, "the game does not let this action be rebound");
				continue;
			}
			// Checked alone first, because one override that does not fit must not
			// cost the person the others.
			const bool unbound = std::ranges::all_of(changed.Controls, &std::string::empty);
			BindingDefinition tried = *binding;
			tried.Controls = changed.Controls;
			tried.Modifiers = changed.Modifiers;
			if (unbound) {
				binding->Controls.assign(std::max<size_t>(binding->Controls.size(), 1), std::string());
				binding->Modifiers.clear();
				continue;
			}
			MapDefinition alone;
			ActionDefinition &only = alone.Actions.emplace_back(*action);
			only.Aliases.clear();
			only.Contexts.clear();
			only.Bindings = {std::move(tried)};
			std::vector<MapIssue> issues;
			if (binding->Shape == BindingShape::Action || !NormalizeMap(alone, issues)) {
				orphan(index, issues.empty() ? "the binding reads another action" : issues.front().Message);
				continue;
			}
			binding->Controls = std::move(alone.Actions[0].Bindings[0].Controls);
			binding->Modifiers = std::move(alone.Actions[0].Bindings[0].Modifiers);
		}
		if (profile.Access != Accessibility{}) {
			const Accessibility access = ClampAccessibility(profile.Access);
			for (ActionDefinition &action : result.Actions) {
				for (BindingDefinition &binding : action.Bindings)
					Transform(binding, access);
			}
		}
		return result;
	}

	std::vector<BindingConflict> FindConflicts(const MapDefinition &map, std::string_view action) {
		struct Use {
			const ActionDefinition *Action;
			const BindingDefinition *Binding;
		};
		std::map<std::string_view, std::vector<Use>> uses;
		for (const ActionDefinition &row : map.Actions) {
			for (const BindingDefinition &binding : row.Bindings) {
				if (binding.Shape == BindingShape::Action) continue;
				for (const std::string &path : binding.Controls) {
					if (path.empty()) continue;
					std::vector<Use> &list = uses[path];
					if (list.empty() || list.back().Binding != &binding) list.push_back({&row, &binding});
				}
			}
		}
		std::vector<BindingConflict> hard;
		std::vector<BindingConflict> soft;
		// A map of thousands of bindings to one key has more pairs than anybody
		// will read, and is not worth a pause.
		size_t budget = size_t{1} << 20;
		for (const auto &[control, list] : uses) {
			for (size_t first = 0; first < list.size(); first++) {
				const Use &one = list[first];
				const bool asked = one.Action->Name == action;
				if (!action.empty() && !asked) continue;
				// With one action asked about, everything else is the other side.
				for (size_t second = asked ? 0 : first + 1; second < list.size() && budget > 0; second++) {
					budget--;
					const Use &other = list[second];
					if (one.Action == other.Action) continue;
					// A modifier one side forbids keeps the two apart for good.
					const bool apart = one.Binding->Modifiers != other.Binding->Modifiers &&
									   (one.Binding->Exact || other.Binding->Exact);
					if (apart) continue;
					const bool isHard = IsHard(*one.Action, *one.Binding, *other.Action, *other.Binding);
					std::vector<BindingConflict> &out = isHard ? hard : soft;
					if (hard.size() + soft.size() >= MAXIMUM_CONFLICTS) {
						// Soft ones give way, so a full list still names what matters.
						if (!isHard || soft.empty()) continue;
						soft.pop_back();
					}
					out.push_back(
						{std::string(control),
						 one.Action->Name,
						 one.Binding->Id,
						 other.Action->Name,
						 other.Binding->Id,
						 isHard}
					);
				}
			}
		}
		hard.insert(hard.end(), soft.begin(), soft.end());
		return hard;
	}
}
