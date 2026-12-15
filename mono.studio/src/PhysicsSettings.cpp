// The Physics Settings panel: what a world's parts collide with and what their
// contacts feel like.
//
// The panel draws from a copy of the world's tables and every change is returned
// from the drawing as one `PhysicsTableEdit`, applied once the world is entered
// to write.

#include "PhysicsSettings.hpp"

#include "EditorState.hpp"

#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/ContactResponse.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <imgui.h>
#include <optional>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::Store;
		using engine::scene::CombineMode;
		using engine::scene::CombineRule;
		using engine::scene::ContactMatch;
		using engine::scene::ContactRule;
		using engine::scene::SurfaceProperties;
		using engine::scene::SurfaceTable;
		using engine::spatial::CollisionGroups;

		// One change to a world's tables. `Apply` answers why it was refused, or
		// an empty string.
		struct PhysicsTableEdit {
			std::string Description;
			std::function<std::string(Store &)> Apply;
		};

		std::string Refusal(engine::scene::CollisionGroupStatus status) {
			return status == engine::scene::CollisionGroupStatus::Ok ? std::string{}
																	 : std::string(Describe(status));
		}

		// A name in a row. Answers the new one when somebody finished changing it.
		std::optional<std::string> NameCell(PhysicsSettingsPanel &panel, int row, std::string_view name) {
			const bool editing = panel.DraftRow == row;
			std::string shown = editing ? panel.Draft : std::string(name);
			ImGui::SetNextItemWidth(-1.0f);
			(void)engine::ui::TextField("##name", shown);
			const bool active = ImGui::IsItemActive();
			const bool finished = ImGui::IsItemDeactivatedAfterEdit();
			if (active) {
				panel.DraftRow = row;
				panel.Draft = shown;
			} else if (editing) {
				panel.DraftRow = -1;
			}
			return finished && shown != name ? std::optional(std::move(shown)) : std::nullopt;
		}

		// Renames a group, and the contact rules that name it.
		std::string RenameGroup(Store &store, Name from, const std::string &to) {
			const auto status = engine::scene::RenameCollisionGroup(store, from.Text(), to);
			if (status != engine::scene::CollisionGroupStatus::Ok) return Refusal(status);
			const auto *held = store.Resource<engine::scene::SurfaceTable>();
			if (held == nullptr) return {};
			engine::scene::SurfaceTable surfaces = *held;
			for (ContactRule &rule : surfaces.Rules) {
				if (rule.Match != ContactMatch::Group) continue;
				if (rule.First == from) rule.First = Name(to);
				if (rule.Second == from) rule.Second = Name(to);
			}
			if (surfaces != *held) store.SetResource(surfaces);
			return {};
		}

		std::optional<PhysicsTableEdit>
		DrawCollisionGroups(PhysicsSettingsPanel &panel, const CollisionGroups &groups) {
			std::optional<PhysicsTableEdit> edit;
			const std::vector<Name> names = groups.Names();

			ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
			(void)engine::ui::TextField("##new-group", panel.NewGroup, "new group");
			const bool entered = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter);
			ImGui::SameLine();
			const bool full = names.size() >= engine::spatial::LayerMask::LAYER_COUNT;
			ImGui::BeginDisabled(full || panel.NewGroup.empty());
			if ((ImGui::Button("Add") || entered) && !full && !panel.NewGroup.empty()) {
				const std::string name = std::exchange(panel.NewGroup, {});
				if (name.size() <= engine::scene::MAXIMUM_COLLISION_GROUP_NAME &&
					groups.IndexOf(Name(name)) != engine::spatial::NO_GROUP)
					panel.Status = Refusal(engine::scene::CollisionGroupStatus::Taken);
				else
					edit = {"Add collision group " + name, [name](Store &store) {
								return Refusal(engine::scene::RegisterCollisionGroup(store, name));
							}};
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			ImGui::Text("%zu of %zu", names.size(), size_t(engine::spatial::LayerMask::LAYER_COUNT));

			constexpr int FIXED = 3;
			const int columns = FIXED + static_cast<int>(names.size());
			if (!ImGui::BeginTable(
					"##collision-groups",
					columns,
					ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX |
						ImGuiTableFlags_ScrollY | ImGuiTableFlags_HighlightHoveredColumn
				))
				return edit;
			ImGui::TableSetupScrollFreeze(1, 2);
			ImGui::TableSetupColumn("Group", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(160.0f));
			ImGui::TableSetupColumn("Parts", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(50.0f));
			ImGui::TableSetupColumn("##remove");
			for (const Name name : names)
				ImGui::TableSetupColumn(
					std::string(name.Text()).c_str(),
					ImGuiTableColumnFlags_AngledHeader | ImGuiTableColumnFlags_WidthFixed
				);
			ImGui::TableAngledHeadersRow();
			ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
			for (int column = 0; column < 2; column++)
				if (ImGui::TableSetColumnIndex(column)) ImGui::TableHeader(ImGui::TableGetColumnName(column));

			for (size_t row = 0; row < names.size(); row++) {
				const Name group = names[row];
				const bool reserved = group.Text() == CollisionGroups::DEFAULT;
				ImGui::PushID(static_cast<int>(row));
				ImGui::TableNextRow();
				if (ImGui::TableSetColumnIndex(0)) {
					if (reserved) {
						ImGui::AlignTextToFramePadding();
						ImGui::TextUnformatted(group.Text().data());
					} else if (auto renamed = NameCell(panel, static_cast<int>(row), group.Text())) {
						edit = {
							"Rename collision group " + std::string(group.Text()),
							[group, to = *renamed](Store &store) { return RenameGroup(store, group, to); }
						};
					}
				}
				if (ImGui::TableSetColumnIndex(1)) {
					const auto members = panel.Members.find(group);
					ImGui::AlignTextToFramePadding();
					ImGui::Text("%zu", members == panel.Members.end() ? size_t(0) : members->second);
				}
				if (ImGui::TableSetColumnIndex(2) && !reserved) {
					if (ImGui::Button("x"))
						edit = {"Remove collision group " + std::string(group.Text()), [group](Store &store) {
									return Refusal(engine::scene::RemoveCollisionGroup(store, group.Text()));
								}};
					ImGui::SetItemTooltip("Remove. Its parts move to Default.");
				}
				for (size_t column = 0; column < names.size(); column++) {
					if (!ImGui::TableSetColumnIndex(FIXED + static_cast<int>(column))) continue;
					const Name other = names[column];
					bool collides = groups.Collidable(group, other);
					ImGui::PushID(static_cast<int>(column));
					if (ImGui::Checkbox("##collides", &collides))
						edit = {
							std::string(collides ? "Collide " : "Separate ") + std::string(group.Text()) +
								" and " + std::string(other.Text()),
							[group, other, collides](Store &store) {
								return Refusal(
									engine::scene::SetCollisionGroupsCollidable(
										store, group.Text(), other.Text(), collides
									)
								);
							}
						};
					ImGui::SetItemTooltip("%s and %s", group.Text().data(), other.Text().data());
					ImGui::PopID();
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
			return edit;
		}

		// Changes one rule where it stands, since of two rules naming one side the
		// earlier wins. Refused when another rule already has the pair.
		std::string ReplaceRule(SurfaceTable &table, const ContactRule &before, const ContactRule &after) {
			const auto held = std::ranges::find(table.Rules, before);
			if (held == table.Rules.end()) return "it is already gone";
			const size_t place = static_cast<size_t>(held - table.Rules.begin());
			table.Rules.erase(held);
			const size_t others = table.Rules.size();
			if (!table.SetRule(after)) return "a one-way rule needs two different names";
			if (table.Rules.size() == others) return "another rule already has that pair";
			std::rotate(
				table.Rules.begin() + static_cast<ptrdiff_t>(place), table.Rules.end() - 1, table.Rules.end()
			);
			return {};
		}

		// A number that reaches the world once, when the drag or the typing ends.
		std::optional<float> NumberCell(
			PhysicsSettingsPanel &panel, const char *id, float value, float speed, float low, float high
		) {
			const ImGuiID widget = ImGui::GetID(id);
			float shown = panel.DragId == widget ? panel.DragValue : value;
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::DragFloat(id, &shown, speed, low, high, "%.3g", ImGuiSliderFlags_AlwaysClamp);
			if (ImGui::IsItemActive()) {
				panel.DragId = widget;
				panel.DragValue = shown;
				return std::nullopt;
			}
			if (panel.DragId != widget) return std::nullopt;
			panel.DragId = 0;
			return shown != value ? std::optional(shown) : std::nullopt;
		}

		// A number that may be absent, as a checkbox before it.
		std::optional<std::optional<float>> OptionalCell(
			PhysicsSettingsPanel &panel, const char *id, std::optional<float> value, float start, float high
		) {
			ImGui::PushID(id);
			std::optional<std::optional<float>> changed;
			bool held = value.has_value();
			if (ImGui::Checkbox("##set", &held)) changed = held ? std::optional(start) : std::nullopt;
			if (value) {
				ImGui::SameLine();
				if (const auto number = NumberCell(panel, "##value", *value, 0.005f, 0.0f, high))
					changed = std::optional(*number);
			}
			ImGui::PopID();
			return changed;
		}

		std::optional<CombineRule> CombineCell(const char *id, const CombineRule &rule) {
			std::optional<CombineRule> changed;
			ImGui::PushID(id);
			ImGui::SetNextItemWidth(engine::ui::Scaled(130.0f));
			if (ImGui::BeginCombo("##mode", Describe(rule.Mode).data())) {
				for (uint8_t mode = 0; mode < engine::scene::COMBINE_MODE_COUNT; mode++) {
					const auto option = static_cast<CombineMode>(mode);
					if (ImGui::Selectable(Describe(option).data(), option == rule.Mode))
						changed = CombineRule{option, rule.Priority};
				}
				ImGui::EndCombo();
			}
			ImGui::SameLine();
			int priority = rule.Priority;
			ImGui::SetNextItemWidth(engine::ui::Scaled(36.0f));
			ImGui::InputInt("##priority", &priority, 0);
			ImGui::SetItemTooltip("Priority. The surface with the higher one decides the mode.");
			if (ImGui::IsItemDeactivatedAfterEdit() && priority >= 0 && priority <= 255 &&
				priority != rule.Priority)
				changed = CombineRule{rule.Mode, static_cast<uint8_t>(priority)};
			ImGui::PopID();
			return changed;
		}

		// Replaces the world's surfaces and rules with `change` applied to a copy.
		PhysicsTableEdit
		SurfaceEdit(std::string description, std::function<std::string(SurfaceTable &)> change) {
			return {std::move(description), [change = std::move(change)](Store &store) -> std::string {
						const auto *held = store.Resource<SurfaceTable>();
						SurfaceTable table = held == nullptr ? SurfaceTable{} : *held;
						std::string refused = change(table);
						if (refused.empty()) store.SetResource(table);
						return refused;
					}};
		}

		constexpr const char *OUT_OF_RANGE = "that value is out of range";

		std::optional<PhysicsTableEdit>
		DrawSurfaces(PhysicsSettingsPanel &panel, const SurfaceTable &surfaces) {
			std::optional<PhysicsTableEdit> edit;
			const auto add = [&](const std::string &name) {
				if (surfaces.Find(Name(name)) != nullptr) {
					panel.Status = "another surface already has that name";
					return;
				}
				edit = SurfaceEdit("Add surface " + name, [name](SurfaceTable &table) {
					return table.Set(Name(name), {}) ? std::string{}
													 : std::string("the world holds no more surfaces");
				});
			};
			ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
			(void)engine::ui::TextField("##new-surface", panel.NewSurface, "new surface");
			const bool entered = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter);
			const bool named = !panel.NewSurface.empty() &&
							   panel.NewSurface.size() <= engine::scene::MAXIMUM_COLLISION_GROUP_NAME;
			ImGui::SameLine();
			ImGui::BeginDisabled(!named);
			if ((ImGui::Button("Add") || entered) && named) add(std::exchange(panel.NewSurface, {}));
			ImGui::EndDisabled();

			// Materials parts name that nobody gave a row to.
			std::vector<Name> missing;
			for (const auto &[material, parts] : panel.Materials)
				if (material.IsValid() && surfaces.Find(material) == nullptr) missing.push_back(material);
			std::ranges::sort(missing, {}, [](Name name) { return name.Text(); });
			if (!missing.empty()) {
				ImGui::SameLine();
				ImGui::SetNextItemWidth(engine::ui::Scaled(200.0f));
				const std::string label = std::to_string(missing.size()) + " used without a row";
				if (ImGui::BeginCombo("##missing", label.c_str())) {
					for (const Name material : missing)
						if (ImGui::Selectable(material.Text().data())) add(std::string(material.Text()));
					ImGui::EndCombo();
				}
			}
			ImGui::SameLine();
			ImGui::Text("%zu of %zu", surfaces.Count(), SurfaceTable::MAXIMUM_ROWS);

			constexpr int COLUMNS = 13;
			if (!ImGui::BeginTable(
					"##surfaces",
					COLUMNS,
					ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX |
						ImGuiTableFlags_ScrollY
				))
				return edit;
			ImGui::TableSetupScrollFreeze(1, 1);
			const auto column = [](const char *name, float width) {
				ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(width));
			};
			column("Surface", 130.0f);
			column("Parts", 40.0f);
			column("Friction", 60.0f);
			column("Static friction", 115.0f);
			column("Restitution", 80.0f);
			column("Rolling", 60.0f);
			column("Friction combine", 180.0f);
			column("Restitution combine", 180.0f);
			column("Rolling combine", 180.0f);
			column("Belt X", 50.0f);
			column("Belt Y", 50.0f);
			column("Belt Z", 50.0f);
			column("##remove", 24.0f);
			ImGui::TableHeadersRow();

			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(surfaces.Rows.size()));
			while (clipper.Step()) {
				for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; line++) {
					const size_t row = static_cast<size_t>(line);
					const Name material = surfaces.Rows[row].Material;
					SurfaceProperties shown = surfaces.Rows[row].Properties;
					bool changed = false;
					const auto take = [&](auto &field, const auto &value) {
						if (!value) return;
						field = *value;
						changed = true;
					};
					ImGui::PushID(line);
					ImGui::TableNextRow();
					if (ImGui::TableSetColumnIndex(0))
						if (const auto renamed = NameCell(panel, line, material.Text()))
							edit = SurfaceEdit(
								"Rename surface " + std::string(material.Text()),
								[material, to = *renamed](SurfaceTable &table) -> std::string {
									if (to.empty() || to.size() > engine::scene::MAXIMUM_COLLISION_GROUP_NAME)
										return "a surface name must hold 1 to 100 characters";
									if (table.Find(Name(to)) != nullptr)
										return "another surface already has that name";
									for (auto &held : table.Rows)
										if (held.Material == material) held.Material = Name(to);
									for (ContactRule &rule : table.Rules) {
										if (rule.Match != ContactMatch::Material) continue;
										if (rule.First == material) rule.First = Name(to);
										if (rule.Second == material) rule.Second = Name(to);
									}
									return {};
								}
							);
					if (ImGui::TableSetColumnIndex(1)) {
						const auto parts = panel.Materials.find(material);
						ImGui::AlignTextToFramePadding();
						ImGui::Text("%zu", parts == panel.Materials.end() ? size_t(0) : parts->second);
					}
					using engine::scene::MAXIMUM_FRICTION;
					if (ImGui::TableSetColumnIndex(2))
						take(
							shown.Friction,
							NumberCell(panel, "##friction", shown.Friction, 0.005f, 0.0f, MAXIMUM_FRICTION)
						);
					if (ImGui::TableSetColumnIndex(3))
						take(
							shown.StaticFriction,
							OptionalCell(
								panel, "##static", shown.StaticFriction, shown.Friction, MAXIMUM_FRICTION
							)
						);
					if (ImGui::TableSetColumnIndex(4))
						take(
							shown.Restitution,
							NumberCell(panel, "##restitution", shown.Restitution, 0.005f, 0.0f, 1.0f)
						);
					if (ImGui::TableSetColumnIndex(5))
						take(
							shown.RollingResistance,
							NumberCell(
								panel,
								"##rolling",
								shown.RollingResistance,
								0.001f,
								0.0f,
								engine::scene::MAXIMUM_ROLLING_RESISTANCE
							)
						);
					if (ImGui::TableSetColumnIndex(6))
						take(shown.FrictionCombine, CombineCell("friction", shown.FrictionCombine));
					if (ImGui::TableSetColumnIndex(7))
						take(shown.RestitutionCombine, CombineCell("restitution", shown.RestitutionCombine));
					if (ImGui::TableSetColumnIndex(8))
						take(shown.RollingCombine, CombineCell("rolling", shown.RollingCombine));
					const auto belt = [&](int at, const char *id, float &axis) {
						const float limit = engine::scene::MAXIMUM_SURFACE_SPEED;
						if (ImGui::TableSetColumnIndex(at))
							take(axis, NumberCell(panel, id, axis, 0.05f, -limit, limit));
					};
					belt(9, "##x", shown.SurfaceVelocity.X);
					belt(10, "##y", shown.SurfaceVelocity.Y);
					belt(11, "##z", shown.SurfaceVelocity.Z);
					if (changed)
						edit = SurfaceEdit(
							"Edit surface " + std::string(material.Text()),
							[material, shown](SurfaceTable &table) {
								return table.Set(material, shown) ? std::string{} : std::string(OUT_OF_RANGE);
							}
						);
					if (ImGui::TableSetColumnIndex(12) && ImGui::Button("x"))
						edit = SurfaceEdit(
							"Remove surface " + std::string(material.Text()),
							[material](SurfaceTable &table) {
								return table.Remove(material) ? std::string{}
															  : std::string("it is already gone");
							}
						);
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
			return edit;
		}

		// A combo of `names`, with an invalid name as "anything" when allowed.
		std::optional<Name>
		NameCombo(const char *id, Name current, const std::vector<Name> &names, const char *anything) {
			std::optional<Name> chosen;
			const bool known = !current.IsValid() || std::ranges::find(names, current) != names.end();
			if (!known) ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::ErrorColour());
			ImGui::SetNextItemWidth(-1.0f);
			const bool open = ImGui::BeginCombo(
				id, current.IsValid() ? current.Text().data() : (anything == nullptr ? "" : anything)
			);
			if (!known) ImGui::PopStyleColor();
			if (!open) return chosen;
			if (anything != nullptr && ImGui::Selectable(anything, !current.IsValid())) chosen = Name{};
			for (const Name name : names)
				if (ImGui::Selectable(name.Text().data(), name == current)) chosen = name;
			ImGui::EndCombo();
			return chosen == current ? std::nullopt : chosen;
		}

		// What two sides agree on, through the same compiled rules a contact uses.
		void DrawPairAnswer(
			PhysicsSettingsPanel &panel,
			const WorldPhysicsTables &tables,
			const std::vector<Name> &materials,
			const std::vector<Name> &groups
		) {
			for (int side = 0; side < 2; side++) {
				ImGui::PushID(side);
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(side == 0 ? "Pair" : "with");
				ImGui::SameLine();
				ImGui::BeginChild("##material", ImVec2(engine::ui::Scaled(130.0f), ImGui::GetFrameHeight()));
				if (const auto name =
						NameCombo("##combo", panel.PairMaterial[side], materials, "no material"))
					panel.PairMaterial[side] = *name;
				ImGui::EndChild();
				ImGui::SameLine();
				ImGui::BeginChild("##group", ImVec2(engine::ui::Scaled(130.0f), ImGui::GetFrameHeight()));
				const Name group = groups.empty() ? Name{} : groups.front();
				if (std::ranges::find(groups, panel.PairGroup[side]) == groups.end())
					panel.PairGroup[side] = group;
				if (const auto name = NameCombo("##combo", panel.PairGroup[side], groups, nullptr))
					panel.PairGroup[side] = *name;
				ImGui::EndChild();
				ImGui::SameLine();
				ImGui::PopID();
			}

			if (!tables.Groups.Collidable(panel.PairGroup[0], panel.PairGroup[1])) {
				ImGui::TextUnformatted("never meet: their groups are apart");
				return;
			}
			engine::physics::CompiledContactRules rules;
			rules.Compile(tables.Surfaces);
			engine::physics::ContactSurface sides[2];
			for (int side = 0; side < 2; side++) {
				engine::physics::ContactSurface &surface = sides[side];
				surface.Material = panel.PairMaterial[side];
				surface.Group = panel.PairGroup[side];
				const auto *row = rules.FindRow(surface.Material);
				if (row == nullptr) continue;
				const SurfaceProperties &properties = row->Properties;
				surface.DynamicFriction = properties.Friction;
				surface.StaticFriction =
					std::max(properties.Friction, properties.StaticFriction.value_or(properties.Friction));
				surface.Restitution = properties.Restitution;
				surface.RollingResistance = properties.RollingResistance;
				surface.FrictionCombine = properties.FrictionCombine;
				surface.RestitutionCombine = properties.RestitutionCombine;
				surface.RollingCombine = properties.RollingCombine;
				surface.TextOrder = row->TextOrder;
			}
			auto answer =
				engine::physics::CombineSurfaces(sides[0], sides[1], engine::core::Vector3{0.0f, 1.0f, 0.0f});
			const ContactRule *rule = rules.Find(sides[0], sides[1]);
			if (rule != nullptr) {
				if (!rule->Enabled) {
					ImGui::TextUnformatted("pass through: a rule switches the pair off");
					return;
				}
				if (rule->Friction) answer.StaticFriction = answer.DynamicFriction = *rule->Friction;
				answer.Restitution = rule->Restitution.value_or(answer.Restitution);
			}
			ImGui::Text(
				"friction %.3g, static %.3g, restitution %.3g, rolling %.3g%s%s",
				static_cast<double>(answer.DynamicFriction),
				static_cast<double>(answer.StaticFriction),
				static_cast<double>(answer.Restitution),
				static_cast<double>(answer.RollingResistance),
				rule != nullptr ? ", by rule" : "",
				rule != nullptr && rule->OneWay ? ", one way" : ""
			);
		}

		std::optional<PhysicsTableEdit>
		DrawContactRules(PhysicsSettingsPanel &panel, const WorldPhysicsTables &tables) {
			std::optional<PhysicsTableEdit> edit;
			const std::vector<ContactRule> &rules = tables.Surfaces.Rules;
			const std::vector<Name> groups = tables.Groups.Names();
			std::vector<Name> materials;
			for (const engine::scene::SurfaceRow &row : tables.Surfaces.Rows)
				materials.push_back(row.Material);
			for (const auto &[material, parts] : panel.Materials)
				if (material.IsValid() && tables.Surfaces.Find(material) == nullptr)
					materials.push_back(material);
			std::ranges::sort(materials, {}, [](Name name) { return name.Text(); });

			// The first pair no rule answers yet, so a new row never replaces one.
			const auto add = [&](ContactMatch match, const std::vector<Name> &names) {
				const auto taken = [&](Name first, Name second) {
					return std::ranges::any_of(rules, [&](const ContactRule &rule) {
						return rule.Match == match && ((rule.First == first && rule.Second == second) ||
													   (rule.First == second && rule.Second == first));
					});
				};
				for (const Name second : names) {
					if (taken(Name{}, second)) continue;
					edit = SurfaceEdit("Add contact rule", [match, second](SurfaceTable &table) {
						ContactRule rule;
						rule.Match = match;
						rule.Second = second;
						return table.SetRule(rule) ? std::string{}
												   : std::string("the world holds no more contact rules");
					});
					return;
				}
				panel.Status = names.empty() ? "add a surface first" : "every name already has a rule";
			};
			if (ImGui::Button("Add material rule")) add(ContactMatch::Material, materials);
			ImGui::SameLine();
			if (ImGui::Button("Add group rule")) add(ContactMatch::Group, groups);
			ImGui::SameLine();
			ImGui::Text("%zu of %zu", rules.size(), SurfaceTable::MAXIMUM_RULES);
			DrawPairAnswer(panel, tables, materials, groups);

			if (!ImGui::BeginTable(
					"##contact-rules",
					8,
					ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
						ImGuiTableFlags_SizingStretchProp
				))
				return edit;
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("Between", 0, 0.6f);
			ImGui::TableSetupColumn("First", 0, 1.2f);
			ImGui::TableSetupColumn("Second", 0, 1.2f);
			ImGui::TableSetupColumn("Friction", 0, 0.8f);
			ImGui::TableSetupColumn("Restitution", 0, 0.8f);
			ImGui::TableSetupColumn("Solid", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupColumn("One way", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(24.0f));
			ImGui::TableHeadersRow();

			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(rules.size()));
			while (clipper.Step()) {
				for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; line++) {
					const size_t row = static_cast<size_t>(line);
					const ContactRule before = rules[row];
					ContactRule shown = before;
					const std::vector<Name> &names = shown.Match == ContactMatch::Group ? groups : materials;
					ImGui::PushID(line);
					ImGui::TableNextRow();
					if (ImGui::TableSetColumnIndex(0)) {
						ImGui::AlignTextToFramePadding();
						ImGui::TextUnformatted(shown.Match == ContactMatch::Group ? "groups" : "materials");
					}
					if (ImGui::TableSetColumnIndex(1))
						if (const auto name = NameCombo("##first", shown.First, names, "anything"))
							shown.First = *name;
					if (ImGui::TableSetColumnIndex(2))
						if (const auto name = NameCombo("##second", shown.Second, names, nullptr))
							shown.Second = *name;
					if (ImGui::TableSetColumnIndex(3))
						if (const auto value = OptionalCell(
								panel, "##friction", shown.Friction, 0.5f, engine::scene::MAXIMUM_FRICTION
							))
							shown.Friction = *value;
					if (ImGui::TableSetColumnIndex(4))
						if (const auto value =
								OptionalCell(panel, "##restitution", shown.Restitution, 0.0f, 1.0f))
							shown.Restitution = *value;
					if (ImGui::TableSetColumnIndex(5)) ImGui::Checkbox("##enabled", &shown.Enabled);
					if (ImGui::TableSetColumnIndex(6)) {
						ImGui::Checkbox("##one-way", &shown.OneWay);
						ImGui::SetItemTooltip("Second is solid only for a First that comes from above it.");
					}
					if (shown != before)
						edit = SurfaceEdit("Edit contact rule", [before, shown](SurfaceTable &table) {
							return ReplaceRule(table, before, shown);
						});
					if (ImGui::TableSetColumnIndex(7) && ImGui::Button("x"))
						edit = SurfaceEdit("Remove contact rule", [before](SurfaceTable &table) {
							return table.RemoveRule(before.Match, before.First, before.Second)
									   ? std::string{}
									   : std::string("it is already gone");
						});
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
			return edit;
		}

		void CountMembers(Store &store, PhysicsSettingsPanel &panel) {
			using engine::ecs::Components;
			const uint64_t version =
				store.ComponentMutationVersion(Components::Of<engine::scene::Collider>()) +
				store.ComponentMutationVersion(Components::Of<engine::scene::Surface>()) +
				store.LayoutRevision();
			if (panel.Store == store.Identity() && panel.Version == version) return;
			panel.Store = store.Identity();
			panel.Version = version;
			panel.Members.clear();
			store.Each<const engine::scene::Collider>([&](Entity, const engine::scene::Collider &held) {
				panel.Members[engine::scene::CollisionGroupOf(store, held)]++;
			});
			panel.Materials.clear();
			store.Each<const engine::scene::Surface>([&](Entity, const engine::scene::Surface &held) {
				panel.Materials[held.Material]++;
			});
		}
	}

	void Editor::DrawPhysicsSettings() {
		if (!ShowPhysicsSettings || Universe == nullptr) return;
		ImGui::SetNextWindowSize(ImVec2(760.0f, 420.0f), ImGuiCond_FirstUseEver);
		if (!BeginPanel("Physics Settings", &ShowPhysicsSettings)) {
			ImGui::End();
			return;
		}
		PhysicsSettingsPanel &panel = State->PhysicsSettings;
		if (!Active.IsValid()) {
			ImGui::TextUnformatted("no active world");
			ImGui::End();
			return;
		}
		const bool editable = !IsReplicaWorld(Active) && Commands != nullptr;

		WorldPhysicsTables tables;
		Universe->Enter(Active, [&](Store &store) {
			tables = WorldPhysicsTables::Of(store);
			CountMembers(store, panel);
		});

		std::optional<PhysicsTableEdit> edit;
		if (!editable) ImGui::TextUnformatted("set by the server");
		if (!panel.Status.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::ErrorColour());
			ImGui::TextUnformatted(panel.Status.c_str());
			ImGui::PopStyleColor();
		}
		ImGui::BeginDisabled(!editable);
		if (ImGui::BeginTabBar("##physics")) {
			const auto tab = [&](const char *name, const auto &draw) {
				if (!ImGui::BeginTabItem(name)) return;
				// A name half typed in one tab is not a row of the next.
				if (ImGui::IsWindowAppearing() || ImGui::IsItemActivated()) panel.DraftRow = -1;
				edit = draw();
				ImGui::EndTabItem();
			};
			tab("Collision Groups", [&] { return DrawCollisionGroups(panel, tables.Groups); });
			tab("Surfaces", [&] { return DrawSurfaces(panel, tables.Surfaces); });
			tab("Contact Rules", [&] { return DrawContactRules(panel, tables); });
			ImGui::EndTabBar();
		}
		ImGui::EndDisabled();
		ImGui::End();

		if (!edit || !editable) return;
		bool changed = false;
		Universe->Enter(Active, [&](Store &store) {
			changed = Commands->EditWorldPhysics(store, Active, edit->Description, [&](Store &world) {
				panel.Status = edit->Apply(world);
			});
		});
		if (changed) MarkModified();
	}
}
