// The Terrain panel and the brush it drives in a viewport.

#include "EditorState.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Viewports.hpp>
#include <utility>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::scene::TerrainMatter;

		// How far from the eye the brush reaches, in metres.
		constexpr float BRUSH_REACH = 16'384.0f;
		// Seconds between two dabs of a brush that is held still.
		constexpr double DAB_SECONDS = 0.1;

		struct ListedLayer {
			Entity Instance;
			uint8_t Index = 0;
			std::string Label;
		};
	}

	void Editor::FinishTerrainStroke() {
		TerrainBrushPanel &panel = State->TerrainBrush;
		TerrainBrushPanel::Stroke stroke = std::exchange(panel.Held, {});
		if (!stroke.Active || Universe == nullptr || Commands == nullptr) return;
		size_t bricks = 0;
		Universe->Enter(stroke.World, [&](Store &store) {
			engine::scene::HoldTerrainEdits(store, false);
			if (stroke.Before != nullptr)
				bricks = Commands->RecordTerrain(
					store,
					stroke.World,
					*stroke.Before,
					stroke.Matter == TerrainMatter::Water ? "Paint water" : "Sculpt terrain",
					stroke.Matter
				);
		});
		if (bricks == 0) return;
		MarkModified();
		panel.Status = std::to_string(bricks) + " bricks changed";
	}

	void Editor::DrawTerrainPanel() {
		if (Universe == nullptr) return;
		TerrainBrushPanel &panel = State->TerrainBrush;
		// A stroke ends wherever the button comes up, also over another window or
		// after its viewport closed.
		if (panel.Held.Active &&
			(!ImGui::IsMouseDown(ImGuiMouseButton_Left) || CurrentTool != ToolMode::Sculpt))
			FinishTerrainStroke();
		if (!ShowTerrain) {
			if (CurrentTool == ToolMode::Sculpt) CurrentTool = ToolMode::Select;
			return;
		}
		if (!BeginPanel("Terrain", &ShowTerrain)) {
			ImGui::End();
			return;
		}
		const bool editable =
			Active.IsValid() && !IsRunning(Active) && !IsReplicaWorld(Active) && Commands != nullptr;
		Entity terrain = NULL_ENTITY;
		bool smooth = false;
		size_t bricks = 0;
		size_t waterBricks = 0;
		size_t packedBricks = 0;
		std::vector<ListedLayer> layers;
		if (Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				terrain = engine::scene::TerrainInstanceOf(store);
				smooth = engine::scene::HasSmoothTerrain(store);
				if (smooth) {
					bricks = engine::scene::TerrainSnapshotOf(store, engine::scene::TerrainWait::Never)
								 .Volume->Bricks()
								 .size();
					const auto water = engine::scene::PaintedWaterOf(store).Volume;
					if (water != nullptr) waterBricks = water->Bricks().size();
					packedBricks = engine::scene::TerrainEditsStatisticsOf(store).PackedBricks;
				}
				store.Each<const engine::scene::TerrainLayer>([&](Entity instance,
																  const engine::scene::TerrainLayer &layer) {
					if (store.ClassOf(instance).IsValid())
						layers.push_back(
							{instance,
							 layer.Index,
							 std::to_string(layer.Index) + "  " +
								 std::string(store.InstanceNameOf(instance).Text())}
						);
				});
			});
		std::ranges::sort(layers, {}, [](const ListedLayer &layer) {
			return std::pair(layer.Index, layer.Instance.Id);
		});

		ImGui::BeginDisabled(!editable || terrain == NULL_ENTITY);
		if (ImGui::Checkbox("Smooth ground", &smooth)) {
			engine::game::PropertyValue value;
			value.Type = engine::ecs::PropertyType::Bool;
			value.Bool = smooth;
			bool written = false;
			Universe->Enter(Active, [&](Store &store) {
				written =
					RecordPropertyWrite(store, Active, terrain, "Smooth", value, "Smooth terrain", *Commands);
			});
			if (written) MarkModified();
		}
		ImGui::SetItemTooltip("Off is the grid of the recipe, which no brush edits");
		ImGui::SameLine();
		if (ImGui::Button("Edit terrain")) Select(Active, terrain, false);
		ImGui::SetItemTooltip("Select it. Properties has its recipe, voxel size and how far it is drawn");

		const auto held = std::ranges::find(layers, panel.Brush.Layer, &ListedLayer::Index);
		if (held == layers.end()) panel.Brush.Layer = engine::scene::TERRAIN_NATURAL;
		ImGui::SetNextItemWidth(engine::ui::Scaled(220.0f));
		if (ImGui::BeginCombo(
				"##layer", held != layers.end() ? held->Label.c_str() : "by the layers' rules"
			)) {
			if (ImGui::Selectable("by the layers' rules", held == layers.end()))
				panel.Brush.Layer = engine::scene::TERRAIN_NATURAL;
			for (const ListedLayer &layer : layers) {
				ImGui::PushID(static_cast<int>(layer.Instance.Id));
				if (ImGui::Selectable(layer.Label.c_str(), layer.Index == panel.Brush.Layer))
					panel.Brush.Layer = layer.Index;
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		ImGui::SetItemTooltip("What raised and painted ground is made of");
		ImGui::SameLine();
		if (ImGui::Button("New layer")) {
			const auto recording = Commands->TryBeginRecording("Create terrain layer");
			Entity made = NULL_ENTITY;
			if (!recording) {
				panel.Status = "finish the active edit first";
			} else {
				Universe->Enter(Active, [&](Store &store) {
					made = store.CreateInstance(engine::ecs::Classes::Find(Name("TerrainLayer")), "Layer");
					if (made == NULL_ENTITY) return;
					(void)store.SetParent(made, terrain);
					// The first index no other layer has.
					uint8_t index = 0;
					while (std::ranges::find(layers, index, &ListedLayer::Index) != layers.end())
						++index;
					if (index < engine::scene::MAXIMUM_TERRAIN_LAYERS)
						store.GetMutable<engine::scene::TerrainLayer>(made)->Index = index;
					Commands->RecordCreate(store, Active, made, "Create terrain layer");
				});
				FinishRecording(
					*recording, made != NULL_ENTITY ? FinishOperation::Commit : FinishOperation::Cancel
				);
			}
			if (made != NULL_ENTITY) {
				MarkModified();
				Select(Active, made, false);
			}
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(held == layers.end());
		if (ImGui::Button("Edit")) Select(Active, held->Instance, false);
		ImGui::SetItemTooltip("Select it. Properties has its material, slopes and heights");
		ImGui::EndDisabled();

		bool sculpting = CurrentTool == ToolMode::Sculpt;
		ImGui::BeginDisabled(!smooth);
		if (ImGui::Checkbox("Sculpt", &sculpting))
			CurrentTool = sculpting ? ToolMode::Sculpt : ToolMode::Select;
		ImGui::SetItemTooltip("Drag in the viewport. Shift digs where the brush raises, and the other way");
		ImGui::EndDisabled();
		const auto matter = [&](TerrainMatter value, const char *name, const char *tip) {
			ImGui::SameLine();
			if (ImGui::RadioButton(name, panel.Brush.Matter == value)) panel.Brush.Matter = value;
			ImGui::SetItemTooltip("%s", tip);
		};
		matter(TerrainMatter::Ground, "Ground", "The brush shapes and paints the ground");
		matter(
			TerrainMatter::Water,
			"Water",
			"The brush puts water that stays where it is, over ground or in the air"
		);
		const bool water = panel.Brush.Matter == TerrainMatter::Water;
		if (water && panel.Brush.Mode == TerrainBrushMode::Paint) panel.Brush.Mode = TerrainBrushMode::Raise;
		constexpr std::pair<TerrainBrushMode, const char *> MODES[] = {
			{TerrainBrushMode::Raise, "Raise"},
			{TerrainBrushMode::Dig, "Dig"},
			{TerrainBrushMode::Smooth, "Smooth"},
			{TerrainBrushMode::Flatten, "Flatten"},
			{TerrainBrushMode::Paint, "Paint"},
		};
		for (const auto &[mode, name] : MODES) {
			if (mode != TerrainBrushMode::Raise) ImGui::SameLine();
			ImGui::BeginDisabled(water && mode == TerrainBrushMode::Paint);
			if (ImGui::RadioButton(name, panel.Brush.Mode == mode)) panel.Brush.Mode = mode;
			if (water && mode == TerrainBrushMode::Flatten)
				ImGui::SetItemTooltip("Fills a pool up to the height the stroke began at");
			ImGui::EndDisabled();
		}
		ImGui::SetNextItemWidth(engine::ui::Scaled(140.0f));
		ImGui::SliderFloat(
			"Radius",
			&panel.Brush.Radius,
			0.5f,
			100.0f,
			"%.1f m",
			ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp
		);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(100.0f));
		ImGui::SliderFloat(
			"Strength", &panel.Brush.Strength, 0.02f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp
		);
		ImGui::SameLine();
		ImGui::Checkbox("Box", &panel.Brush.Box);
		ImGui::EndDisabled();

		ImGui::Text("%zu edited bricks, %zu of water", bricks, waterBricks);
		if (packedBricks != 0) {
			ImGui::SameLine();
			ImGui::Text("and %zu packed", packedBricks);
			ImGui::SetItemTooltip("Edits far from the camera. They come back when it goes there");
		}
		if (!editable && Active.IsValid()) ImGui::TextUnformatted("Stop the world to sculpt it.");
		if (!panel.Status.empty()) ImGui::TextUnformatted(panel.Status.c_str());
		ImGui::End();
	}

	void Editor::SculptTerrain(size_t viewport, const PanelProjection &projection) {
		TerrainBrushPanel &panel = State->TerrainBrush;
		const engine::world::WorldId world = ViewportWorld(viewport);
		if (CurrentTool != ToolMode::Sculpt || Universe == nullptr || Commands == nullptr ||
			!world.IsValid() || world != Active || IsRunning(world) || IsReplicaWorld(world))
			return;
		const bool holding = panel.Held.Active && panel.Held.Viewport == viewport;
		const bool hovered = PanelHovered(viewport) && !ViewControlHeld;
		if (!holding && (!hovered || panel.Held.Active)) return;
		const ImGuiIO &io = ImGui::GetIO();
		const glm::vec2 pointer(io.MousePos.x, io.MousePos.y);
		if (!projection.ContainsPanel(pointer)) return;

		TerrainBrushSettings settings = panel.Brush;
		if (io.KeyShift && settings.Mode == TerrainBrushMode::Raise)
			settings.Mode = TerrainBrushMode::Dig;
		else if (io.KeyShift && settings.Mode == TerrainBrushMode::Dig)
			settings.Mode = TerrainBrushMode::Raise;
		std::optional<BrushGround> under;
		Universe->Enter(world, [&](Store &store) {
			under = SmoothGroundUnderRay(store, projection.PanelToRay(pointer), BRUSH_REACH, settings.Matter);
			if (!under) return;
			if (!panel.Held.Active && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
				panel.Held = {};
				panel.Held.Active = true;
				panel.Held.Viewport = viewport;
				panel.Held.World = world;
				panel.Held.Level = under->Position.Y;
				panel.Held.Matter = settings.Matter;
				panel.Held.Before =
					settings.Matter == TerrainMatter::Water
						? engine::scene::PaintedWaterOf(store).Volume
						: engine::scene::TerrainSnapshotOf(store, engine::scene::TerrainWait::Never).Volume;
				// The end of the stroke compares all of the ground with this.
				engine::scene::HoldTerrainEdits(store, true);
			}
			// A key or a click elsewhere does not turn a stroke into one of the other matter.
			settings.Matter = panel.Held.Active ? panel.Held.Matter : settings.Matter;
			if (!panel.Held.Active || panel.Held.World != world) return;
			const double now = ImGui::GetTime();
			// Held still it goes on, at a pace that does not follow the frame rate.
			if (panel.Held.Last && now - panel.Held.Seconds < DAB_SECONDS &&
				(*panel.Held.Last - under->Position).Magnitude() < settings.Radius * 0.35f)
				return;
			panel.Held.Last = under->Position;
			panel.Held.Seconds = now;
			BringUnderBrush(store, *under, settings, panel.Held.Before);
			if (!DabTerrain(store, *under, settings, panel.Held.Level))
				panel.Status = "the brush is too large for this voxel size, or the ground is full";
		});
		if (!under || viewport >= Overlays.size() || Overlays[viewport].List == nullptr) return;

		// The brush, lying on the ground it is over.
		constexpr int SEGMENTS = 48;
		const Vector3 up = under->Normal;
		const Vector3 side =
			(std::abs(up.X) < 0.9f ? Vector3{1.0f, 0.0f, 0.0f} : Vector3{0.0f, 0.0f, 1.0f}).Cross(up).Unit();
		const Vector3 ahead = up.Cross(side);
		const auto on = [&](int segment) {
			const float angle = 6.2831853f * static_cast<float>(segment) / static_cast<float>(SEGMENTS);
			return under->Position + (side * std::cos(angle) + ahead * std::sin(angle)) * settings.Radius +
				   up * 0.05f;
		};
		const ImU32 colour = settings.Mode == TerrainBrushMode::Dig	   ? IM_COL32(255, 90, 90, 230)
							 : settings.Matter == TerrainMatter::Water ? IM_COL32(90, 170, 255, 230)
																	   : IM_COL32(230, 200, 90, 230);
		for (int segment = 0; segment < SEGMENTS; segment++) {
			glm::vec2 a{};
			glm::vec2 b{};
			if (projection.ProjectSegment(on(segment), on(segment + 1), a, b))
				Overlays[viewport].List->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), colour, 1.5f);
		}
	}
}
