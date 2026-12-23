// The Vegetation panel: the world's layers, the species the chosen one grows, an
// editor for one species with a picture of the plant, and maps of the climate.
//
// A layer's own numbers are properties of its instance, so choosing one selects it
// and the Properties panel edits them. A recipe is stored when a widget is let go,
// once, and until then only the picture follows it.

#include "VegetationPanel.hpp"

#include "EditorState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/ui/Fields.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Colour.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <imgui.h>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Widgets.hpp>
#include <utility>

namespace studio {
	namespace {
		using engine::core::Color3;
		using engine::core::Name;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::vegetation::SpeciesField;
		using engine::vegetation::SpeciesFieldKind;
		using engine::vegetation::SpeciesRecipe;

		// Who owns the picture's mesh, shader and captures in the renderer.
		const Name PREVIEW_OWNER("studio.vegetation");
		const Name PREVIEW_SHADER("studio.vegetation/plant");
		constexpr uint32_t PICTURE_SIDE = 384;
		// Frames a capture waits after the last, so the draw data that shows the
		// older one has retired.
		constexpr uint32_t CAPTURE_SPACING = 4;
		constexpr uint32_t CLIMATE_SIDE = 80;
		constexpr std::array<float, 4> CLIMATE_EXTENTS{64.0f, 256.0f, 1024.0f, 4096.0f};

		struct WorldEdit {
			std::string Description;
			std::function<bool(Store &, WorldId, CommandLog &)> Apply;
		};

		template <class Enum, size_t COUNT> void Choice(const char *label, Enum &value) {
			if (!ImGui::BeginCombo(label, engine::vegetation::Describe(value).data())) return;
			for (size_t index = 0; index < COUNT; index++) {
				const auto option = static_cast<Enum>(index);
				if (ImGui::Selectable(engine::vegetation::Describe(option).data(), option == value))
					value = option;
			}
			ImGui::EndCombo();
		}

		// The widget of one number, colour or band.
		void Field(const SpeciesField &field, SpeciesRecipe &recipe) {
			float *slot = field.Slot(recipe);
			const float range = field.Maximum - field.Minimum;
			ImGui::PushID(field.Name.data());
			ImGui::SetNextItemWidth(-1.0f);
			switch (field.Kind) {
			case SpeciesFieldKind::Number:
				// Finer near zero, where a blade's width and a leaf's length are.
				ImGui::SliderFloat(
					"##value",
					slot,
					field.Minimum,
					field.Maximum,
					"%.3g",
					ImGuiSliderFlags_AlwaysClamp |
						(range > 5.0f && field.Minimum >= 0.0f ? ImGuiSliderFlags_Logarithmic : 0)
				);
				break;
			case SpeciesFieldKind::Count: {
				int count = static_cast<int>(*slot);
				if (ImGui::DragInt(
						"##value",
						&count,
						std::max(range / 600.0f, 0.05f),
						static_cast<int>(field.Minimum),
						static_cast<int>(field.Maximum),
						"%d",
						ImGuiSliderFlags_AlwaysClamp
					))
					*slot = static_cast<float>(count);
				break;
			}
			case SpeciesFieldKind::Colour: {
				const Color3 shown = engine::vegetation::EncodedColour({slot[0], slot[1], slot[2]});
				float parts[3] = {shown.R, shown.G, shown.B};
				if (ImGui::ColorEdit3("##value", parts, ImGuiColorEditFlags_DisplayHex)) {
					const Color3 chosen = engine::vegetation::DecodedColour({parts[0], parts[1], parts[2]});
					slot[0] = chosen.R;
					slot[1] = chosen.G;
					slot[2] = chosen.B;
				}
				break;
			}
			case SpeciesFieldKind::Band:
				if (ImGui::DragFloat4(
						"##value",
						slot,
						std::min(range, 200.0f) / 400.0f,
						field.Minimum,
						field.Maximum,
						"%.3g",
						ImGuiSliderFlags_AlwaysClamp
					))
					std::sort(slot, slot + 4);
				break;
			}
			ImGui::PopID();
		}

