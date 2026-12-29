// The Surface Masks panel and its brush in the viewport.
//
// The panel lists the masks the world names and says what the brush does. The
// brush is a viewport tool: `Editor::BrushViewport` runs in the same pass as
// the other gestures, and one press to release is one undo step.

#include "EditorState.hpp"
#include "SurfaceMaskBrush.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <functional>
#include <imgui.h>
#include <optional>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Projection.hpp>
#include <studio/Widgets.hpp>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Color3;
		using engine::core::Name;
		using engine::core::Ray;
		using engine::ecs::Entity;
		using engine::ecs::Store;
		using engine::scene::CanWearMasks;
		using engine::scene::ClearSurface;
		using engine::scene::FillSurface;
		using engine::scene::ForgetSurfaceMask;
		using engine::scene::MaskHolderOf;
		using engine::scene::NamedSurfaceMasks;
		using engine::scene::PaintedSurfaces;
		using engine::scene::SetSurfaceMaskColour;
		using engine::scene::SurfaceMaskColour;

		constexpr float SMALLEST_RADIUS = 0.1f;
		constexpr float LARGEST_RADIUS = 256.0f;

		// An edit the panel was asked for, applied once the world is entered to
		// write.
		struct MaskPanelEdit {
			std::string Description;
			std::vector<Entity> Instances;
			std::function<void(Store &)> Apply;
		};

		struct MaskRow {
			Name Mask;
			Color3 Colour;
			std::vector<Entity> Surfaces;
		};

		std::vector<MaskRow> RowsOf(const Store &store) {
			std::vector<MaskRow> rows;
			for (const Name &mask : NamedSurfaceMasks(store))
				rows.push_back({mask, SurfaceMaskColour(store, mask), PaintedSurfaces(store, mask)});
			return rows;
		}

		std::string Plural(size_t count, const char *one) {
			return std::to_string(count) + " " + one + (count == 1 ? "" : "s");
		}
	}

	void Editor::DrawSurfaceMasks() {
		if (!ShowSurfaceMasks || Universe == nullptr) return;
		ImGui::SetNextWindowSize(ImVec2(300.0f, 460.0f), ImGuiCond_FirstUseEver);
		if (!BeginPanel("Surface Masks", &ShowSurfaceMasks)) {
			ImGui::End();
			return;
		}
		SurfaceMaskPanel &panel = State->SurfaceMasks;
		const WorldId world =
			ViewportWorld(FocusedViewport).IsValid() ? ViewportWorld(FocusedViewport) : Active;
		if (!world.IsValid() || Universe->IsRemote(world)) {
			ImGui::TextUnformatted("no world to paint");
			ImGui::End();
			return;
		}
		const bool editable = !IsReplicaWorld(world) && Commands != nullptr;

		std::vector<MaskRow> rows;
		std::vector<Entity> selected;
		Universe->Enter(world, [&](Store &store) {
			rows = RowsOf(store);
			if (SelectionWorld != world) return;
			for (const Entity instance : Selection)
				if (store.Alive(instance) && CanWearMasks(store, instance)) selected.push_back(instance);
		});
		const auto held = std::ranges::find(rows, panel.Brush.Mask, &MaskRow::Mask);
		// A mask somebody else took away stays in hand: painting makes it again.
		if (!panel.Brush.Mask.IsValid() && !rows.empty()) panel.Brush.Mask = rows.front().Mask;

		std::optional<MaskPanelEdit> edit;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		if (!editable) ImGui::TextUnformatted("painted by the server");
		ImGui::BeginDisabled(!editable);

		// --- the tool -----------------------------------------------------------
		if (RunButton("Paint", CurrentTool == ToolMode::PaintMask, engine::ui::AccentColour()))
			CurrentTool = CurrentTool == ToolMode::PaintMask ? ToolMode::Select : ToolMode::PaintMask;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(
				"Drag over a surface to paint. Hold Ctrl to erase instead,\n"
				"[ and ] change the radius, Escape takes the stroke back."
			);
		ImGui::SameLine();
		if (RunButton("Erase", panel.Brush.Erase, engine::ui::AccentColour()))
			panel.Brush.Erase = !panel.Brush.Erase;
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::Checkbox("Show", &panel.ShowPaint);
		ImGui::BeginDisabled(!panel.ShowPaint);
		ImGui::SameLine();
		ImGui::Checkbox("All masks", &panel.ShowAll);
		ImGui::EndDisabled();

		ImGui::BeginDisabled(!editable);
		const float labels = engine::ui::Scaled(72.0f);
		const auto slider =
			[&](
				const char *label, float *value, float low, float high, const char *format, bool wide = false
			) {
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(label);
				ImGui::SameLine(labels);
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::PushID(label);
				ImGui::SliderFloat(
					"##value",
					value,
					low,
					high,
					format,
					ImGuiSliderFlags_AlwaysClamp | (wide ? ImGuiSliderFlags_Logarithmic : 0)
				);
				ImGui::PopID();
			};
		slider("Radius", &panel.Brush.Radius, SMALLEST_RADIUS, LARGEST_RADIUS, "%.2f m", true);
		slider("Strength", &panel.Brush.Strength, 0.01f, 1.0f, "%.2f");
		slider("Hardness", &panel.Brush.Hardness, 0.0f, 1.0f, "%.2f");
		slider("Spacing", &panel.Brush.Spacing, 0.05f, 1.0f, "%.2f radius");
		ImGui::Checkbox("Only this surface", &panel.Brush.OnlyThisSurface);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("A stroke stays on the part it began on. The terrain is one part.");
		ImGui::SameLine();
		ImGui::Checkbox("All sides", &panel.Brush.AllSides);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Paints sides that face away from the brush, such as a thin wall's back.");

		// --- the selection ------------------------------------------------------
		ImGui::Separator();
		ImGui::BeginDisabled(selected.empty() || !panel.Brush.Mask.IsValid());
		const std::string mask(panel.Brush.Mask.Text());
		if (ImGui::Button("Fill selection"))
			edit = {"Fill with " + mask, selected, [&panel, selected](Store &store) {
						for (const Entity instance : selected)
							if (FillSurface(store, instance, panel.Brush.Mask, panel.Brush.Strength).Refused >
								0)
								panel.Status = "too large for its cells: raise MaskCellSize on the part";
					}};
		ImGui::SameLine();
		if (ImGui::Button("Clear selection"))
			edit = {"Clear " + mask, selected, [&panel, selected](Store &store) {
						for (const Entity instance : selected)
							(void)ClearSurface(store, MaskHolderOf(store, instance), panel.Brush.Mask);
					}};
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::TextDisabled("%s", Plural(selected.size(), "part").c_str());

		// --- the masks ----------------------------------------------------------
		ImGui::Separator();
		const ImGuiColorEditFlags swatch = ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel;
		ImGui::ColorEdit3("##new-colour", &panel.NewColour.R, swatch);
		ImGui::SameLine(0.0f, spacing);
		const float add = ImGui::CalcTextSize("Add").x + ImGui::GetStyle().FramePadding.x * 2.0f;
		ImGui::SetNextItemWidth(-(add + spacing));
		const bool typed =
			ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
		(void)engine::ui::TextField("##new-mask", panel.NewMask, "new mask");
		const bool entered = typed && ImGui::IsItemDeactivated();
		ImGui::SameLine(0.0f, spacing);
		if ((ImGui::Button("Add") || entered) && !panel.NewMask.empty()) {
			const Name made(panel.NewMask);
			edit = {"Add mask " + panel.NewMask, {}, [&panel, made, colour = panel.NewColour](Store &store) {
						if (!SetSurfaceMaskColour(store, made, colour)) {
							panel.Status = "that name is too long, or the world has all the masks it may";
							return;
						}
						panel.Brush.Mask = made;
						panel.NewMask.clear();
					}};
		}
		ImGui::EndDisabled();

		if (ImGui::BeginTable(
				"##masks",
				3,
				ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit
			)) {
			ImGui::TableSetupColumn("##colour");
			ImGui::TableSetupColumn("Mask", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Parts");
			for (const MaskRow &row : rows) {
				ImGui::PushID(static_cast<int>(row.Mask.Id()));
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				Color3 colour = panel.Recoloured == row.Mask ? panel.Colour : row.Colour;
				ImGui::BeginDisabled(!editable);
				if (ImGui::ColorEdit3("##colour", &colour.R, swatch)) {
					panel.Recoloured = row.Mask;
					panel.Colour = colour;
				}
				const bool done = panel.Recoloured == row.Mask && !ImGui::IsAnyItemActive();
				ImGui::EndDisabled();
				if (done) {
					panel.Recoloured = {};
					edit = {"Colour mask " + std::string(row.Mask.Text()), {}, [row, colour](Store &store) {
								(void)SetSurfaceMaskColour(store, row.Mask, colour);
							}};
				}
				ImGui::TableNextColumn();
				if (ImGui::Selectable(
						Label(row.Mask), panel.Brush.Mask == row.Mask, ImGuiSelectableFlags_SpanAllColumns
					))
					panel.Brush.Mask = row.Mask;
				if (ImGui::BeginPopupContextItem("##mask")) {
					if (ImGui::Selectable("Select painted parts")) {
						ClearSelection();
						for (const Entity surface : row.Surfaces)
							Select(world, surface, true);
					}
					ImGui::BeginDisabled(!editable);
					if (ImGui::Selectable("Remove mask and its paint")) {
						edit = {
							"Remove mask " + std::string(row.Mask.Text()), row.Surfaces, [row](Store &store) {
								(void)ForgetSurfaceMask(store, row.Mask);
							}
						};
					}
					ImGui::EndDisabled();
					ImGui::EndPopup();
				}
				ImGui::TableNextColumn();
				ImGui::Text("%zu", row.Surfaces.size());
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		if (held == rows.end() && panel.Brush.Mask.IsValid() && !rows.empty())
			ImGui::TextDisabled("%s is new until it is painted", Label(panel.Brush.Mask));
		if (const auto &overlays = panel.Overlays;
			panel.ShowPaint && FocusedViewport < overlays.size() && overlays[FocusedViewport].Partial)
			ImGui::TextDisabled(
				"paint shown to %.0f m", static_cast<double>(overlays[FocusedViewport].Reach)
			);
		if (!panel.Status.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::ErrorColour());
			ImGui::TextWrapped("%s", panel.Status.c_str());
			ImGui::PopStyleColor();
		}
		ImGui::End();

		if (!edit || !editable) return;
		panel.Status.clear();
		const auto recording = Commands->TryBeginRecording(edit->Description);
		if (!recording) {
			panel.Status = "finish the active edit first";
			return;
		}
		bool changed = false;
		Universe->Enter(world, [&](Store &store) {
			changed =
				EditMasks(store, world, Commands.get(), edit->Instances, edit->Description, edit->Apply);
		});
		FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
		if (changed) MarkModified();
	}

	void Editor::EndMaskStroke(bool keep) {
		SurfaceMaskPanel &panel = State->SurfaceMasks;
		if (!panel.Stroke.Active) return;
		const WorldId world = panel.Stroke.World;
		if (Universe == nullptr || !Universe->NameOf(world).IsValid()) {
			panel.Stroke = {};
			return;
		}
		if (panel.Stroke.Refused)
			panel.Status = "a part is as full of paint as it may be: raise its MaskCellSize";
		const bool recorded = AuthorityOf(world) == EditAuthority::Authoritative && Commands != nullptr;
		const auto recording =
			keep && recorded ? Commands->TryBeginRecording(NameOfStroke(panel.Stroke)) : std::nullopt;
		if (keep && recorded && !recording) {
			// An edit that cannot be undone is worse than none.
			panel.Status = "finish the active edit first";
			keep = false;
		}
		bool changed = false;
		Universe->Enter(world, [&](Store &store) {
			if (keep)
				changed = FinishMaskStroke(store, panel.Stroke, recording ? Commands.get() : nullptr);
			else
				CancelMaskStroke(store, panel.Stroke);
		});
		if (recording)
			FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
		if (changed && recorded) MarkModified();
	}

	void Editor::BrushViewport(size_t viewport, const PanelProjection &panel) {
		SurfaceMaskPanel &masks = State->SurfaceMasks;
		MaskStroke &stroke = masks.Stroke;
		const WorldId world = ViewportWorld(viewport);
		const bool here = stroke.Active && stroke.Viewport == viewport;
		if (CurrentTool != ToolMode::PaintMask || !world.IsValid() || Universe->IsRemote(world) ||
			IsReplicaWorld(world) || (here && stroke.World != world)) {
			if (here) EndMaskStroke(true);
			return;
		}
		ENGINE_PROFILE_CAT("surface mask brush", engine::core::ProfileCategory::Render);
		const ViewportState *extra = ExtraAt(viewport);
		const bool hovered = extra != nullptr ? extra->Hovered : ViewportHovered;
		const ImGuiIO &io = ImGui::GetIO();
		if (here && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
			EndMaskStroke(false);
			SurfaceGesture = ViewportGesture{};
			return;
		}
		if (here && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
			EndMaskStroke(true);
			SurfaceGesture = ViewportGesture{};
		}
		if (!hovered && !stroke.Active) return;
		if (hovered && !io.WantTextInput) {
			float &radius = masks.Brush.Radius;
			if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) radius = std::max(radius / 1.15f, SMALLEST_RADIUS);
			if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) radius = std::min(radius * 1.15f, LARGEST_RADIUS);
		}

		const std::array<float, 2> pointer{io.MousePos.x, io.MousePos.y};
		const Ray ray = panel.PanelToRay(glm::vec2(pointer[0], pointer[1]));
		const bool pressed = !stroke.Active && SurfaceGesture.Active && SurfaceGesture.Viewport == viewport &&
							 SurfaceGesture.World == world && !SurfaceGesture.Dragging && !io.KeyAlt &&
							 ImGui::IsMouseDown(ImGuiMouseButton_Left);
		// The first press names the default mask, so a new world can be painted at once.
		if (pressed && !masks.Brush.Mask.IsValid()) masks.Brush.Mask = Name("Mask");
		Universe->Enter(world, [&](Store &store) {
			if (pressed) {
				// A press that meets nothing is spent, so that dragging onto a part from
				// the sky does not start a stroke nobody aimed.
				SurfaceGesture.Dragging = true;
				if (BeginMaskStroke(store, stroke, masks.Brush, io.KeyCtrl, ray)) {
					stroke.World = world;
					stroke.Viewport = viewport;
				}
			} else if (stroke.Active && stroke.Viewport == viewport && pointer != stroke.Pointer) {
				ExtendMaskStroke(store, stroke, [&](float at) {
					return panel.PanelToRay(
						glm::vec2(
							stroke.Pointer[0] + (pointer[0] - stroke.Pointer[0]) * at,
							stroke.Pointer[1] + (pointer[1] - stroke.Pointer[1]) * at
						)
					);
				});
			}
			if (stroke.Active) stroke.Pointer = pointer;
			if (const auto at = AimMaskBrush(store, ray, stroke.Only))
				masks.Pointed = SurfaceMaskPanel::Aim{viewport, *at, io.KeyCtrl};
		});
	}

	void Editor::ShowMaskPaint(
		size_t viewport,
		Store &store,
		const engine::core::Vector3 &eye,
		std::vector<engine::render::AdornmentLine> &lines,
		std::shared_ptr<const std::vector<engine::render::AdornmentFace>> &faces
	) {
		SurfaceMaskPanel &masks = State->SurfaceMasks;
		const bool painting = CurrentTool == ToolMode::PaintMask;
		if (!painting && !ShowSurfaceMasks) return;
		if (painting && masks.Pointed && masks.Pointed->Viewport == viewport &&
			store.Alive(masks.Pointed->At.Surface))
			DrawMaskBrush(
				store,
				masks.Pointed->At,
				BrushOf(masks.Brush, masks.Pointed->Inverted),
				SurfaceMaskColour(store, masks.Brush.Mask),
				lines
			);
		if (!masks.ShowPaint) return;
		if (masks.Overlays.size() <= viewport) masks.Overlays.resize(viewport + 1);
		MaskOverlay &overlay = masks.Overlays[viewport];
		overlay.Build(store, eye, masks.ShowAll ? Name{} : masks.Brush.Mask);
		faces = overlay.Faces;
	}
}
