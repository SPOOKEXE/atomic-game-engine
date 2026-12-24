#include "TouchLayoutPanel.hpp"

#include "InputActionMaps.hpp"

#include <engine/scene/characters/Device.hpp>
#include <engine/ui/Metrics.hpp>

#include <algorithm>
#include <array>
#include <client/DevicePresets.hpp>
#include <cmath>
#include <imgui.h>
#include <studio/DeviceEmulator.hpp>
#include <utility>

namespace studio {

	using engine::core::Vector2;
	using namespace engine::inputactions;

	namespace {
		const MapDefinition &EngineMap() {
			static const MapDefinition ENGINE = DefaultMap();
			return ENGINE;
		}

		const TouchControlDefinition *RowOf(const MapDefinition &map, std::string_view name) {
			const auto found = std::ranges::find(map.Touch, name, &TouchControlDefinition::Name);
			return found == map.Touch.end() ? nullptr : &*found;
		}

		// What a map comes to over the engine's own.
		MapDefinition Over(const MapDefinition &map) {
			const std::array layers{EngineMap(), map};
			return MergeMaps(layers);
		}

		// The least position that keeps a control where it is seen, in whole points.
		float Whole(float value) {
			// Adding zero turns a negative zero into the one people write.
			return std::round(value) + 0.0f;
		}
	}

	std::vector<size_t> TouchPresets() {
		std::vector<size_t> found;
		const auto presets = client::DevicePresets();
		for (size_t index = 0; index < presets.size(); index++) {
			const bool held = presets[index].Family == engine::scene::DeviceFamily::Phone ||
							  presets[index].Family == engine::scene::DeviceFamily::Tablet;
			if (held && presets[index].Emulates()) found.push_back(index);
		}
		return found;
	}

	TouchScreen TouchScreenOf(const client::DevicePreset &preset, bool sideways) {
		const engine::gui::DisplayInsets &safe = sideways ? preset.SafeRotated : preset.Safe;
		TouchScreen screen;
		screen.WholeSize =
			sideways ? Vector2{preset.Height, preset.Width} : Vector2{preset.Width, preset.Height};
		screen.Low = {safe.Left, safe.Top};
		screen.Size = {
			screen.WholeSize.X - safe.Left - safe.Right, screen.WholeSize.Y - safe.Top - safe.Bottom
		};
		return screen;
	}

	std::vector<ShownTouchControl> ShownTouchControls(const MapDefinition &map, const TouchScreen &screen) {
		std::vector<ShownTouchControl> shown;
		for (TouchControlDefinition &row : Over(map).Touch) {
			if (row.Hidden) continue;
			ShownTouchControl &control = shown.emplace_back();
			control.Place = PlaceTouchControl(row, screen);
			control.Engine = RowOf(EngineMap(), row.Name) != nullptr;
			control.Own = RowOf(map, row.Name) != nullptr;
			control.Definition = std::move(row);
		}
		return shown;
	}

	std::vector<TouchLayoutProblem>
	TouchLayoutProblems(const MapDefinition &map, std::span<const ShownTouchControl> shown) {
		std::vector<TouchLayoutProblem> problems;
		for (size_t index = 0; index < shown.size(); index++) {
			const TouchControlDefinition &control = shown[index].Definition;
			const PlacedTouchControl &place = shown[index].Place;
			const auto say = [&](std::string text) { problems.push_back({control.Name, std::move(text)}); };
			for (size_t other = index + 1; other < shown.size(); other++) {
				if (TouchControlsOverlap(place, shown[other].Place))
					say("covers " + shown[other].Definition.Name);
			}
			if (place.Moved) say("does not fit where it was put");
			if (place.Size < MINIMUM_TOUCH_TARGET)
				say("is drawn smaller than the " + std::to_string(static_cast<int>(MINIMUM_TOUCH_TARGET)) +
					" points a finger hits");
			if (!control.Action.empty() && map.FindAction(control.Action) == nullptr &&
				EngineMap().FindAction(control.Action) == nullptr)
				say("asks for " + control.Action + ", which this map does not have");
		}
		return problems;
	}