		// Every parameter, a heading for each group.
		void DrawFields(SpeciesRecipe &recipe) {
			Choice<engine::vegetation::PlantForm, engine::vegetation::PLANT_FORM_COUNT>("Form", recipe.Form);
			Choice<engine::vegetation::Stratum, engine::vegetation::STRATUM_COUNT>("Stratum", recipe.Layer);
			Choice<engine::vegetation::CrownShape, engine::vegetation::CROWN_SHAPE_COUNT>(
				"Crown", recipe.Crown
			);
			Choice<engine::vegetation::LeafShape, engine::vegetation::LEAF_SHAPE_COUNT>("Leaf", recipe.Leaf);
			const auto fields = engine::vegetation::SpeciesFields();
			for (size_t at = 0; at < fields.size();) {
				const std::string_view group = fields[at].Group;
				size_t end = at;
				while (end < fields.size() && fields[end].Group == group)
					end++;
				const std::string heading(group);
				if (ImGui::CollapsingHeader(
						heading.c_str(), group == "Size" ? ImGuiTreeNodeFlags_DefaultOpen : 0
					) &&
					ImGui::BeginTable(heading.c_str(), 2, ImGuiTableFlags_SizingStretchProp)) {
					ImGui::TableSetupColumn(
						"name", ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(110.0f)
					);
					ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
					for (size_t index = at; index < end; index++) {
						const SpeciesField &field = fields[index];
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::AlignTextToFramePadding();
						ImGui::TextUnformatted(field.Name.data(), field.Name.data() + field.Name.size());
						ImGui::SetItemTooltip(
							"%.*s", static_cast<int>(field.Description.size()), field.Description.data()
						);
						ImGui::TableNextColumn();
						Field(field, recipe);
					}
					ImGui::EndTable();
				}
				at = end;
			}
		}

		void Count(size_t value) {
			ImGui::TableNextColumn();
			if (value >= 1000000)
				ImGui::Text("%.2fM", static_cast<double>(value) / 1e6);
			else if (value >= 10000)
				ImGui::Text("%.1fk", static_cast<double>(value) / 1e3);
			else
				ImGui::Text("%zu", value);
		}

