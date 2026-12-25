// The Input Actions panel: a project's action map as tables, and what the players of
// the running world are doing with it.
//
// The map is drawn from a decoded copy, and every change comes back from the drawing
// as one `MapEdit`, applied once the world is entered to write. The live tabs read
// `InputActions` and write nothing but the trace switch and test input.

#include "InputActionsPanel.hpp"

#include "EditorState.hpp"
#include "TouchLayoutPanel.hpp"

#include <engine/core/Clock.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Trace.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Prompts.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <imgui.h>
#include <optional>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/InstancePath.hpp>
#include <studio/Widgets.hpp>
#include <utility>
#include <vector>

namespace studio {
	std::optional<std::string>
	DraftText(InputActionsPanel &panel, const char *label, const std::string &id, const std::string &held) {
		const bool editing = panel.DraftField == id;
		std::string shown = editing ? panel.Draft : held;
		(void)engine::ui::TextField(label, shown);
		const bool finished = ImGui::IsItemDeactivatedAfterEdit();
		if (ImGui::IsItemActive()) {
			panel.DraftField = id;
			panel.Draft = shown;
		} else if (editing) {
			panel.DraftField.clear();
		}
		return finished && shown != held ? std::optional(std::move(shown)) : std::nullopt;
	}

	namespace {
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using namespace engine::inputactions;

		constexpr ImGuiTableFlags TABLE = ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable |
										  ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg;
		constexpr ImVec4 WRONG{1.0f, 0.35f, 0.35f, 1.0f};
		constexpr ImVec4 QUIET{0.55f, 0.55f, 0.58f, 1.0f};
		constexpr size_t TRACE_ROWS = 200;
		// How long a test waits for the played view to get the input.
		constexpr uint8_t TEST_WAIT_FRAMES = 30;

		using Edited = std::optional<MapEdit>;

		// An edit of one action, or of one binding of it, by name.
		//@{
		MapEdit
		OfAction(std::string what, const std::string &name, std::function<void(ActionDefinition &)> change) {
			return {std::move(what), [name, change = std::move(change)](MapDefinition &map) {
						ActionDefinition *action = map.FindAction(name);
						if (action == nullptr) return false;
						change(*action);
						return true;
					}};
		}
		MapEdit OfBinding(
			std::string what,
			const std::string &action,
			size_t index,
			std::function<void(BindingDefinition &)> change
		) {
			return {std::move(what), [action, index, change = std::move(change)](MapDefinition &map) {
						ActionDefinition *held = map.FindAction(action);
						if (held == nullptr || index >= held->Bindings.size()) return false;
						change(held->Bindings[index]);
						return true;
					}};
		}
		//@}

		// Every name of an enumeration that counts itself.
		template <class Kind> std::optional<Kind> Choose(const char *label, Kind held) {
			std::optional<Kind> chosen;
			if (!ImGui::BeginCombo(label, std::string(Describe(held)).c_str())) return chosen;
			for (uint8_t index = 0; index < static_cast<uint8_t>(Kind::Count); index++) {
				const auto kind = static_cast<Kind>(index);
				if (ImGui::Selectable(std::string(Describe(kind)).c_str(), kind == held) && kind != held)
					chosen = kind;
			}
			ImGui::EndCombo();
			return chosen;
		}

		std::string Shown(const std::string &path) {
			const ControlId control = FindControl(path);
			return control.IsValid() ? DisplayOf(control) + "  " + path : std::string("none");
		}