	TouchPlacement PlacementAt(const Vector2 &centre, const TouchScreen &screen) {
		TouchPlacement place;
		const Vector2 inside = centre - screen.Low;
		const auto nearest = [](float at, float size) {
			if (at < size / 3.0f) return 0.0f;
			return at > size * 2.0f / 3.0f ? 1.0f : 0.5f;
		};
		const Vector2 anchor{nearest(inside.X, screen.Size.X), nearest(inside.Y, screen.Size.Y)};
		place.Anchor = anchor;
		place.Offset =
			Vector2{Whole(inside.X - anchor.X * screen.Size.X), Whole(inside.Y - anchor.Y * screen.Size.Y)};
		return place;
	}

	TouchControlDefinition &OwnTouchControl(MapDefinition &map, std::string_view name) {
		const auto held = std::ranges::find(map.Touch, name, &TouchControlDefinition::Name);
		if (held != map.Touch.end()) return *held;
		TouchControlDefinition &row = map.Touch.emplace_back();
		row.Name = name;
		// A row that leaves out the type means a button, except over a stick.
		if (const TouchControlDefinition *engine = RowOf(EngineMap(), name)) row.Kind = engine->Kind;
		return row;
	}

	bool ChangeTouchPlacement(
		MapDefinition &map,
		std::string_view name,
		const TouchScreen &screen,
		bool only,
		const TouchPlacement &change
	) {
		const MapDefinition merged = Over(map);
		const TouchControlDefinition *seen = RowOf(merged, name);
		if (seen == nullptr || seen->Hidden || change.Empty()) return false;
		const bool large = IsLargeTouchScreen(screen);
		const bool upright = IsUprightTouchScreen(screen);
		const TouchControlDefinition before = *seen;
		TouchControlDefinition &row = OwnTouchControl(map, name);

		// An offset is from its anchor, so a sort of screen that has one of the two of its
		// own gets both.
		const auto placed = [](const TouchPlacement &place) { return place.Anchor || place.Offset; };
		const auto put = [&](auto TouchPlacement::*field, bool position) {
			if (!(change.*field)) return;
			const auto has = [&](const TouchPlacement &place) {
				return position ? placed(place) : (place.*field).has_value();
			};
			// The part this screen reads the field from, the last that has it.
			TouchPlacement TouchControlDefinition::*part = &TouchControlDefinition::Place;
			if (large && (only || has(before.Large))) part = &TouchControlDefinition::Large;
			if (upright && (only || has(before.Portrait))) part = &TouchControlDefinition::Portrait;
			(row.*part).*field = change.*field;
			// What a row says of every screen undoes the engine's exceptions, so the ones
			// that are still wanted are said again.
			if (part != &TouchControlDefinition::Place) return;
			(row.Large).*field = before.Large.*field;
			(row.Portrait).*field = before.Portrait.*field;
		};
		put(&TouchPlacement::Anchor, true);
		put(&TouchPlacement::Offset, true);
		put(&TouchPlacement::Size, false);
		put(&TouchPlacement::Area, false);
		const MapDefinition after = Over(map);
		return *RowOf(after, name) != before;
	}

	bool ShareTouchPlacement(MapDefinition &map, std::string_view name, const TouchScreen &screen) {
		const MapDefinition merged = Over(map);
		const TouchControlDefinition *seen = RowOf(merged, name);
		if (seen == nullptr || seen->Hidden || (seen->Large.Empty() && seen->Portrait.Empty())) return false;
		TouchControlDefinition &row = OwnTouchControl(map, name);
		row.Place = PlacementOn(*seen, screen);
		row.Large = {};
		row.Portrait = {};
		return true;
	}