		// The world's layers. Answers the one clicked.
		Entity DrawLayers(const std::vector<VegetationLayerRow> &rows, Entity chosen) {
			Entity clicked;
			constexpr ImGuiTableFlags FLAGS =
				ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY;
			const float height = ImGui::GetTextLineHeightWithSpacing() *
								 static_cast<float>(std::clamp<size_t>(rows.size() + 1, 2, 7));
			if (!ImGui::BeginTable("layers", 9, FLAGS, ImVec2(0.0f, height))) return clicked;
			ImGui::TableSetupScrollFreeze(0, 1);
			for (const char *column : {"Layer", "Mask", "Grows"})
				ImGui::TableSetupColumn(column, ImGuiTableColumnFlags_WidthStretch);
			for (const char *column : {"Trees", "Ground", "Triangles", "MB", "Place ms", "Grow ms"})
				ImGui::TableSetupColumn(column, ImGuiTableColumnFlags_WidthFixed, engine::ui::Scaled(58.0f));
			ImGui::TableHeadersRow();
			for (const VegetationLayerRow &row : rows) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::PushID(static_cast<int>(row.Entity.Id));
				if (ImGui::Selectable(
						row.Name.c_str(), row.Entity == chosen, ImGuiSelectableFlags_SpanAllColumns
					))
					clicked = row.Entity;
				ImGui::PopID();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(Label(row.Layer.Mask, "terrain"));
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(
					!row.Layer.Enabled			 ? "off"
					: !row.Layer.Species.empty() ? row.Layer.Species.c_str()
												 : Label(row.Layer.Biome, "Temperate Forest")
				);
				Count(row.Stats.Trees);
				Count(row.Stats.GroundPlants);
				Count(row.Stats.Triangles);
				ImGui::TableNextColumn();
				ImGui::Text(
					"%.1f", static_cast<double>(row.Stats.MeshBytes + row.Stats.PlantBytes) / 1048576.0
				);
				ImGui::TableNextColumn();
				ImGui::Text("%.2f", row.Stats.MeanPlaceMilliseconds);
				ImGui::TableNextColumn();
				ImGui::Text("%.2f", row.Stats.MeanGrowMilliseconds);
			}
			ImGui::EndTable();
			return clicked;
		}
	}

	void PlantPreview::Request(
		const SpeciesRecipe &recipe, const engine::vegetation::PlantOptions &options, size_t level
	) {
		uint64_t key = engine::vegetation::SpeciesSignature(recipe);
		for (const uint64_t part :
			 {options.Seed,
			  uint64_t(std::bit_cast<uint32_t>(options.Age)),
			  uint64_t(std::bit_cast<uint32_t>(options.Season)),
			  uint64_t(level)})
			key = (key ^ part) * 0x9e3779b97f4a7c15ull;
		if (key == Asked) return;
		Asked = key;
		Next = Order{recipe, options, level, key};
	}

	void PlantPreview::Poll() {
		if (Work) {
			Work->Scope.Poll();
			if (Work->Result.Ready()) {
				if (!Work->Result.Failed()) {
					Grown grown = Work->Result.Take();
					if (Store == nullptr) {
						Store = std::make_unique<engine::ecs::Store>("studio.vegetation");
						Holder = Store->CreateInstance(engine::scene::EditableMeshClass(), "Plant");
						Content = engine::scene::EditableMeshContentName(*Store, Holder);
					}
					Count = grown.Plant.Mesh.Geometry.Indices.size() / 3;
					Half = (grown.Plant.Maximum - grown.Plant.Minimum) * 0.5f;
					Took = grown.Milliseconds;
					const auto *held = Store->Get<engine::scene::EditableMesh>(Holder);
					(void)engine::scene::CommitEditableMesh(
						*Store, Holder, std::move(grown.Plant.Mesh), held != nullptr ? held->Revision : 0
					);
					Ready++;
				}
				Work.reset();
			}
		}
		if (Work || !Next) return;
		Work.emplace();
		Work->Result = Work->Scope.Start("studio.grow-plant", [order = std::move(*Next)] {
			const auto start = std::chrono::steady_clock::now();
			Grown grown;
			grown.Plant = engine::vegetation::GrowPlantMesh(order.Recipe, order.Options, order.Level);
			grown.Milliseconds =
				std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
			return grown;
		});
		Next.reset();
	}

	void PlantPreview::Stop() {
		Next.reset();
		Work.reset();
	}

	void Editor::DrawVegetation() {
		VegetationPanel &panel = State->Vegetation;
		panel.PictureWanted = false;
		if (!ShowVegetation || Universe == nullptr) return;
		if (!BeginPanel("Vegetation", &ShowVegetation)) {
			ImGui::End();
			return;
		}
		panel.PictureAge++;
		const bool editable = Active.IsValid() && !IsReplicaWorld(Active) && Commands != nullptr;

		// --- read ---------------------------------------------------------------
		std::vector<VegetationLayerRow> rows;
		std::vector<std::string> grown;
		std::vector<std::string> known;
		std::optional<SpeciesRecipe> held;
		std::string problem;
		bool stored = false;
		engine::world::WorldPoint eye;
		if (Active.IsValid())
			Universe->Enter(Active, [&](Store &store) {
				rows = VegetationLayersOf(store);
				if (std::ranges::find(rows, panel.Layer, &VegetationLayerRow::Entity) == rows.end())
					panel.Layer = rows.empty() ? NULL_ENTITY : rows.front().Entity;
				known = engine::vegetation::SpeciesNames(store);
				if (const auto *layer = store.Get<engine::vegetation::VegetationLayer>(panel.Layer))
					grown = SpeciesNamesOf(store, *layer);
				else
					grown = known;
				if (std::ranges::find(known, panel.Species) == known.end())
					panel.Species = grown.empty() ? known.front() : grown.front();
				SpeciesRecipe recipe;
				if (engine::vegetation::FindSpecies(store, panel.Species, recipe, &problem))
					held = std::move(recipe);
				stored = engine::vegetation::SpeciesInstance(store, panel.Species) != NULL_ENTITY;
				eye = engine::world::WorldPointOf(store, CameraFrame.Position);
			});
		const auto chosen = std::ranges::find(rows, panel.Layer, &VegetationLayerRow::Entity);

		// --- layers -------------------------------------------------------------
		std::optional<WorldEdit> edit;
		ImGui::SetNextItemWidth(engine::ui::Scaled(150.0f));
		(void)engine::ui::TextField("##mask", panel.Mask, "mask; empty for terrain");
		ImGui::SameLine();
		ImGui::BeginDisabled(!editable);
		if (ImGui::Button("New layer"))
			edit = {"Create vegetation layer", [&panel](Store &store, WorldId world, CommandLog &commands) {
						const Entity made = CreateVegetationLayer(store, world, commands, Name(panel.Mask));
						if (made != NULL_ENTITY) panel.Layer = made;
						return made != NULL_ENTITY;
					}};
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(chosen == rows.end());
		const bool refresh = ImGui::Button("Grow again");
		ImGui::EndDisabled();
		if (chosen != rows.end() && chosen->Cleared > 0) {
			ImGui::SameLine();
			ImGui::BeginDisabled(!editable);
			if (ImGui::Button("Restore cleared"))
				edit = {
					"Grow back what was cleared",
					[layer = panel.Layer](Store &store, WorldId world, CommandLog &commands) {
						return RestoreCleared(store, world, layer, commands);
					}
				};
			ImGui::EndDisabled();
			ImGui::SetItemTooltip("%zu cleared places", chosen->Cleared);
		}
		ImGui::SameLine();
		ImGui::Checkbox("Climate maps", &panel.ShowClimate);
		if (chosen != rows.end() && chosen->Stats.Waiting > 0) {
			ImGui::SameLine();
			ImGui::TextDisabled("%zu of %zu chunks growing", chosen->Stats.Waiting, chosen->Stats.Chunks);
		}
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}
		if (const Entity clicked = DrawLayers(rows, panel.Layer); clicked != NULL_ENTITY) {
			panel.Layer = clicked;
			Select(Active, clicked, false);
		}
		if (panel.ShowClimate && chosen != rows.end()) DrawVegetationClimate(chosen->Layer, eye);

		// --- species ------------------------------------------------------------
		const float listWidth = engine::ui::Scaled(150.0f);
		ImGui::BeginChild("species", ImVec2(listWidth, 0.0f), ImGuiChildFlags_None);
		std::optional<std::vector<std::string>> regrown;
		if (chosen != rows.end()) {
			ImGui::BeginDisabled(!editable);
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##add", "Add species")) {
				(void)engine::ui::TextField("##filter", panel.SpeciesFilter, "filter");
				for (const std::string &name : known) {
					int score = 0;
					if (std::ranges::find(grown, name) != grown.end() ||
						(!panel.SpeciesFilter.empty() && !FuzzyMatch(panel.SpeciesFilter, name, score)))
						continue;
					if (!ImGui::Selectable(name.c_str())) continue;
					regrown = grown;
					regrown->push_back(name);
					panel.Species = name;
				}
				ImGui::EndCombo();
			}
			ImGui::EndDisabled();
		}
		for (const std::string &name : grown) {
			ImGui::PushID(name.c_str());
			if (ImGui::Selectable(name.c_str(), name == panel.Species)) panel.Species = name;
			if (chosen != rows.end() && editable && grown.size() > 1 &&
				ImGui::BeginPopupContextItem("##row")) {
				if (ImGui::Selectable("Remove from layer")) {
					regrown = grown;
					std::erase(*regrown, name);
				}
				ImGui::EndPopup();
			}
			ImGui::PopID();
		}
		if (regrown)
			edit = {
				"Change a layer's species",
				[layer = panel.Layer,
				 names = std::move(*regrown)](Store &store, WorldId world, CommandLog &commands) {
					return SetLayerSpecies(store, world, layer, commands, names);
				}
			};
		ImGui::EndChild();
		ImGui::SameLine();

		ImGui::BeginChild("editor", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
		if (held) {
			// The world's recipe, unless a widget holds a newer one.
			if (!panel.Draft || panel.Draft->Name != held->Name || !ImGui::IsAnyItemActive())
				panel.Draft = *held;
			SpeciesRecipe &draft = *panel.Draft;
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(draft.Name.c_str());
			ImGui::SameLine();
			ImGui::BeginDisabled(!editable);
			if (ImGui::Button("Copy"))
				edit = {
					"Copy a plant species",
					[&panel, copy = *held, layer = panel.Layer, names = grown](
						Store &store, WorldId world, CommandLog &commands
					) mutable {
						copy.Name = FreeSpeciesName(store, copy.Name);
						if (!EditSpecies(store, world, commands, copy)) return false;
						panel.Species = copy.Name;
						names.push_back(copy.Name);
						if (layer != NULL_ENTITY) (void)SetLayerSpecies(store, world, layer, commands, names);
						return true;
					}
				};
			ImGui::SetItemTooltip("Makes a species of its own from this one and grows it here");
			ImGui::SameLine();
			ImGui::BeginDisabled(!stored);
			if (ImGui::Button("Reset"))
				edit = {
					"Reset a plant species",
					[name = draft.Name](Store &store, WorldId world, CommandLog &commands) {
						return ResetSpecies(store, world, commands, name);
					}
				};
			ImGui::EndDisabled();
			ImGui::SetItemTooltip("Forgets this world's recipe");
			ImGui::EndDisabled();
			if (!problem.empty()) {
				ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
				ImGui::TextWrapped("The stored recipe was refused: %s", problem.c_str());
				ImGui::PopStyleColor();
			}

			DrawVegetationPlant(draft, chosen != rows.end() ? chosen->Layer.Season : 0.25f);
			ImGui::BeginDisabled(!editable);
			ImGui::BeginChild("fields", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
			DrawFields(draft);
			ImGui::EndChild();
			ImGui::EndDisabled();
			if (!edit && editable && draft != *held && !ImGui::IsAnyItemActive())
				edit = {
					"Edit a plant species",
					[recipe = draft](Store &store, WorldId world, CommandLog &commands) mutable {
						engine::vegetation::ClampSpecies(recipe);
						return EditSpecies(store, world, commands, recipe);
					}
				};
		}
		ImGui::EndChild();
		ImGui::End();

		// --- write --------------------------------------------------------------
		if (refresh)
			Universe->Enter(Active, [&](Store &store) {
				engine::vegetation::RefreshVegetation(store, panel.Layer);
			});
		if (!edit || !editable) return;
		const auto recording = Commands->TryBeginRecording(edit->Description);
		bool changed = false;
		if (recording) {
			Universe->Enter(Active, [&](Store &store) { changed = edit->Apply(store, Active, *Commands); });
			FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
		}
		if (changed) MarkModified();
		panel.Status = recording ? (changed ? "" : "nothing changed") : "finish the active edit first";
	}

	void Editor::DrawVegetationPlant(const SpeciesRecipe &recipe, float season) {
		VegetationPanel &panel = State->Vegetation;
		engine::vegetation::PlantOptions options;
		options.Seed = static_cast<uint64_t>(std::max(panel.Seed, 0));
		options.Age = panel.Age;
		options.Season = season;
		panel.Plant.Request(recipe, options, static_cast<size_t>(panel.Level));
		panel.Plant.Poll();

		const float side = std::min(ImGui::GetContentRegionAvail().x * 0.5f, engine::ui::Scaled(260.0f));
		if (panel.PictureHandle != nullptr && side > 8.0f) {
			ImGui::Image(ImTextureRef(panel.PictureHandle), ImVec2(side, side));
			if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
				panel.Orbit += ImGui::GetIO().MouseDelta.x * 0.01f;
			ImGui::SetItemTooltip("Drag to turn");
		} else {
			ImGui::Dummy(ImVec2(side, side));
		}
		ImGui::SameLine();
		ImGui::BeginGroup();
		ImGui::PushItemWidth(engine::ui::Scaled(110.0f));
		ImGui::DragInt("Individual", &panel.Seed, 0.1f, 0, 1000000, "%d", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat("Age", &panel.Age, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderInt(
			"Level",
			&panel.Level,
			0,
			static_cast<int>(engine::vegetation::PLANT_LEVELS) - 1,
			"%d",
			ImGuiSliderFlags_AlwaysClamp
		);
		ImGui::PopItemWidth();
		ImGui::Text("%zu triangles", panel.Plant.Triangles());
		ImGui::Text("%.2f m tall", panel.Plant.HalfExtent().Y * 2.0f);
		ImGui::Text("%.1f ms to grow", panel.Plant.Milliseconds());
		if (panel.Plant.Growing()) ImGui::TextDisabled("growing");
		if (!panel.ShaderError.empty()) ImGui::TextWrapped("%s", panel.ShaderError.c_str());
		ImGui::EndGroup();
		panel.PictureWanted =
			panel.Plant.Mesh().IsValid() && panel.ShaderError.empty() &&
			(panel.PicturedRevision != panel.Plant.Revision() || panel.PicturedOrbit != panel.Orbit);
	}

	void Editor::DrawVegetationClimate(
		const engine::vegetation::VegetationLayer &layer, const engine::world::WorldPoint &eye
	) {
		VegetationPanel &panel = State->Vegetation;
		// Moving the camera a little must not redraw four maps.
		const double step = double(panel.ClimateExtent) / 8.0;
		const engine::world::WorldPoint centre{
			std::round(eye.X / step) * step, std::round(eye.Y / 4.0) * 4.0, std::round(eye.Z / step) * step
		};
		const bool moved = centre.X != panel.ClimateCentre.X || centre.Y != panel.ClimateCentre.Y ||
						   centre.Z != panel.ClimateCentre.Z;
		if (moved || panel.ClimateLayer != layer || panel.ClimateDrawnExtent != panel.ClimateExtent) {
			ENGINE_PROFILE_CAT("vegetation climate maps", engine::core::ProfileCategory::Interface);
			for (size_t index = 0; index < CLIMATE_MAPS; index++) {
				ClimatePicture &map = panel.Climate[index];
				map = DrawClimate(
					layer, static_cast<ClimateMap>(index), centre, panel.ClimateExtent, CLIMATE_SIDE
				);
				if (Renderer.Backend().Device == nullptr) continue;
				const Name key("studio.vegetation/climate" + std::to_string(index));
				engine::assets::TextureData shape;
				shape.Width = map.Texture.Width;
				shape.Height = map.Texture.Height;
				shape.Format = map.Texture.Format;
				if (Renderer.RefillTexture(key, shape, map.Texture.Pixels))
					panel.ClimateHandles[index] = Renderer.TextureHandle(key);
			}
			panel.ClimateLayer = layer;
			panel.ClimateCentre = centre;
			panel.ClimateDrawnExtent = panel.ClimateExtent;
		}

		const float gap = ImGui::GetStyle().ItemSpacing.x;
		const float side = std::min(
			engine::ui::Scaled(150.0f),
			(ImGui::GetContentRegionAvail().x - gap * float(CLIMATE_MAPS - 1)) / float(CLIMATE_MAPS)
		);
		for (size_t index = 0; index < CLIMATE_MAPS; index++) {
			if (index > 0) ImGui::SameLine();
			const auto map = static_cast<ClimateMap>(index);
			const ClimatePicture &picture = panel.Climate[index];
			ImGui::BeginGroup();
			if (panel.ClimateHandles[index] != nullptr)
				ImGui::Image(ImTextureRef(panel.ClimateHandles[index]), ImVec2(side, side));
			else
				ImGui::Dummy(ImVec2(side, side));
			ImGui::TextUnformatted(Describe(map));
			if (map == ClimateMap::Temperature)
				ImGui::TextDisabled("%.1f to %.1f C", picture.Low, picture.High);
			else if (map != ClimateMap::GroundColour)
				ImGui::TextDisabled("%.2f to %.2f", picture.Low, picture.High);
			ImGui::EndGroup();
		}
		ImGui::SetNextItemWidth(engine::ui::Scaled(90.0f));
		const std::string shown = std::to_string(static_cast<int>(panel.ClimateExtent)) + " m";
		if (ImGui::BeginCombo("Across, around the camera", shown.c_str())) {
			for (const float extent : CLIMATE_EXTENTS)
				if (ImGui::Selectable(
						(std::to_string(static_cast<int>(extent)) + " m").c_str(),
						extent == panel.ClimateExtent
					))
					panel.ClimateExtent = extent;
			ImGui::EndCombo();
		}
	}

	bool Editor::RenderVegetationPreviewSlot() {
		using namespace engine;
		VegetationPanel &panel = State->Vegetation;
		if (!panel.PictureWanted || Renderer.Backend().Device == nullptr ||
			panel.PictureAge < CAPTURE_SPACING)
			return false;
		ENGINE_PROFILE_CAT("vegetation preview", core::ProfileCategory::Render);
		// Compiled here rather than by a world, because no part of any world wears
		// this one. The wind's vertex stage is left out: the picture is a still.
		if (!panel.ShaderTried) {
			panel.ShaderTried = true;
			const auto modules = [](std::string_view module) -> std::optional<std::string> {
				if (const auto text = scene::StockShaderModule(module)) return std::string(*text);
				return std::nullopt;
			};
			const render::ShaderAssembly assembled = render::AssembleShader(
				PREVIEW_SHADER.Text(), *scene::StockSurfaceShader(vegetation::PLANT_SHADER), modules
			);
			const auto forward = MaterialPreviewCompiler.Compile(
				assembled.Forward, render::ShaderStage::Fragment, PREVIEW_SHADER.Text()
			);
			const auto gbuffer = MaterialPreviewCompiler.Compile(
				assembled.GBuffer, render::ShaderStage::Fragment, PREVIEW_SHADER.Text()
			);
			if (!assembled.Error.empty())
				panel.ShaderError = assembled.Error;
			else if (forward.Failed || gbuffer.Failed)
				panel.ShaderError = forward.Failed ? forward.Error : gbuffer.Error;
			else if (!Renderer.AddMaterialShader(PREVIEW_SHADER, forward.SpirV, PREVIEW_OWNER, gbuffer.SpirV))
				panel.ShaderError = "the renderer refused the plants' shader";
			if (!panel.ShaderError.empty()) return false;
		}
		(void)EditableMeshes.Refresh(panel.Plant.World(), Renderer, PREVIEW_OWNER);
		if (LastPostProcessShader.IsValid()) {
			Renderer.ClearPostProcessShader();
			LastPostProcessShader = {};
		}

		scene::DrawInstance instance;
		instance.Mesh = panel.Plant.Mesh();
		instance.HalfExtent = panel.Plant.HalfExtent();
		instance.Shader = PREVIEW_SHADER;
		instance.Tint = {vegetation::PLANT_TINT, vegetation::PLANT_TINT, vegetation::PLANT_TINT};
		const float radius = std::max(0.02f, instance.HalfExtent.Magnitude());
		const Vector3 direction{std::cos(panel.Orbit), 0.28f, std::sin(panel.Orbit)};

		scene::Camera camera;
		camera.FieldOfViewRadians = 0.6109f;
		camera.NearPlane = std::max(0.002f, radius * 0.01f);
		camera.FarPlane = radius * 100.0f;
		render::SceneTarget target;
		target.Width = target.Height = PICTURE_SIDE;
		render::View view;
		view.Camera = camera;
		view.CameraFrame = core::CFrame::LookAt(
			direction.Unit() * (radius / std::tan(camera.FieldOfViewRadians * 0.5f) * 1.05f), {}
		);
		view.Instances = std::span<const scene::DrawInstance>(&instance, 1);
		view.Target = &target;
		view.Slot = PreviewSlot();
		view.WorldName = PREVIEW_OWNER;
		view.ContentOwner = PREVIEW_OWNER;
		Renderer.Render(std::span<const render::View>(&view, 1), Overlay, nullptr, true, &Interface);

		const int next = panel.PictureShown == 0 ? 1 : 0;
		if (!panel.Pictures[next].IsValid())
			panel.Pictures[next] = core::Name("studio.vegetation/picture" + std::to_string(next));
		if (render::CaptureSceneTexture(Renderer, PreviewSlot(), panel.Pictures[next]))
			if (void *handle = Renderer.TextureHandle(panel.Pictures[next]); handle != nullptr) {
				panel.PictureHandle = handle;
				panel.PictureShown = next;
				panel.PicturedRevision = panel.Plant.Revision();
				panel.PicturedOrbit = panel.Orbit;
			}
		panel.PictureAge = 0;
		return true;
	}
}