		// A list of every control with a filter, which also takes a `virtual/` path.
		std::optional<std::string>
		PickControl(InputActionsPanel &panel, const char *label, const std::string &held, bool optional) {
			std::optional<std::string> chosen;
			if (!ImGui::BeginCombo(label, Shown(held).c_str(), ImGuiComboFlags_HeightLarge)) return chosen;
			if (ImGui::IsWindowAppearing()) {
				panel.ControlFilter.clear();
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(-1.0f);
			(void)engine::ui::TextField(
				"##control-filter", panel.ControlFilter, "filter, or virtual/Pedals/Left/Force"
			);
			if (optional && ImGui::Selectable("none", held.empty())) chosen = std::string();
			if (panel.ControlFilter.starts_with("virtual/") && FindControl(panel.ControlFilter).IsValid() &&
				ImGui::Selectable(panel.ControlFilter.c_str()))
				chosen = panel.ControlFilter;
			for (const ControlDescription &control : Controls()) {
				const std::string row = control.Display + "  " + control.Path;
				int score = 0;
				if (!panel.ControlFilter.empty() && !FuzzyMatch(panel.ControlFilter, row, score)) continue;
				if (ImGui::Selectable(row.c_str(), control.Path == held)) chosen = control.Path;
			}
			ImGui::EndCombo();
			return chosen == held ? std::nullopt : chosen;
		}

		void Issue(InputActionsPanel &panel, const MapIssue &issue) {
			const std::string text = issue.Where + " " + issue.Message;
			ImGui::PushStyleColor(ImGuiCol_Text, issue.Fatal ? WRONG : QUIET);
			const bool chosen = ImGui::Selectable(text.c_str());
			ImGui::PopStyleColor();
			const std::string action = ActionOfIssue(issue.Where);
			if (chosen && panel.Rows.FindAction(action) != nullptr) {
				panel.Action = action;
				panel.Context.clear();
			}
		}

		// --- the map ---------------------------------------------------------------

		std::string BindingText(const BindingDefinition &binding) {
			if (binding.Shape == BindingShape::Action) return "value of " + binding.Controls.front();
			return DisplayOf(binding);
		}

		Edited DrawActionTable(InputActionsPanel &panel, float height) {
			Edited edit;
			if (!ImGui::BeginTable("##actions", 4, TABLE, ImVec2(0.0f, height))) return edit;
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("Action");
			ImGui::TableSetupColumn("Type");
			ImGui::TableSetupColumn("Contexts");
			ImGui::TableSetupColumn("Bindings", ImGuiTableColumnFlags_WidthStretch, 2.0f);
			ImGui::TableHeadersRow();
			for (const ActionDefinition &action : panel.Rows.Actions) {
				std::string bindings;
				for (const BindingDefinition &binding : action.Bindings) {
					if (!bindings.empty()) bindings += "  |  ";
					bindings += BindingText(binding);
				}
				std::string contexts;
				for (const std::string &context : action.Contexts)
					contexts += (contexts.empty() ? "" : ", ") + context;
				int score = 0;
				if (!panel.Filter.empty() &&
					!FuzzyMatch(panel.Filter, action.Name + " " + contexts + " " + bindings, score))
					continue;
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::PushID(action.Name.c_str());
				if (ImGui::Selectable(
						action.Name.c_str(), panel.Action == action.Name, ImGuiSelectableFlags_SpanAllColumns
					)) {
					panel.Action = action.Name;
					panel.Context.clear();
				}
				if (ImGui::BeginPopupContextItem()) {
					if (ImGui::Selectable("Remove action"))
						edit = MapEdit{"Remove an input action", [name = action.Name](MapDefinition &map) {
										   return RemoveAction(map, name);
									   }};
					ImGui::EndPopup();
				}
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(std::string(Describe(action.Kind)).c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(contexts.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(bindings.c_str());
				ImGui::PopID();
			}
			ImGui::EndTable();
			return edit;
		}

		Edited DrawContextTable(InputActionsPanel &panel) {
			Edited edit;
			if (!ImGui::BeginTable("##contexts", 4, TABLE)) return edit;
			ImGui::TableSetupScrollFreeze(0, 1);
			for (const char *title : {"Context", "Priority", "Live from the start", "Modal"})
				ImGui::TableSetupColumn(title);
			ImGui::TableHeadersRow();
			for (const ContextDefinition &context : panel.Rows.Contexts) {
				const std::string name = context.Name;
				const auto change = [&edit,
									 name](std::string what, std::function<void(ContextDefinition &)> how) {
					edit = MapEdit{std::move(what), [name, how = std::move(how)](MapDefinition &map) {
									   ContextDefinition *held = map.FindContext(name);
									   if (held == nullptr) return false;
									   how(*held);
									   return true;
								   }};
				};
				ImGui::PushID(name.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				if (auto renamed = DraftText(panel, "##name", "context " + name, name))
					edit = MapEdit{"Rename an input context", [name, to = *renamed](MapDefinition &map) {
									   return RenameContext(map, name, to);
								   }};
				if (ImGui::BeginPopupContextItem()) {
					if (ImGui::Selectable("Remove context"))
						edit = MapEdit{"Remove an input context", [name](MapDefinition &map) {
										   return RemoveContext(map, name);
									   }};
					ImGui::EndPopup();
				}
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				int priority = context.Priority;
				if (ImGui::InputInt("##priority", &priority, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue) &&
					priority != context.Priority)
					change("Change an input context", [priority](ContextDefinition &row) {
						row.Priority = priority;
					});
				ImGui::TableNextColumn();
				bool active = context.Active;
				if (ImGui::Checkbox("##active", &active))
					change("Change an input context", [active](ContextDefinition &row) {
						row.Active = active;
					});
				ImGui::TableNextColumn();
				bool modal = context.Modal;
				if (ImGui::Checkbox("##modal", &modal))
					change("Change an input context", [modal](ContextDefinition &row) { row.Modal = modal; });
				ImGui::PopID();
			}
			ImGui::EndTable();
			return edit;
		}

		// How people join: by which action, how many, and whether the first pad waits.
		Edited DrawJoin(const InputActionsPanel &panel) {
			Edited edit;
			const std::optional<JoinDefinition> &held = panel.Rows.Join;
			const auto change = [&](std::function<void(MapDefinition &)> how) {
				edit = MapEdit{"Change how players join", [how = std::move(how)](MapDefinition &map) {
								   how(map);
								   return true;
							   }};
			};
			ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));
			if (ImGui::BeginCombo("Join action", held ? held->Action.c_str() : "none")) {
				if (ImGui::Selectable("none", !held) && held)
					change([](MapDefinition &map) { map.Join.reset(); });
				for (const std::string &name : JoinActions(panel.Rows)) {
					if (!ImGui::Selectable(name.c_str(), held && held->Action == name)) continue;
					change([name](MapDefinition &map) {
						if (!map.Join) map.Join.emplace();
						map.Join->Action = name;
					});
				}
				ImGui::EndCombo();
			}
			ImGui::SetItemTooltip("a pad that has no player joins by a button of this action");
			if (!held) return edit;
			ImGui::SameLine();
			ImGui::SetNextItemWidth(engine::ui::Scaled(90.0f));
			int players = held->Players;
			if (ImGui::InputInt("Players", &players, 1, 1, ImGuiInputTextFlags_EnterReturnsTrue) &&
				players != held->Players)
				change([players](MapDefinition &map) {
					map.Join->Players =
						static_cast<uint8_t>(std::clamp(players, 2, static_cast<int>(MAXIMUM_SLOTS)));
				});
			ImGui::SameLine();
			bool waits = held->FirstPadWaits;
			if (ImGui::Checkbox("First pad waits", &waits))
				change([waits](MapDefinition &map) { map.Join->FirstPadWaits = waits; });
			ImGui::SetItemTooltip("for a game whose first player is at the keyboard");
			return edit;
		}

		// The numbers a processor reads, by name. Everything else keeps its default.
		bool DrawProcessor(ProcessorDefinition &processor) {
			const float width = engine::ui::Scaled(70.0f);
			bool changed = false;
			const auto number = [&](const char *label, float &value) {
				ImGui::SameLine();
				ImGui::SetNextItemWidth(width);
				ImGui::InputFloat(label, &value, 0.0f, 0.0f, "%.3f");
				changed = ImGui::IsItemDeactivatedAfterEdit() || changed;
			};
			const auto flag = [&](const char *label, float &value) {
				bool on = value != 0.0f;
				ImGui::SameLine();
				if (!ImGui::Checkbox(label, &on)) return;
				value = on ? 1.0f : 0.0f;
				changed = true;
			};
			switch (processor.Kind) {
			case ProcessorKind::Deadzone:
			case ProcessorKind::RadialDeadzone:
				number("min", processor.Minimum);
				number("max", processor.Maximum);
				flag("rescale", processor.Amount.X);
				break;
			case ProcessorKind::Clamp:
				number("min", processor.Minimum);
				number("max", processor.Maximum);
				break;
			case ProcessorKind::Threshold:
				number("release", processor.Minimum);
				number("press", processor.Maximum);
				break;
			case ProcessorKind::Scale:
				number("x", processor.Amount.X);
				number("y", processor.Amount.Y);
				number("z", processor.Amount.Z);
				break;
			case ProcessorKind::Invert:
				flag("x", processor.Amount.X);
				flag("y", processor.Amount.Y);
				flag("z", processor.Amount.Z);
				break;
			case ProcessorKind::Exponent:
				number("power", processor.Amount.X);
				break;
			case ProcessorKind::Curve:
				for (size_t point = 0; point < processor.Points.size(); point++) {
					ImGui::PushID(static_cast<int>(point));
					number("in", processor.Points[point].X);
					number("out", processor.Points[point].Y);
					ImGui::PopID();
				}
				ImGui::SameLine();
				if (processor.Points.size() < MAXIMUM_CURVE_POINTS && ImGui::SmallButton("+ point")) {
					const float last = processor.Points.empty() ? 0.0f : processor.Points.back().X;
					processor.Points.push_back({last + (1.0f - last) * 0.5f, last + (1.0f - last) * 0.5f});
					changed = true;
				}
				break;
			default:
				break;
			}
			return changed;
		}

		// What a new processor does until somebody says otherwise, which has to be
		// something the kind accepts.
		ProcessorDefinition FreshProcessor(ProcessorKind kind) {
			ProcessorDefinition fresh;
			fresh.Kind = kind;
			if (kind == ProcessorKind::Deadzone || kind == ProcessorKind::RadialDeadzone)
				fresh.Minimum = 0.2f;
			if (kind == ProcessorKind::Threshold) {
				fresh.Minimum = 0.4f;
				fresh.Maximum = 0.5f;
			}
			if (kind == ProcessorKind::Invert) fresh.Amount = {0.0f, 1.0f, 0.0f};
			if (kind == ProcessorKind::Exponent) fresh.Amount.X = 2.0f;
			if (kind == ProcessorKind::Curve) fresh.Points = {{0.0f, 0.0f}, {1.0f, 1.0f}};
			return fresh;
		}

		Edited DrawBinding(InputActionsPanel &panel, const ActionDefinition &action, size_t index) {
			Edited edit;
			const BindingDefinition &binding = action.Bindings[index];
			const std::string id = action.Name + "/" + binding.Id + "/";
			const float width = engine::ui::Scaled(260.0f);
			const auto change = [&](std::function<void(BindingDefinition &)> how) {
				edit = OfBinding("Change an input binding", action.Name, index, std::move(how));
			};

			ImGui::SetNextItemWidth(width);
			if (auto name = DraftText(panel, "Id", id + "id", binding.Id))
				change([value = *name](BindingDefinition &row) { row.Id = value; });
			ImGui::SetNextItemWidth(width);
			if (auto scheme = DraftText(panel, "Scheme", id + "scheme", binding.Scheme))
				change([value = *scheme](BindingDefinition &row) { row.Scheme = value; });

			ImGui::SetNextItemWidth(width);
			if (auto shape = Choose("Shape", binding.Shape)) {
				// Another action of the map to take the value of, when there is one.
				std::string other;
				for (const ActionDefinition &row : panel.Rows.Actions) {
					if (other.empty() && row.Name != action.Name && row.Kind == action.Kind) other = row.Name;
				}
				change([shape = *shape, other](BindingDefinition &row) {
					ReshapeBinding(row, shape, other);
				});
			}

			const auto names = PartNamesOf(binding.Shape);
			for (size_t part = 0; part < binding.Controls.size(); part++) {
				const std::string label =
					names.empty() ? "step " + std::to_string(part + 1) : std::string(names[part]);
				ImGui::PushID(static_cast<int>(part));
				ImGui::SetNextItemWidth(width);
				if (binding.Shape == BindingShape::Action) {
					if (ImGui::BeginCombo(label.c_str(), binding.Controls[part].c_str())) {
						for (const ActionDefinition &row : panel.Rows.Actions) {
							if (row.Name != action.Name && ImGui::Selectable(row.Name.c_str()))
								change([value = row.Name](BindingDefinition &held) {
									held.Controls.front() = value;
								});
						}
						ImGui::EndCombo();
					}
				} else if (auto path =
							   PickControl(panel, label.c_str(), binding.Controls[part], names.size() > 1)) {
					change([part, value = *path](BindingDefinition &row) {
						SetBindingControl(row, part, value);
					});
				}
				if (binding.Shape == BindingShape::Sequence && binding.Controls.size() > 1) {
					ImGui::SameLine();
					if (ImGui::SmallButton("remove"))
						change([part](BindingDefinition &row) {
							row.Controls.erase(row.Controls.begin() + static_cast<ptrdiff_t>(part));
						});
				}
				ImGui::PopID();
			}
			if (binding.Shape == BindingShape::Sequence) {
				if (binding.Controls.size() < MAXIMUM_SEQUENCE_STEPS && ImGui::SmallButton("+ step"))
					change([](BindingDefinition &row) { row.Controls.push_back(row.Controls.back()); });
				int ticks = static_cast<int>(binding.StepTicks);
				ImGui::SetNextItemWidth(width);
				if (ImGui::InputInt(
						"ticks between steps", &ticks, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue
					))
					change([ticks](BindingDefinition &row) {
						row.StepTicks = static_cast<uint32_t>(std::max(ticks, 1));
					});
			}

			if (binding.Shape != BindingShape::Action) {
				for (size_t held = 0; held < binding.Modifiers.size(); held++) {
					ImGui::PushID(static_cast<int>(100 + held));
					ImGui::SetNextItemWidth(width);
					if (auto path = PickControl(panel, "held with it", binding.Modifiers[held], true))
						change([held, value = *path](BindingDefinition &row) {
							if (value.empty())
								row.Modifiers.erase(row.Modifiers.begin() + static_cast<ptrdiff_t>(held));
							else
								row.Modifiers[held] = value;
						});
					ImGui::PopID();
				}
				if (binding.Modifiers.size() < MAXIMUM_MODIFIERS && ImGui::SmallButton("+ modifier"))
					change([](BindingDefinition &row) {
						for (const char *path :
							 {"keyboard/leftctrl", "keyboard/leftshift", "keyboard/leftalt"}) {
							if (std::ranges::count(row.Modifiers, path) != 0) continue;
							row.Modifiers.emplace_back(path);
							return;
						}
					});
			}

			const auto flag = [&](const char *label, bool BindingDefinition::*member, const char *means) {
				bool on = binding.*member;
				if (ImGui::Checkbox(label, &on))
					change([member, on](BindingDefinition &row) { row.*member = on; });
				ImGui::SetItemTooltip("%s", means);
				ImGui::SameLine();
			};
			flag(
				"exact", &BindingDefinition::Exact, "Shift, Control and Alt must be up unless they are listed"
			);
			flag(
				"latest wins",
				&BindingDefinition::LatestWins,
				"of two opposite directions, the one pressed last"
			);
			flag(
				"unbounded", &BindingDefinition::Unbounded, "directions added together may be longer than one"
			);
			flag(
				"while processed",
				&BindingDefinition::WhileProcessed,
				"counts even while the interface has the device"
			);
			ImGui::NewLine();

			ImGui::SetNextItemWidth(width);
			InteractionDefinition rule = binding.Interaction;
			bool ruled = false;
			if (auto kind = Choose("Interaction", rule.Kind)) {
				rule = {};
				rule.Kind = *kind;
				// Zero ticks is no hold and no tap.
				if (*kind != InteractionKind::Press && *kind != InteractionKind::Release) rule.Ticks = 30;
				if (*kind == InteractionKind::Repeat) rule.IntervalTicks = 6;
				ruled = true;
			}
			const auto count = [&](const char *label, uint32_t &value) {
				int shown = static_cast<int>(value);
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				if (ImGui::InputInt(label, &shown, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue)) {
					value = static_cast<uint32_t>(std::max(shown, 1));
					ruled = true;
				}
			};
			if (binding.Interaction.Kind != InteractionKind::Press &&
				binding.Interaction.Kind != InteractionKind::Release)
				count("ticks", rule.Ticks);
			if (binding.Interaction.Kind == InteractionKind::Repeat)
				count("ticks between repeats", rule.IntervalTicks);
			if (binding.Interaction.Kind == InteractionKind::MultiTap) count("taps", rule.Count);
			if (ruled) change([rule](BindingDefinition &row) { row.Interaction = rule; });

			for (size_t at = 0; at < binding.Processors.size(); at++) {
				ImGui::PushID(static_cast<int>(200 + at));
				if (ImGui::SmallButton("x"))
					change([at](BindingDefinition &row) {
						row.Processors.erase(row.Processors.begin() + static_cast<ptrdiff_t>(at));
					});
				ImGui::SameLine();
				if (at > 0 && ImGui::SmallButton("up"))
					change([at](BindingDefinition &row) {
						std::swap(row.Processors[at], row.Processors[at - 1]);
					});
				if (at > 0) ImGui::SameLine();
				ImGui::TextUnformatted(std::string(Describe(binding.Processors[at].Kind)).c_str());
				ProcessorDefinition processor = binding.Processors[at];
				if (DrawProcessor(processor))
					change([at, processor](BindingDefinition &row) { row.Processors[at] = processor; });
				ImGui::PopID();
			}
			if (binding.Processors.size() < MAXIMUM_PROCESSORS) {
				ImGui::SetNextItemWidth(engine::ui::Scaled(150.0f));
				if (ImGui::BeginCombo("##processor", "+ processor")) {
					for (uint8_t kind = 0; kind < static_cast<uint8_t>(ProcessorKind::Count); kind++) {
						const auto each = static_cast<ProcessorKind>(kind);
						if (ImGui::Selectable(std::string(Describe(each)).c_str()))
							change([each](BindingDefinition &row) {
								row.Processors.push_back(FreshProcessor(each));
							});
					}
					ImGui::EndCombo();
				}
			}
			return edit;
		}

		Edited DrawAction(InputActionsPanel &panel) {
			const ActionDefinition *found = panel.Rows.FindAction(panel.Action);
			if (found == nullptr) {
				ImGui::TextDisabled("Pick an action, or add one.");
				return {};
			}
			const ActionDefinition &action = *found;
			Edited edit;
			const float width = engine::ui::Scaled(260.0f);
			const auto change = [&](std::function<void(ActionDefinition &)> how) {
				edit = OfAction("Change an input action", action.Name, std::move(how));
			};

			ImGui::SetNextItemWidth(width);
			if (auto name = DraftText(panel, "Name", action.Name + "/name", action.Name))
				edit =
					MapEdit{"Rename an input action", [from = action.Name, to = *name](MapDefinition &map) {
								return RenameAction(map, from, to);
							}};
			if (!action.Aliases.empty()) {
				std::string aliases;
				for (const std::string &alias : action.Aliases)
					aliases += (aliases.empty() ? "" : ", ") + alias;
				ImGui::SetNextItemWidth(width);
				ImGui::TextDisabled("before: %s", aliases.c_str());
			}
			ImGui::SetNextItemWidth(width);
			if (auto shown = DraftText(panel, "Display name", action.Name + "/display", action.DisplayName))
				change([value = *shown](ActionDefinition &row) { row.DisplayName = value; });
			ImGui::SetNextItemWidth(width);
			if (auto group = DraftText(panel, "Category", action.Name + "/category", action.Category))
				change([value = *group](ActionDefinition &row) { row.Category = value; });
			ImGui::SetNextItemWidth(width);
			if (auto kind = Choose("Type", action.Kind))
				change([value = *kind](ActionDefinition &row) { row.Kind = value; });
			ImGui::SetNextItemWidth(width);
			if (auto combine = Choose("Several bindings", action.Combine))
				change([value = *combine](ActionDefinition &row) { row.Combine = value; });
			ImGui::SetNextItemWidth(width);
			if (auto consume = Choose("Takes its controls", action.Consume))
				change([value = *consume](ActionDefinition &row) { row.Consume = value; });
			bool rebindable = action.Rebindable;
			if (ImGui::Checkbox("players may rebind it", &rebindable))
				change([rebindable](ActionDefinition &row) { row.Rebindable = rebindable; });
			ImGui::SameLine();
			bool toggleable = action.Toggleable;
			if (ImGui::Checkbox("players may toggle it", &toggleable))
				change([toggleable](ActionDefinition &row) { row.Toggleable = toggleable; });

			for (const ContextDefinition &context : panel.Rows.Contexts) {
				bool live = std::ranges::count(action.Contexts, context.Name) != 0;
				if (ImGui::Checkbox(("in " + context.Name).c_str(), &live))
					change([live, name = context.Name](ActionDefinition &row) {
						std::erase(row.Contexts, name);
						if (live) row.Contexts.push_back(name);
					});
			}

			for (size_t index = 0; index < action.Bindings.size(); index++) {
				const BindingDefinition &binding = action.Bindings[index];
				ImGui::PushID(static_cast<int>(index));
				const std::string title = binding.Id + ": " + BindingText(binding) + "###binding";
				const bool open = ImGui::CollapsingHeader(title.c_str());
				if (ImGui::BeginPopupContextItem()) {
					if (ImGui::Selectable("Remove binding"))
						change([index](ActionDefinition &row) {
							if (index < row.Bindings.size())
								row.Bindings.erase(row.Bindings.begin() + static_cast<ptrdiff_t>(index));
						});
					if (index > 0 && ImGui::Selectable("Move up"))
						change([index](ActionDefinition &row) {
							if (index < row.Bindings.size())
								std::swap(row.Bindings[index], row.Bindings[index - 1]);
						});
					ImGui::EndPopup();
				}
				if (open) {
					if (auto changed = DrawBinding(panel, action, index)) edit = std::move(changed);
				}
				ImGui::PopID();
			}
			if (action.Bindings.size() < MAXIMUM_BINDINGS_PER_ACTION) {
				ImGui::SetNextItemWidth(width);
				if (auto path = PickControl(panel, "Add a binding", {}, false); path && !path->empty())
					change([value = *path](ActionDefinition &row) {
						row.Bindings.emplace_back().Controls = {value};
					});
			}
			return edit;
		}

		void DrawConflicts(InputActionsPanel &panel) {
			ImGui::TextDisabled("With the engine's own map underneath. A hard one does both at one press.");
			const ConflictTable &cells = panel.ConflictCells;
			const int columns = static_cast<int>(cells.Schemes.size()) + 1;
			if (!cells.Contexts.empty() &&
				ImGui::BeginTable("##cells", columns, TABLE & ~ImGuiTableFlags_ScrollY)) {
				ImGui::TableSetupColumn("Hard / told apart");
				for (const std::string &scheme : cells.Schemes)
					ImGui::TableSetupColumn(scheme.empty() ? "no scheme" : scheme.c_str());
				ImGui::TableHeadersRow();
				for (size_t index = 0; index < cells.Cells.size(); index++) {
					if (index % cells.Schemes.size() == 0) {
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(cells.Contexts[index / cells.Schemes.size()].c_str());
					}
					ImGui::TableNextColumn();
					const auto [hard, soft] = cells.Cells[index];
					if (hard + soft == 0) continue;
					ImGui::PushID(static_cast<int>(index));
					ImGui::PushStyleColor(ImGuiCol_Text, hard > 0 ? WRONG : QUIET);
					const std::string text = std::to_string(hard) + " / " + std::to_string(soft);
					if (ImGui::Selectable(text.c_str(), panel.ConflictCell == index))
						panel.ConflictCell =
							panel.ConflictCell == index ? std::nullopt : std::optional<size_t>(index);
					ImGui::PopStyleColor();
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
			std::vector<size_t> shown;
			for (size_t index = 0; index < panel.Conflicts.size(); index++) {
				if (!panel.ConflictCell || std::ranges::count(cells.CellsOf[index], *panel.ConflictCell) != 0)
					shown.push_back(index);
			}
			if (!ImGui::BeginTable("##conflicts", 4, TABLE)) return;
			ImGui::TableSetupScrollFreeze(0, 1);
			for (const char *title : {"Control", "Action", "Other action", "Kind"})
				ImGui::TableSetupColumn(title);
			ImGui::TableHeadersRow();
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(shown.size()));
			while (clipper.Step()) {
				for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; line++) {
					const BindingConflict &row = panel.Conflicts[shown[static_cast<size_t>(line)]];
					ImGui::PushID(line);
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (ImGui::Selectable(row.Control.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
						const bool own = panel.Rows.FindAction(row.Action) != nullptr;
						panel.Action = own ? row.Action : row.OtherAction;
					}
					ImGui::TableNextColumn();
					ImGui::Text("%s %s", row.Action.c_str(), row.Binding.c_str());
					ImGui::TableNextColumn();
					ImGui::Text("%s %s", row.OtherAction.c_str(), row.OtherBinding.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(row.Hard ? WRONG : QUIET, row.Hard ? "hard" : "told apart");
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
		}

		// --- the running world -----------------------------------------------------

		// @param tests The bindings of an action that can be pressed from here.
		// @return The one that was picked.
		std::optional<BindingTest> DrawMonitor(
			const InputActionsPanel &panel,
			const std::function<std::vector<BindingTest>(const std::string &)> &tests
		) {
			std::optional<BindingTest> picked;
			for (const std::string &device : panel.Devices)
				ImGui::TextUnformatted(device.c_str());
			for (const std::string &context : panel.Contexts)
				ImGui::BulletText("%s", context.c_str());
			ImGui::TextDisabled("%s", panel.Counters.c_str());
			if (!ImGui::BeginTable("##monitor", 7, TABLE)) return picked;
			ImGui::TableSetupScrollFreeze(0, 1);
			for (const char *title : {"Action", "Type", "Value", "Phase", "Control", "Binding", ""})
				ImGui::TableSetupColumn(title);
			ImGui::TableHeadersRow();
			for (const ActionMonitorRow &row : panel.Actions) {
				ImGui::TableNextRow();
				if (!row.Live) ImGui::PushStyleColor(ImGuiCol_Text, QUIET);
				for (const std::string *cell :
					 {&row.Name, &row.Kind, &row.Value, &row.Phase, &row.Control, &row.Binding}) {
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(cell->c_str());
				}
				if (!row.Live) ImGui::PopStyleColor();
				ImGui::TableNextColumn();
				ImGui::PushID(row.Name.c_str());
				if (ImGui::SmallButton("test")) ImGui::OpenPopup("##test");
				if (ImGui::BeginPopup("##test")) {
					const std::vector<BindingTest> known = tests(row.Name);
					if (known.empty()) ImGui::TextDisabled("Nothing here can be pressed for you.");
					for (const BindingTest &test : known) {
						if (ImGui::Selectable(test.Label.c_str())) picked = test;
					}
					ImGui::EndPopup();
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
			return picked;
		}

		void DrawTrace(const InputActionsPanel &panel) {
			if (!panel.Trace.empty() && ImGui::BeginTable("##waits", 6, TABLE & ~ImGuiTableFlags_ScrollY)) {
				for (const char *title : {"Waited", "Events", "p50", "p95", "p99", "Worst"})
					ImGui::TableSetupColumn(title);
				ImGui::TableHeadersRow();
				for (const WaitRow &row : panel.Waits) {
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(row.Name.data(), row.Name.data() + row.Name.size());
					for (const std::string &cell : row.Cells) {
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(cell.c_str());
					}
				}
				ImGui::EndTable();
			}
			if (!ImGui::BeginTable("##trace", 7, TABLE)) return;
			ImGui::TableSetupScrollFreeze(0, 1);
			for (const char *title : {"Tick", "Control", "Event", "Value", "Player", "Went to", "Waited"})
				ImGui::TableSetupColumn(title);
			ImGui::TableHeadersRow();
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(panel.Trace.size()));
			while (clipper.Step()) {
				for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; line++) {
					const TraceRow &row = panel.Trace[static_cast<size_t>(line)];
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::Text("%llu", static_cast<unsigned long long>(row.Tick));
					for (const std::string *cell :
						 {&row.Control, &row.Event, &row.Value, &row.Player, &row.Route, &row.Waited}) {
						ImGui::TableNextColumn();
						ImGui::TextUnformatted(cell->c_str());
					}
				}
			}
			ImGui::EndTable();
		}

		// What the player changed, laid over the map without touching it. Answers a new
		// profile when somebody put a row back.
		std::optional<InputProfile> DrawProfile(const InputActionsPanel &panel) {
			std::optional<InputProfile> changed;
			if (panel.Changed.empty()) ImGui::TextDisabled("This player's bindings are the game's own.");
			if (ImGui::SmallButton("Reset everything")) changed = InputProfile{};
			if (!ImGui::BeginTable("##profile", 5, TABLE)) return changed;
			ImGui::TableSetupScrollFreeze(0, 1);
			for (const char *title : {"Action", "Binding", "Controls", "Only on", ""})
				ImGui::TableSetupColumn(title);
			ImGui::TableHeadersRow();
			for (size_t index = 0; index < panel.Changed.size(); index++) {
				const ChangedBinding &row = panel.Changed[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::TableNextRow();
				for (const std::string *text : {&row.Action, &row.Binding, &row.Controls, &row.Pad}) {
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(text->c_str());
				}
				ImGui::TableNextColumn();
				if (ImGui::SmallButton("reset")) {
					changed = panel.Profile;
					(void)changed->Reset(row.Action, row.Binding, row.Model);
					changed->Tidy();
				}
				if (!row.Problem.empty()) {
					ImGui::SameLine();
					ImGui::TextColored(WRONG, "%s", row.Problem.c_str());
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
			return changed;
		}
	}

	void Editor::DrawInputActions() {
		InputActionsPanel &panel = State->InputActionMaps;
		if (Universe == nullptr) return;
		const auto stopTracing = [&] {
			if (!panel.Tracing) return;
			if (Universe->NameOf(*panel.Tracing).IsValid())
				Universe->Enter(*panel.Tracing, [](Store &store) {
					if (InputActions *actions = ActionsOf(store); actions != nullptr)
						actions->SetTracing(false);
				});
			panel.Tracing.reset();
		};
		// Lets go of what a trace holds, when it does not end by itself.
		const auto stopPlayback = [&](std::string status) {
			if (!panel.Playback) return;
			const bool begun = panel.Playback->Next > 0;
			panel.Playback.reset();
			panel.Status = std::move(status);
			if (begun && Universe->NameOf(panel.TestWorld).IsValid())
				Universe->Enter(panel.TestWorld, [](Store &store) {
					engine::scene::EnsureAutomation(store).Cancel("the trace was stopped");
				});
		};
		if (!ShowInputActions) {
			stopTracing();
			panel.Test.reset();
			stopPlayback("");
			return;
		}
		// Asked for in an earlier frame. The played view has to have the input first, and
		// the click that asked took it away.
		if (panel.Test) {
			auto refusal = engine::scene::AutomationRefusal::NoHost;
			if (Universe->NameOf(panel.TestWorld).IsValid())
				Universe->Enter(panel.TestWorld, [&](Store &store) {
					refusal = QueueBindingTest(store, *panel.Test);
				});
			const bool taken = refusal == engine::scene::AutomationRefusal::None;
			if (taken || panel.TestFrames-- == 0) {
				panel.Status = taken ? "" : "not tested: " + std::string(engine::scene::Describe(refusal));
				panel.Test.reset();
			}
		}
		if (panel.Playback) {
			TracePlayback &playback = *panel.Playback;
			auto refusal = engine::scene::AutomationRefusal::NoHost;
			if (Universe->NameOf(panel.TestWorld).IsValid())
				Universe->Enter(panel.TestWorld, [&](Store &store) { refusal = FeedTrace(store, playback); });
			if (refusal != engine::scene::AutomationRefusal::None) {
				if (playback.Next > 0 || panel.TestFrames-- == 0)
					stopPlayback("trace stopped: " + std::string(engine::scene::Describe(refusal)));
			} else if (playback.Next >= playback.Steps.size()) {
				panel.Status = std::to_string(playback.Steps.size()) + " steps played";
				if (playback.LeftOut > 0)
					panel.Status += ", " + std::to_string(playback.LeftOut) + " left out";
				panel.Playback.reset();
			}
		}
		if (!BeginPanel("Input Actions", &ShowInputActions)) {
			ImGui::End();
			return;
		}
		const bool editable = Active.IsValid() && !IsReplicaWorld(Active) && Commands != nullptr;

		// --- read ---------------------------------------------------------------
		std::vector<std::pair<Entity, std::string>> maps;
		if (Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				for (const Entity instance : InputActionMaps(store))
					maps.emplace_back(instance, Describe(PathOf(store, instance)));
				if (std::ranges::find(maps, panel.Map, &std::pair<Entity, std::string>::first) == maps.end())
					panel.Map = maps.empty() ? NULL_ENTITY : maps.front().first;
				const auto text = engine::ecs::Components::Find(Name("scene.TextContent"));
				if (!text.IsValid()) return;
				store.Observe(text);
				const uint64_t version = store.ComponentChangeVersion(text);
				if (panel.Store == store.Identity() && panel.Read == panel.Map && panel.Version == version)
					return;
				panel.Store = store.Identity();
				panel.Read = panel.Map;
				panel.Version = version;
				panel.Conflicts.clear();
				panel.ConflictCells = {};
				panel.ConflictCell.reset();
				panel.Signature.clear();
				panel.Readable = panel.Map != NULL_ENTITY &&
								 ReadInputActionMap(store, panel.Map, panel.Rows, panel.Issues);
				if (!panel.Readable) {
					panel.Rows = {};
					return;
				}
				// A renamed action, here or by undo, stays the one that is picked.
				if (panel.Rows.FindAction(panel.Action) == nullptr) {
					for (const ActionDefinition &action : panel.Rows.Actions) {
						if (std::ranges::count(action.Aliases, panel.Action) != 0) panel.Action = action.Name;
					}
				}
				const std::array layers{DefaultMap(), panel.Rows};
				const MapDefinition merged = MergeMaps(layers);
				panel.Conflicts = FindConflicts(merged);
				panel.ConflictCells = ConflictTableOf(merged, panel.Conflicts);
				panel.Signature = SignatureOf(panel.Rows);
			});

		// --- the map's own controls ---------------------------------------------
		const auto selected = std::ranges::find(maps, panel.Map, &std::pair<Entity, std::string>::first);
		const bool held = selected != maps.end();
		const bool ready = editable && held && panel.Readable;
		Edited edit;
		bool openImport = false;
		bool openExport = false;
		bool openSaveTrace = false;
		bool openPlayTrace = false;
		ImGui::SetNextItemWidth(engine::ui::Scaled(240.0f));
		if (ImGui::BeginCombo("##map", held ? selected->second.c_str() : "no map")) {
			for (const auto &[instance, path] : maps) {
				ImGui::PushID(static_cast<int>(instance.Id));
				if (ImGui::Selectable(path.c_str(), instance == panel.Map)) panel.Map = instance;
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!editable);
		const bool create = ImGui::Button("New map");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!editable || !held);
		openImport = ImGui::Button("Import");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!held || !panel.Readable);
		openExport = ImGui::Button("Export");
		ImGui::EndDisabled();
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}
		// Copied, because picking one changes what is shown.
		for (const MapIssue &issue : std::vector(panel.Issues))
			Issue(panel, issue);

		// --- the running world --------------------------------------------------
		const WorldId viewed = ViewportWorld(FocusedViewport);
		const WorldId played = viewed.IsValid() ? viewed : Active;
		bool playing = false;
		std::vector<uint8_t> players;
		const auto refresh = [&](bool wanted) {
			if (!played.IsValid()) return;
			Universe->Enter(played, [&](Store &store) {
				const InputActions *actions = ActionsOf(std::as_const(store));
				playing = actions != nullptr;
				if (!playing || !wanted) return;
				for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++) {
					if (actions->Slot(slot) != nullptr) players.push_back(slot);
				}
				if (std::ranges::count(players, panel.Slot) == 0) panel.Slot = 0;
				const uint64_t version = MonitorVersion(*actions, panel.Slot);
				if (version == panel.Seen && played == panel.SeenWorld) return;
				panel.Seen = version;
				panel.SeenWorld = played;
				panel.Actions = ActionMonitorRows(*actions, panel.Slot);
				panel.Contexts = ActiveContextRows(*actions, panel.Slot);
				panel.Devices = DeviceRows(*actions);
				panel.Counters = CounterText(actions->Counters());
				panel.Trace = actions->Tracing() ? TraceRows(*actions, TRACE_ROWS) : std::vector<TraceRow>();
				panel.Waits = WaitRows(*actions);
				panel.Profile = actions->Slot(panel.Slot)->Profile;
				panel.Changed = ChangedBindings(*actions, panel.Slot);
			});
		};
		const auto live = [&]() {
			refresh(true);
			if (!playing) {
				ImGui::TextDisabled("Press Play and pick the client's view to see its players.");
				return false;
			}
			if (players.size() > 1) {
				ImGui::SetNextItemWidth(engine::ui::Scaled(110.0f));
				if (ImGui::BeginCombo("Player", std::to_string(panel.Slot + 1).c_str())) {
					for (const uint8_t slot : players) {
						if (ImGui::Selectable(std::to_string(slot + 1).c_str(), slot == panel.Slot))
							panel.Slot = slot;
					}
					ImGui::EndCombo();
				}
			}
			return true;
		};

		if (ImGui::BeginTabBar("##input-actions")) {
			if (ImGui::BeginTabItem("Map")) {
				ImGui::BeginDisabled(!ready);
				ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));
				(void)engine::ui::TextField("##filter", panel.Filter, "filter");
				ImGui::SameLine();
				if (ImGui::Button("Add action")) {
					const std::string name = FreeName("Action", [&](std::string_view taken) {
						return panel.Rows.FindAction(taken) != nullptr;
					});
					edit = {"Add an input action", [name](MapDefinition &map) {
								map.Actions.emplace_back().Name = name;
								return true;
							}};
					panel.Action = name;
				}
				ImGui::SameLine();
				if (ImGui::Button("Add context")) {
					const std::string name = FreeName("Context", [&](std::string_view taken) {
						return panel.Rows.FindContext(taken) != nullptr;
					});
					edit = {"Add an input context", [name](MapDefinition &map) {
								map.Contexts.emplace_back().Name = name;
								return true;
							}};
				}
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(160.0f));
				if (auto name = DraftText(panel, "Name", "map/name", panel.Rows.Name))
					edit = {"Rename an input action map", [value = *name](MapDefinition &map) {
								map.Name = value;
								return true;
							}};
				if (!panel.Signature.empty()) ImGui::SetItemTooltip("signature %s", panel.Signature.c_str());
				if (auto changed = DrawJoin(panel)) edit = std::move(changed);

				if (ImGui::BeginTable(
						"##split", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV
					)) {
					ImGui::TableNextColumn();
					const float height = ImGui::GetContentRegionAvail().y;
					if (auto changed = DrawActionTable(panel, height * 0.7f)) edit = std::move(changed);
					if (auto changed = DrawContextTable(panel)) edit = std::move(changed);
					ImGui::TableNextColumn();
					if (ImGui::BeginChild("##detail")) {
						if (auto changed = DrawAction(panel)) edit = std::move(changed);
					}
					ImGui::EndChild();
					ImGui::EndTable();
				}
				ImGui::EndDisabled();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Touch")) {
				ImGui::BeginDisabled(!ready);
				if (auto changed = DrawTouchLayout(panel)) edit = std::move(changed);
				ImGui::EndDisabled();
				ImGui::EndTabItem();
			}
			const std::string conflicts =
				"Conflicts " +
				std::to_string(std::ranges::count(panel.Conflicts, true, &BindingConflict::Hard)) +
				"###conflicts";
			if (ImGui::BeginTabItem(conflicts.c_str())) {
				DrawConflicts(panel);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Monitor")) {
				if (live()) {
					const auto tests = [&](const std::string &action) {
						std::vector<BindingTest> known;
						Universe->Enter(played, [&](Store &store) {
							known = BindingTestsOf(ActionsOf(store)->MapOf(panel.Slot), action);
						});
						return known;
					};
					if (auto test = DrawMonitor(panel, tests)) {
						stopPlayback("");
						panel.Test = std::move(test);
						panel.TestWorld = played;
						panel.TestFrames = TEST_WAIT_FRAMES;
						ImGui::SetWindowFocus(ViewportIdentity(FocusedViewport));
					}
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Trace")) {
				if (live()) {
					bool recording = panel.Tracing == played;
					if (ImGui::Checkbox("Record", &recording)) {
						stopTracing();
						if (recording) {
							Universe->Enter(played, [](Store &store) { ActionsOf(store)->SetTracing(true); });
							panel.Tracing = played;
						}
					}
					ImGui::SameLine();
					ImGui::BeginDisabled(panel.Trace.empty());
					openSaveTrace = ImGui::Button("Save");
					ImGui::EndDisabled();
					ImGui::SetItemTooltip("Holds every key the game heard, but none the interface took");
					ImGui::SameLine();
					if (panel.Playback) {
						if (ImGui::Button("Stop")) stopPlayback("trace stopped");
					} else {
						openPlayTrace = ImGui::Button("Play a file");
					}
					DrawTrace(panel);
				}
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Profile")) {
				if (live()) {
					if (auto profile = DrawProfile(panel))
						Universe->Enter(played, [&](Store &store) {
							InputActions &actions = *ActionsOf(store);
							const auto keep = [&] {
								if (State->InputProfiles == nullptr) return;
								State->InputProfiles->Follow(
									store.Identity(), actions, engine::core::Clock::Seconds()
								);
							};
							// Before as well: a player nobody has driven yet has not had
							// the file read.
							keep();
							(void)actions.SetProfile(panel.Slot, std::move(*profile));
							keep();
						});
				}
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}

		// --- files --------------------------------------------------------------
		std::vector<MapIssue> issues;
		if (openImport) ImGui::OpenPopup("Import an action map");
		if (openExport) ImGui::OpenPopup("Export an action map");
		bool replace = false;
		if (engine::ui::FilePrompt("Import an action map", panel.FilePath, "Import", {".json"}, true)) {
			MapDefinition read;
			if (ReadInputActionFile(panel.FilePath, read, issues)) {
				edit = {"Import an input action map", [read](MapDefinition &map) {
							map = read;
							return true;
						}};
				replace = true;
			} else {
				panel.Status = issues.front().Where + " " + issues.front().Message;
			}
		}
		if (engine::ui::FilePrompt("Export an action map", panel.FilePath, "Export", {".json"}, false)) {
			std::string error;
			panel.Status = WriteInputActionFile(panel.FilePath, panel.Rows, error)
							   ? std::to_string(panel.Rows.Actions.size()) + " actions exported"
							   : error;
		}

		if (openSaveTrace) ImGui::OpenPopup("Save an input trace");
		if (openPlayTrace) ImGui::OpenPopup("Play an input trace");
		if (engine::ui::FilePrompt("Save an input trace", panel.TracePath, "Save", {".json"}, false) &&
			playing) {
			InputTrace trace;
			Universe->Enter(played, [&](Store &store) {
				trace = CaptureTrace(*ActionsOf(store), panel.Slot);
			});
			std::string error;
			panel.Status = WritePickedFile(panel.TracePath, WriteTrace(trace), error)
							   ? std::to_string(trace.Steps.size()) + " steps saved"
							   : error;
		}
		if (engine::ui::FilePrompt("Play an input trace", panel.TracePath, "Play", {".json"}, true) &&
			playing) {
			std::vector<MapIssue> wrong;
			const auto text = ReadPickedFile(panel.TracePath, MAXIMUM_MAP_BYTES, wrong);
			const auto trace = text ? ParseTrace(*text, wrong) : std::nullopt;
			if (!trace) {
				panel.Status = wrong.front().Where + " " + wrong.front().Message;
			} else {
				bool same = false;
				Universe->Enter(played, [&](Store &store) {
					same = SignatureOf(ActionsOf(store)->Map()) == trace->Map;
				});
				panel.Playback = PlaybackOf(*trace);
				panel.Status = same ? "playing" : "playing, on a map that has changed since";
				panel.TestWorld = played;
				panel.TestFrames = TEST_WAIT_FRAMES;
				ImGui::SetWindowFocus(ViewportIdentity(FocusedViewport));
			}
		}

		// --- write --------------------------------------------------------------
		if ((create || edit) && editable) {
			const std::string description = create ? "Create an input action map" : edit->Description;
			const auto recording = Commands->TryBeginRecording(description);
			bool changed = false;
			if (recording) {
				Universe->Enter(Active, [&](Store &store) {
					if (create) {
						const Entity instance = CreateInputActionMap(store, Active, *Commands);
						changed = instance != NULL_ENTITY;
						if (changed) panel.Map = instance;
						return;
					}
					changed = EditInputActionMap(
						store, Active, panel.Map, *Commands, description, edit->Apply, issues, replace
					);
				});
				FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
			}
			if (changed) MarkModified();
			panel.Status = changed			 ? std::string()
						   : !recording		 ? "finish the active edit first"
						   : !issues.empty() ? issues.front().Where + " " + issues.front().Message
											 : "nothing changed";
		}
		ImGui::End();
	}
}