	std::string AddTouchControl(MapDefinition &map, TouchControlKind kind) {
		if (map.Touch.size() >= MAXIMUM_TOUCH_CONTROLS) return {};
		const std::string name = FreeName(Describe(kind), [&map](std::string_view taken) {
			return RowOf(map, taken) != nullptr || RowOf(EngineMap(), taken) != nullptr;
		});
		TouchControlDefinition &row = map.Touch.emplace_back();
		row.Name = name;
		row.Kind = kind;
		row.Place.Anchor = Vector2{0.5f, 0.5f};
		row.Place.Offset = Vector2{};
		row.Place.Size = kind == TouchControlKind::Stick ? 120.0f : 70.0f;
		return name;
	}

	bool RemoveTouchControl(MapDefinition &map, std::string_view name) {
		const std::string gone(name);
		const bool engine = RowOf(EngineMap(), gone) != nullptr;
		const auto erased =
			std::erase_if(map.Touch, [&gone](const TouchControlDefinition &row) { return row.Name == gone; });
		if (!engine) return erased != 0;
		TouchControlDefinition &row = map.Touch.emplace_back();
		row.Name = gone;
		row.Hidden = true;
		return true;
	}

	bool RestoreTouchControl(MapDefinition &map, std::string_view name) {
		if (RowOf(EngineMap(), name) == nullptr) return false;
		const std::string back(name);
		return std::erase_if(map.Touch, [&back](const TouchControlDefinition &row) {
				   return row.Name == back;
			   }) != 0;
	}

	namespace {
		constexpr ImGuiTableFlags TABLE = ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable |
										  ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg;
		constexpr ImVec4 WRONG{1.0f, 0.35f, 0.35f, 1.0f};
		constexpr ImU32 SCREEN = IM_COL32(12, 12, 12, 255);
		constexpr ImU32 EDGE = IM_COL32(63, 63, 70, 255);
		constexpr ImU32 COVERED = IM_COL32(0, 0, 0, 255);
		constexpr ImU32 CONTROL = IM_COL32(212, 212, 216, 255);
		constexpr ImU32 KNOB = IM_COL32(113, 113, 122, 255);
		constexpr ImU32 PICKED = IM_COL32(56, 189, 248, 255);
		constexpr ImU32 BAD = IM_COL32(255, 90, 90, 255);

		// An edit of one control by name.
		MapEdit OfControl(
			std::string what, const std::string &name, std::function<void(TouchControlDefinition &)> how
		) {
			return {std::move(what), [name, how = std::move(how)](MapDefinition &map) {
						how(OwnTouchControl(map, name));
						return true;
					}};
		}

		MapEdit
		OfPlacement(const std::string &name, const TouchScreen &screen, bool only, const TouchPlacement &to) {
			return {"Move a touch control", [name, screen, only, to](MapDefinition &map) {
						return ChangeTouchPlacement(map, name, screen, only, to);
					}};
		}

