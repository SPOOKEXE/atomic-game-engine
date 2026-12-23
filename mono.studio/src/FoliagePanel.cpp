// The Foliage panel and the brush it drives in a viewport.

#include "EditorState.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/InstancePath.hpp>
#include <studio/Viewports.hpp>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;

		// How far from the eye the brush reaches, in metres.
		constexpr float BRUSH_REACH = 4'096.0f;

		using Listed = std::vector<std::pair<Entity, std::string>>;

		// Every instance of a component by path, and `picked` made one of them.
		template <class T> Listed ListInstances(Store &store, Entity &picked) {
			Listed out;
			store.Each<const T>([&](Entity instance, const T &) {
				if (store.ClassOf(instance).IsValid())
					out.emplace_back(instance, Describe(PathOf(store, instance)));
			});
			std::ranges::sort(out, {}, &Listed::value_type::second);
			if (std::ranges::find(out, picked, &Listed::value_type::first) == out.end())
				picked = out.empty() ? NULL_ENTITY : out.front().first;
			return out;
		}

		void PickInstance(const char *id, const Listed &listed, Entity &picked, const char *none) {
			const auto held = std::ranges::find(listed, picked, &Listed::value_type::first);
			ImGui::SetNextItemWidth(engine::ui::Scaled(220.0f));
			if (!ImGui::BeginCombo(id, held != listed.end() ? held->second.c_str() : none)) return;
			for (const auto &[instance, path] : listed) {
				ImGui::PushID(static_cast<int>(instance.Id));
				if (ImGui::Selectable(path.c_str(), instance == picked)) picked = instance;
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
	}

	void Editor::FinishFoliageStroke() {
		FoliageBrushPanel &panel = State->FoliageBrush;
		FoliageBrushPanel::Stroke stroke = std::exchange(panel.Held, {});
		if (!stroke.Active || Universe == nullptr || Commands == nullptr) return;
		bool changed = false;
		Universe->Enter(stroke.World, [&](Store &store) {
			if (store.Alive(stroke.Field))
				changed = Commands->RecordFoliage(
					store,
					stroke.World,
					stroke.Field,
					std::move(stroke.Before),
					stroke.Added != 0 ? "Paint foliage" : "Erase foliage"
				);
		});
		if (changed) MarkModified();
		if (changed || stroke.Refused) panel.Status = stroke.Describe();
	}

	void Editor::DrawFoliagePanel() {
		if (Universe == nullptr) return;
		FoliageBrushPanel &panel = State->FoliageBrush;
		// A stroke ends wherever the button comes up, also over another window or
		// after its viewport closed.
		if (panel.Held.Active &&
			(!ImGui::IsMouseDown(ImGuiMouseButton_Left) || CurrentTool != ToolMode::Brush))
			FinishFoliageStroke();
		if (!ShowFoliage) {
			if (CurrentTool == ToolMode::Brush) CurrentTool = ToolMode::Select;
			return;
		}
		if (!BeginPanel("Foliage", &ShowFoliage)) {
			ImGui::End();
			return;
		}
		const bool editable =
			Active.IsValid() && !IsRunning(Active) && !IsReplicaWorld(Active) && Commands != nullptr;
		Listed fields, kinds;
		size_t plants = 0;
		bool generated = false;
		if (Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				fields = ListInstances<engine::scene::FoliageField>(store, panel.Field);
				kinds = ListInstances<engine::scene::FoliageSpecies>(store, panel.Species);
				if (panel.Field == NULL_ENTITY) return;
				plants = engine::scene::FoliageCount(store, panel.Field);
				generated = store.Get<engine::scene::FoliageField>(panel.Field)->Generator.IsValid();
			});

		ImGui::BeginDisabled(!editable);
		const auto make = [&](const char *kind, const char *name, const char *label) {
			const auto recording = Commands->TryBeginRecording(label);
			if (!recording) {
				panel.Status = "finish the active edit first";
				return;
			}
			Entity made = NULL_ENTITY;
			Universe->Enter(Active, [&](Store &store) {
				const Entity parent = panel.Field != NULL_ENTITY && std::string_view(kind) == "FoliageSpecies"
										  ? panel.Field
										  : engine::scene::WorkspaceOf(store);
				made = store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name(kind)), name);
				if (made == NULL_ENTITY) return;
				(void)store.SetParent(made, parent);
				Commands->RecordCreate(store, Active, made, label);
			});
			FinishRecording(
				*recording, made != NULL_ENTITY ? FinishOperation::Commit : FinishOperation::Cancel
			);
			if (made == NULL_ENTITY) return;
			MarkModified();
			(std::string_view(kind) == "FoliageSpecies" ? panel.Species : panel.Field) = made;
			Select(Active, made, false);
		};
		PickInstance("##field", fields, panel.Field, "no field");
		ImGui::SameLine();
		if (ImGui::Button("New field")) make("FoliageField", "Foliage", "Create foliage field");
		PickInstance("##species", kinds, panel.Species, "no species");
		ImGui::SameLine();
		if (ImGui::Button("New species")) make("FoliageSpecies", "Plant", "Create foliage species");
		ImGui::SameLine();
		ImGui::BeginDisabled(panel.Species == NULL_ENTITY);
		if (ImGui::Button("Edit")) Select(Active, panel.Species, false);
		ImGui::SetItemTooltip(
			"Select it. Properties has its meshes, wind, distances, spacing, scale and slope"
		);
		ImGui::EndDisabled();

		bool painting = CurrentTool == ToolMode::Brush;
		ImGui::BeginDisabled(panel.Field == NULL_ENTITY || generated);
		if (ImGui::Checkbox("Paint", &painting)) CurrentTool = painting ? ToolMode::Brush : ToolMode::Select;
		ImGui::SetItemTooltip("Drag in the viewport. Shift erases");
		ImGui::EndDisabled();
		constexpr std::pair<FoliageBrushMode, const char *> MODES[] = {
			{FoliageBrushMode::Scatter, "Scatter"},
			{FoliageBrushMode::Place, "Place"},
			{FoliageBrushMode::Erase, "Erase"},
		};
		for (const auto &[mode, name] : MODES) {
			ImGui::SameLine();
			if (ImGui::RadioButton(name, panel.Brush.Mode == mode)) panel.Brush.Mode = mode;
		}
		ImGui::SetNextItemWidth(engine::ui::Scaled(140.0f));
		ImGui::SliderFloat(
			"Radius",
			&panel.Brush.Radius,
			0.5f,
			128.0f,
			"%.1f m",
			ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp
		);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(100.0f));
		ImGui::SliderFloat("Density", &panel.Brush.Density, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SetItemTooltip("Of the most its species' Spacing lets stand there");
		ImGui::SetNextItemWidth(engine::ui::Scaled(100.0f));
		constexpr uint32_t STEP = 1;
		ImGui::InputScalar("Seed", ImGuiDataType_U32, &panel.Brush.Seed, &STEP);
		ImGui::SameLine();
		ImGui::Checkbox("Erase only this species", &panel.Brush.OnlySpecies);
		ImGui::EndDisabled();

		ImGui::Text("%zu plants in this field", plants);
		if (generated) ImGui::TextUnformatted("A generator makes this field, so there is nothing to paint.");
		if (!editable && Active.IsValid()) ImGui::TextUnformatted("Stop the world to paint it.");
		if (!panel.Status.empty()) ImGui::TextUnformatted(panel.Status.c_str());
		ImGui::End();
	}

	void Editor::PaintFoliage(size_t viewport, const PanelProjection &projection) {
		FoliageBrushPanel &panel = State->FoliageBrush;
		const engine::world::WorldId world = ViewportWorld(viewport);
		if (CurrentTool != ToolMode::Brush || Universe == nullptr || Commands == nullptr ||
			!world.IsValid() || world != Active || IsRunning(world) || IsReplicaWorld(world))
			return;
		const bool holding = panel.Held.Active && panel.Held.Viewport == viewport;
		const bool hovered =
			viewport == 0 ? ViewportHovered : ExtraAt(viewport) != nullptr && ExtraAt(viewport)->Hovered;
		if (!holding && (!hovered || panel.Held.Active)) return;
		const ImGuiIO &io = ImGui::GetIO();
		const glm::vec2 pointer(io.MousePos.x, io.MousePos.y);
		if (!projection.ContainsPanel(pointer)) return;

		std::optional<FoliageGround> under;
		FoliageBrushSettings settings = panel.Brush;
		if (io.KeyShift) settings.Mode = FoliageBrushMode::Erase;
		Universe->Enter(world, [&](Store &store) {
			engine::physics::SyncBroadphase(store);
			if (const auto hit = engine::physics::Raycast(store, projection.PanelToRay(pointer), BRUSH_REACH))
				under = FoliageGround{hit->Position, hit->Normal};
			if (!under) return;
			if (!panel.Held.Active && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
				const auto *field = store.Get<engine::scene::FoliageField>(panel.Field);
				if (field == nullptr || field->Generator.IsValid()) return;
				panel.Held = {};
				panel.Held.Active = true;
				panel.Held.Viewport = viewport;
				panel.Held.World = world;
				panel.Held.Field = panel.Field;
				panel.Held.Before = field->Batches;
			}
			if (!panel.Held.Active || panel.Held.World != world) return;
			// Dabs overlap well, and a plant that is placed is placed once.
			const bool moved = !panel.Held.Last ||
							   (settings.Mode != FoliageBrushMode::Place &&
								(*panel.Held.Last - under->Position).Magnitude() > settings.Radius * 0.25f);
			if (!moved) return;
			panel.Held.Last = under->Position;
			const FoliageDab dab = DabFoliage(store, panel.Held.Field, panel.Species, *under, settings);
			panel.Held.Added += dab.Added;
			panel.Held.Erased += dab.Erased;
			panel.Held.Refused |= dab.Refused;
			// At once, because a stroke into a full field shows nothing else.
			if (dab.Refused) panel.Status = panel.Held.Describe();
		});
		if (!under || viewport >= Overlays.size() || Overlays[viewport].List == nullptr) return;

		// The brush, lying on the ground it is over.
		constexpr int SEGMENTS = 48;
		const Vector3 up = under->Normal;
		const Vector3 side =
			(std::abs(up.X) < 0.9f ? Vector3{1.0f, 0.0f, 0.0f} : Vector3{0.0f, 0.0f, 1.0f}).Cross(up).Unit();
		const Vector3 ahead = up.Cross(side);
		const float radius = settings.Mode == FoliageBrushMode::Place ? 0.3f : settings.Radius;
		const auto on = [&](int segment) {
			const float angle = 6.2831853f * static_cast<float>(segment) / static_cast<float>(SEGMENTS);
			return under->Position + (side * std::cos(angle) + ahead * std::sin(angle)) * radius + up * 0.05f;
		};
		const ImU32 colour = settings.Mode == FoliageBrushMode::Erase ? IM_COL32(255, 90, 90, 230)
																	  : IM_COL32(90, 220, 120, 230);
		for (int segment = 0; segment < SEGMENTS; segment++) {
			glm::vec2 a{};
			glm::vec2 b{};
			if (projection.ProjectSegment(on(segment), on(segment + 1), a, b))
				Overlays[viewport].List->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), colour, 1.5f);
		}
	}
}