		// The device's screen with the controls on it. Dragging one moves it.
		std::optional<MapEdit> DrawScreen(
			InputActionsPanel &panel,
			const TouchScreen &screen,
			const EmulatedDisplay &display,
			std::span<const ShownTouchControl> shown,
			std::span<const TouchLayoutProblem> problems
		) {
			std::optional<MapEdit> edit;
			const ImVec2 room = ImGui::GetContentRegionAvail();
			const float scale = std::min(room.x / screen.WholeSize.X, room.y / screen.WholeSize.Y);
			if (!(scale > 0.0f)) return edit;
			const ImVec2 size(screen.WholeSize.X * scale, screen.WholeSize.Y * scale);
			const ImVec2 low = ImGui::GetCursorScreenPos();
			(void)ImGui::InvisibleButton("##touch-screen", size);
			const auto at = [&](const Vector2 &point) {
				return ImVec2(low.x + point.X * scale, low.y + point.Y * scale);
			};
			const ImVec2 mouse = ImGui::GetIO().MousePos;
			const Vector2 pointer{(mouse.x - low.x) / scale, (mouse.y - low.y) / scale};

			if (ImGui::IsItemActivated()) {
				const ShownTouchControl *nearest = nullptr;
				for (const ShownTouchControl &control : shown) {
					const float away = (pointer - control.Place.Centre).Magnitude();
					if (away > std::max(control.Place.Radius(), MINIMUM_TOUCH_TARGET * 0.5f)) continue;
					if (nearest == nullptr || away < (pointer - nearest->Place.Centre).Magnitude())
						nearest = &control;
				}
				panel.TouchControl = nearest != nullptr ? nearest->Definition.Name : std::string();
				panel.TouchDrag.reset();
				if (nearest != nullptr) panel.TouchDrag = nearest->Place.Centre - pointer;
			}
			const auto picked = std::ranges::find_if(shown, [&](const ShownTouchControl &control) {
				return control.Definition.Name == panel.TouchControl;
			});
			std::optional<Vector2> dragged;
			if (picked != shown.end() && panel.TouchDrag && ImGui::GetDragDropPayload() == nullptr) {
				const float reach = picked->Place.Radius();
				Vector2 to = pointer + *panel.TouchDrag;
				const Vector2 high = screen.Low + screen.Size;
				to.X = std::clamp(
					to.X, std::min(screen.Low.X + reach, high.X), std::max(high.X - reach, screen.Low.X)
				);
				to.Y = std::clamp(
					to.Y, std::min(screen.Low.Y + reach, high.Y), std::max(high.Y - reach, screen.Low.Y)
				);
				// A click that only picks moves nothing.
				const bool moved = ImGui::IsMouseDragging(ImGuiMouseButton_Left) || panel.TouchDragged;
				if (moved) dragged = to;
				panel.TouchDragged = moved;
				if (ImGui::IsItemDeactivated()) {
					if (dragged && *dragged != picked->Place.Centre)
						edit = OfPlacement(
							panel.TouchControl, screen, panel.TouchOnly, PlacementAt(*dragged, screen)
						);
					panel.TouchDrag.reset();
					panel.TouchDragged = false;
				}
			}

			ImDrawList *draw = ImGui::GetWindowDrawList();
			draw->PushClipRect(low, ImVec2(low.x + size.x, low.y + size.y), true);
			draw->AddRectFilled(low, ImVec2(low.x + size.x, low.y + size.y), SCREEN);
			draw->AddRect(low, ImVec2(low.x + size.x, low.y + size.y), EDGE);
			draw->AddRect(at(screen.Low), at(screen.Low + screen.Size), EDGE);
			for (const DisplayRect *part : {&display.Cutout, &display.HomeIndicator}) {
				if (part->Width <= 0.0f) continue;
				draw->AddRectFilled(
					at({part->X, part->Y}),
					at({part->X + part->Width, part->Y + part->Height}),
					part == &display.Cutout ? COVERED : EDGE
				);
				if (part == &display.Cutout)
					draw->AddRect(
						at({part->X, part->Y}), at({part->X + part->Width, part->Y + part->Height}), EDGE
					);
			}
			if (panel.TouchButtons) {
				for (size_t index = 0; index < MAXIMUM_CONTEXT_BUTTONS; index++) {
					const PlacedTouchControl place = PlaceTouchControl(ContextButtonPlace(index), screen);
					draw->AddCircle(at(place.Centre), place.Radius() * scale, EDGE);
				}
			}
			for (const ShownTouchControl &control : shown) {
				const bool chosen = control.Definition.Name == panel.TouchControl;
				const bool bad =
					std::ranges::count(problems, control.Definition.Name, &TouchLayoutProblem::Control) != 0;
				const ImU32 colour = chosen ? PICKED : bad ? BAD : CONTROL;
				const Vector2 centre = chosen && dragged ? *dragged : control.Place.Centre;
				const float radius = control.Place.Radius() * scale;
				if (control.Place.HasArea && chosen)
					draw->AddRect(at(control.Place.AreaLow), at(control.Place.AreaHigh), PICKED);
				draw->AddCircle(at(centre), radius, colour, 0, chosen ? 2.0f : 1.0f);
				if (control.Definition.Kind == TouchControlKind::Stick) {
					draw->AddCircleFilled(at(centre), radius * 0.5f, KNOB);
					continue;
				}
				const std::string &label =
					control.Definition.Label.empty() ? control.Definition.Name : control.Definition.Label;
				const ImVec2 text = ImGui::CalcTextSize(label.c_str());
				const ImVec2 middle = at(centre);
				draw->AddText(
					ImVec2(middle.x - text.x * 0.5f, middle.y - text.y * 0.5f), colour, label.c_str()
				);
			}
			draw->PopClipRect();
			return edit;
		}

		std::optional<MapEdit> DrawTable(
			InputActionsPanel &panel,
			std::span<const ShownTouchControl> shown,
			std::span<const TouchLayoutProblem> problems,
			float height
		) {
			std::optional<MapEdit> edit;
			if (!ImGui::BeginTable("##touch-controls", 4, TABLE, ImVec2(0.0f, height))) return edit;
			ImGui::TableSetupScrollFreeze(0, 1);
			for (const char *title : {"Control", "Type", "Action", "From"})
				ImGui::TableSetupColumn(title);
			ImGui::TableHeadersRow();
			for (const ShownTouchControl &control : shown) {
				const TouchControlDefinition &row = control.Definition;
				ImGui::PushID(row.Name.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (ImGui::Selectable(
						row.Name.c_str(), panel.TouchControl == row.Name, ImGuiSelectableFlags_SpanAllColumns
					))
					panel.TouchControl = row.Name;
				if (ImGui::BeginPopupContextItem()) {
					if (ImGui::Selectable("Take away"))
						edit = MapEdit{"Take a touch control away", [name = row.Name](MapDefinition &map) {
										   return RemoveTouchControl(map, name);
									   }};
					if (control.Engine && control.Own && ImGui::Selectable("As the engine has it"))
						edit = MapEdit{"Reset a touch control", [name = row.Name](MapDefinition &map) {
										   return RestoreTouchControl(map, name);
									   }};
					ImGui::EndPopup();
				}
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(std::string(Describe(row.Kind)).c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.Action.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(
					!control.Engine ? "this map"
					: control.Own	? "engine, changed"
									: "engine"
				);
				ImGui::PopID();
			}
			// What was taken away, to bring it back.
			for (const TouchControlDefinition &row : panel.Rows.Touch) {
				if (!row.Hidden) continue;
				ImGui::PushID(row.Name.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextDisabled("%s", row.Name.c_str());
				ImGui::TableNextColumn();
				if (ImGui::SmallButton("bring back"))
					edit = MapEdit{"Bring a touch control back", [name = row.Name](MapDefinition &map) {
									   return RestoreTouchControl(map, name);
								   }};
				ImGui::TableNextColumn();
				ImGui::TableNextColumn();
				ImGui::TextDisabled("taken away");
				ImGui::PopID();
			}
			ImGui::EndTable();
			for (const TouchLayoutProblem &problem : problems)
				ImGui::TextColored(WRONG, "%s %s", problem.Control.c_str(), problem.Text.c_str());
			return edit;
		}

		// The fields of the control that is picked.
		std::optional<MapEdit>
		DrawControl(InputActionsPanel &panel, const ShownTouchControl &control, const TouchScreen &screen) {
			std::optional<MapEdit> edit;
			const TouchControlDefinition &row = control.Definition;
			const std::string id = "touch " + row.Name;
			ImGui::PushID(row.Name.c_str());
			ImGui::PushItemWidth(engine::ui::Scaled(150.0f));
			if (!control.Engine) {
				if (auto name = DraftText(panel, "Name", id + " name", row.Name)) {
					edit = OfControl(
						"Rename a touch control", row.Name, [to = *name](TouchControlDefinition &held) {
							held.Name = to;
						}
					);
					panel.TouchControl = *name;
				}
			}
			if (ImGui::BeginCombo("Action", row.Action.empty() ? "none" : row.Action.c_str())) {
				const bool stick = row.Kind == TouchControlKind::Stick;
				if (!control.Engine && ImGui::Selectable("none", row.Action.empty()))
					edit = OfControl("Change a touch control", row.Name, [](TouchControlDefinition &held) {
						held.Action.clear();
					});
				for (const ActionDefinition &action : Over(panel.Rows).Actions) {
					// A stick asks for a direction, and a button for anything it can hold.
					if (stick != (action.Kind == ValueKind::Vector2)) continue;
					if (ImGui::Selectable(action.Name.c_str(), action.Name == row.Action))
						edit = OfControl(
							"Change a touch control",
							row.Name,
							[to = action.Name](TouchControlDefinition &held) { held.Action = to; }
						);
				}
				ImGui::EndCombo();
			}
			if (row.Kind == TouchControlKind::Button) {
				if (auto label = DraftText(panel, "Label", id + " label", row.Label))
					edit = OfControl(
						"Change a touch control", row.Name, [to = *label](TouchControlDefinition &held) {
							held.Label = to;
						}
					);
				if (auto icon = DraftText(panel, "Icon", id + " icon", row.Icon))
					edit = OfControl(
						"Change a touch control", row.Name, [to = *icon](TouchControlDefinition &held) {
							held.Icon = to;
						}
					);
			}

			const TouchPlacement place = PlacementOn(row, screen);
			const auto numbers = [&](const char *label, auto values, auto wanted) {
				(void)ImGui::InputScalarN(
					label,
					ImGuiDataType_Float,
					values.data(),
					static_cast<int>(values.size()),
					nullptr,
					nullptr,
					"%g"
				);
				if (!ImGui::IsItemDeactivatedAfterEdit()) return;
				TouchPlacement change;
				wanted(change, values);
				edit = OfPlacement(row.Name, screen, panel.TouchOnly, change);
			};
			const Vector2 anchor = place.Anchor.value_or(Vector2{1.0f, 1.0f});
			const Vector2 offset = place.Offset.value_or(Vector2{});
			using Pair = std::array<float, 2>;
			using Four = std::array<float, 4>;
			numbers("Anchor", Pair{anchor.X, anchor.Y}, [](TouchPlacement &change, const Pair &to) {
				change.Anchor = Vector2{to[0], to[1]};
			});
			ImGui::SetItemTooltip("the point of the safe area it keeps to: 0, 0 is the upper left");
			numbers("Offset", Pair{offset.X, offset.Y}, [](TouchPlacement &change, const Pair &to) {
				change.Offset = Vector2{to[0], to[1]};
			});
			numbers(
				"Size",
				std::array{place.Size.value_or(control.Place.Size)},
				[](TouchPlacement &change, const auto &to) { change.Size = to[0]; }
			);
			if (row.Kind == TouchControlKind::Stick) {
				bool floating = place.Area.has_value();
				const TouchArea area = place.Area.value_or(TouchArea{{0.0f, 0.4f}, {0.4f, 0.6f}});
				if (floating) {
					numbers(
						"Area",
						Four{area.Low.X, area.Low.Y, area.Size.X, area.Size.Y},
						[](TouchPlacement &change, const Four &to) {
							change.Area = TouchArea{{to[0], to[1]}, {to[2], to[3]}};
						}
					);
					ImGui::SetItemTooltip(
						"where a thumb brings the stick up: x, y, width, height from 0 to 1"
					);
				} else if (ImGui::Button("Comes up under the thumb")) {
					TouchPlacement change;
					change.Area = area;
					edit = OfPlacement(row.Name, screen, panel.TouchOnly, change);
				}
			}
			ImGui::PopItemWidth();

			const bool large = IsLargeTouchScreen(screen);
			const bool upright = IsUprightTouchScreen(screen);
			ImGui::BeginDisabled(!large && !upright);
			ImGui::Checkbox(upright ? "Only on upright screens" : "Only on large screens", &panel.TouchOnly);
			ImGui::EndDisabled();
			ImGui::SetItemTooltip("what is changed here is kept for this sort of screen alone");
			if (!row.Large.Empty() || !row.Portrait.Empty()) {
				if (ImGui::Button("The same on every screen"))
					edit = MapEdit{"Move a touch control", [name = row.Name, screen](MapDefinition &map) {
									   return ShareTouchPlacement(map, name, screen);
								   }};
			}
			ImGui::PopID();
			return edit;
		}
	}

	std::optional<MapEdit> DrawTouchLayout(InputActionsPanel &panel) {
		std::optional<MapEdit> edit;
		const auto presets = client::DevicePresets();
		if (panel.TouchPreset >= presets.size() || !presets[panel.TouchPreset].Emulates())
			panel.TouchPreset = client::FindDevicePreset("phone-notch").value_or(0);
		const client::DevicePreset &preset = presets[panel.TouchPreset];

		ImGui::SetNextItemWidth(engine::ui::Scaled(180.0f));
		if (ImGui::BeginCombo("##touch-device", std::string(preset.Name).c_str())) {
			for (const size_t index : TouchPresets()) {
				if (ImGui::Selectable(std::string(presets[index].Name).c_str(), index == panel.TouchPreset))
					panel.TouchPreset = index;
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		ImGui::Checkbox("Upright", &panel.TouchUpright);
		ImGui::SameLine();
		ImGui::Checkbox("Script buttons", &panel.TouchButtons);
		ImGui::SetItemTooltip("where ContextActionService puts the buttons a script asks for");
		for (const TouchControlKind kind : {TouchControlKind::Button, TouchControlKind::Stick}) {
			ImGui::SameLine();
			if (!ImGui::Button(kind == TouchControlKind::Button ? "Add button" : "Add stick")) continue;
			// Named here as well, so that the new one is the one picked.
			MapDefinition copy = panel.Rows;
			panel.TouchControl = AddTouchControl(copy, kind);
			edit = MapEdit{"Add a touch control", [kind](MapDefinition &map) {
							   return !AddTouchControl(map, kind).empty();
						   }};
		}
		if (preset.Width <= 0.0f) return edit;

		// Phones and tablets are described upright, and one that is wider than high is not.
		const bool sideways = panel.TouchUpright == (preset.Width > preset.Height);
		const TouchScreen screen = TouchScreenOf(preset, sideways);
		DeviceEmulation device;
		device.Preset = panel.TouchPreset;
		device.Rotated = sideways;
		const EmulatedDisplay display =
			ResolveEmulatedDisplay(device, screen.WholeSize.X, screen.WholeSize.Y);
		const std::vector<ShownTouchControl> shown = ShownTouchControls(panel.Rows, screen);
		const std::vector<TouchLayoutProblem> problems = TouchLayoutProblems(panel.Rows, shown);

		if (!ImGui::BeginTable("##touch-split", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
			return edit;
		ImGui::TableSetupColumn("##screen", ImGuiTableColumnFlags_WidthStretch, 2.0f);
		ImGui::TableSetupColumn("##rows", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableNextColumn();
		if (auto changed = DrawScreen(panel, screen, display, shown, problems)) edit = std::move(changed);
		ImGui::TableNextColumn();
		if (ImGui::BeginChild("##touch-detail")) {
			const float height = ImGui::GetContentRegionAvail().y * 0.4f;
			if (auto changed = DrawTable(panel, shown, problems, height)) edit = std::move(changed);
			const auto picked = std::ranges::find_if(shown, [&](const ShownTouchControl &control) {
				return control.Definition.Name == panel.TouchControl;
			});
			if (picked != shown.end()) {
				ImGui::Separator();
				if (auto changed = DrawControl(panel, *picked, screen)) edit = std::move(changed);
			}
		}
		ImGui::EndChild();
		ImGui::EndTable();
		return edit;
	}
}
