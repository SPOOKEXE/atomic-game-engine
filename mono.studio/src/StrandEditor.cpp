#include "StrandEditor.hpp"

#include "EditorState.hpp"
#include "PartMaterials.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <numbers>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <vector>

namespace studio {
	namespace {
		using engine::core::Color3;
		using engine::core::Name;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::scene::StrandField;
		using engine::scene::StrandStyle;

		// Who owns the picture's meshes, shader and captures in the renderer.
		const Name STRAND_OWNER("studio.strand-editor");
		const Name STRAND_SHADER("studio.strand-editor/coat");
		constexpr uint32_t STRAND_PICTURE = 512;
		// Frames a capture waits after the last, so the draw data that shows the older one
		// has retired.
		constexpr uint32_t STRAND_SPACING = 4;
		// The widest a strand may be, which is the edge of the side view.
		constexpr float WIDEST = 1.5f;

		const char *const STRAND_SHAPES[] = {"Ball", "Block", "Head"};

		ImU32 StrandInk(const Color3 &colour) {
			const auto channel = [](float value) {
				return std::pow(std::clamp(value, 0.0f, 1.0f), 1.0f / 2.2f);
			};
			return ImGui::GetColorU32(ImVec4(channel(colour.R), channel(colour.G), channel(colour.B), 1.0f));
		}

		Color3 StrandGradient(const StrandStyle &style, float along) {
			const float at = std::clamp(style.ColourAt, 0.05f, 0.95f);
			const bool low = along < at;
			float share = low ? along / at : (along - at) / (1.0f - at);
			share = share * share * (3.0f - 2.0f * share);
			const Color3 &from = low ? style.Root : style.Middle, &to = low ? style.Middle : style.Tip;
			return {
				from.R + (to.R - from.R) * share,
				from.G + (to.G - from.G) * share,
				from.B + (to.B - from.B) * share
			};
		}

		// A square to grab at `at`. While it is held, `moved` gets the pointer.
		template <class Moved> bool StrandHandle(const char *id, ImVec2 at, const Moved &moved) {
			const float reach = engine::ui::Scaled(7.0f), half = engine::ui::Scaled(3.0f);
			ImGui::SetCursorScreenPos({at.x - reach, at.y - reach});
			ImGui::InvisibleButton(id, {reach * 2.0f, reach * 2.0f});
			const bool held = ImGui::IsItemActive();
			if (held) moved(ImGui::GetIO().MousePos);
			// Ringed, so it shows on a strand of any colour.
			ImGui::GetWindowDrawList()->AddRectFilled(
				{at.x - half - 1.0f, at.y - half - 1.0f},
				{at.x + half + 1.0f, at.y + half + 1.0f},
				ImGui::GetColorU32(ImGuiCol_FrameBg)
			);
			ImGui::GetWindowDrawList()->AddRectFilled(
				{at.x - half, at.y - half},
				{at.x + half, at.y + half},
				held || ImGui::IsItemHovered() ? engine::ui::AccentColour() : engine::ui::BrightColour()
			);
			return held;
		}

		void StrandCanvas(ImVec2 from, ImVec2 size) {
			ImDrawList &draw = *ImGui::GetWindowDrawList();
			const ImVec2 to{from.x + size.x, from.y + size.y};
			draw.AddRectFilled(from, to, ImGui::GetColorU32(ImGuiCol_FrameBg));
			draw.AddRect(from, to, ImGui::GetColorU32(ImGuiCol_Border));
		}

		// One slider that answers whether it moved, with its help on hover.
		bool StrandSlider(
			const char *label, float &value, float least, float most, const char *format, const char *help
		) {
			// Numbers with a wide range are set by their share and not by their distance.
			const bool wide = least > 0.0f && most / least > 30.0f;
			const bool moved = ImGui::SliderFloat(
				label,
				&value,
				least,
				most,
				format,
				ImGuiSliderFlags_AlwaysClamp | (wide ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None)
			);
			ImGui::SetItemTooltip("%s", help);
			return moved;
		}

		// The numbers beside the style that say how far the layers stand apart.
		void DrawLayerSpacing(StrandCoat &coat) {
			StrandSlider(
				"Coat height",
				coat.Height,
				0.002f,
				1.0f,
				"%.3f",
				"How far the outermost layer stands off, in sizes"
			);
			float gap = coat.Height * coat.Size / std::max(coat.Style.Layers, 1.0f) * 1000.0f;
			if (StrandSlider(
					"Layer gap",
					gap,
					0.05f,
					100.0f,
					"%.2f mm",
					"The mean distance of two layers. Moves the coat height"
				))
				coat.Height =
					std::clamp(gap / 1000.0f * coat.Style.Layers / std::max(coat.Size, 1e-3f), 0.002f, 1.0f);
			StrandSlider("Size", coat.Size, 0.02f, 20.0f, "%.2f m", "What the shares above are of");
		}

		void DrawStrandSliders(StrandCoat &coat) {
			const std::span<const StrandField> fields = engine::scene::StrandFields();
			for (size_t at = 0; at < fields.size();) {
				size_t end = at;
				while (end < fields.size() && fields[end].Group == fields[at].Group)
					++end;
				const std::string group(fields[at].Group);
				const bool open = ImGui::CollapsingHeader(group.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
				for (; at < end; ++at) {
					if (!open) continue;
					const StrandField &field = fields[at];
					const std::span<float> value = engine::scene::StrandValue(coat.Style, field);
					const std::string label = std::string(field.Label) + "###" + std::string(field.Key);
					const std::string help(field.Help);
					if (field.Count == 3) {
						ImGui::ColorEdit3(
							label.c_str(), value.data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR
						);
						ImGui::SetItemTooltip("%s", help.c_str());
						for (float &channel : value)
							channel = std::clamp(channel, field.Least, field.Most);
					} else {
						StrandSlider(
							label.c_str(),
							value[0],
							field.Least,
							field.Most,
							field.Key == "layers" ? "%.0f" : "%.2f",
							help.c_str()
						);
						if (field.Key == "layers") value[0] = std::round(value[0]);
					}
				}
				if (!open) continue;
				if (group == "Layers") DrawLayerSpacing(coat);
				if (group == "Lie") {
					StrandSlider("Droop", coat.Droop, 0.0f, 2.0f, "%.2f", "How far strands lean down");
					StrandSlider("Wind", coat.Wind, 0.0f, 2.0f, "%.2f", "How far they lean with the wind");
				}
			}
		}

		uint64_t StrandKey(uint64_t key, float value) {
			return (key ^ std::bit_cast<uint32_t>(value)) * 0x9e3779b97f4a7c15ull;
		}
	}

	std::array<StrandCoat, HEAD_PIECES> StrandEditorPanel::StartingHead() {
		std::array<StrandCoat, HEAD_PIECES> coats;
		for (size_t index = 0; index < HEAD_PIECES; ++index)
			coats[index] = FindCoatPreset(HeadShapes()[index].Preset)->Coat;
		return coats;
	}

	float SquareThrough(float corner) {
		// Where x = y the cut |x|^p + |y|^p = 1 is at 2^(1/2 - 1/p) from the middle.
		const float share = std::clamp(corner / std::numbers::sqrt2_v<float>, 0.05f, 0.999f);
		const float power = -1.0f / std::log2(share);
		return power >= 2.0f ? std::min(std::sqrt((power - 2.0f) / 14.0f), 1.0f)
							 : std::max((power - 2.0f) / 1.3f, -1.0f);
	}

	bool DrawStrandCut(StrandStyle &style, float side, const Color3 &colour) {
		const ImVec2 from = ImGui::GetCursorScreenPos();
		const ImVec2 middle{from.x + side * 0.5f, from.y + side * 0.5f};
		const float reach = side * 0.33f;
		StrandCanvas(from, {side, side});
		ImDrawList &draw = *ImGui::GetWindowDrawList();
		constexpr int CORNERS = 96;
		std::array<ImVec2, CORNERS> edge;
		for (int corner = 0; corner < CORNERS; ++corner) {
			const float angle = float(corner) / CORNERS * 2.0f * std::numbers::pi_v<float>;
			const float far = engine::scene::StrandEdge(style, angle) * reach;
			edge[size_t(corner)] = {middle.x + std::cos(angle) * far, middle.y - std::sin(angle) * far};
		}
		draw.AddConcavePolyFilled(edge.data(), CORNERS, StrandInk(style.Middle * colour));
		draw.AddPolyline(edge.data(), CORNERS, ImGui::GetColorU32(ImGuiCol_Text), ImDrawFlags_Closed, 1.0f);

		// The flat side moves the aspect; the corner lies on the cut stretched back to a square.
		bool held = StrandHandle("##aspect", {middle.x, middle.y - reach * style.Aspect}, [&](ImVec2 at) {
			style.Aspect = std::clamp((middle.y - at.y) / reach, 0.08f, 1.0f);
		});
		StrandStyle round = style;
		round.Aspect = 1.0f;
		const float corner = engine::scene::StrandEdge(round, std::numbers::pi_v<float> * 0.25f) *
							 std::numbers::sqrt2_v<float> * 0.5f * reach;
		held = StrandHandle(
				   "##square",
				   {middle.x + corner, middle.y - corner * style.Aspect},
				   [&](ImVec2 at) {
					   style.Square = SquareThrough((at.x - middle.x) / reach * std::numbers::sqrt2_v<float>);
				   }
			   ) ||
			   held;
		ImGui::SetCursorScreenPos(from);
		ImGui::Dummy({side, side});
		return held;
	}

	bool DrawStrandSide(StrandStyle &style, ImVec2 size, const Color3 &colour) {
		const ImVec2 from = ImGui::GetCursorScreenPos();
		StrandCanvas(from, size);
		ImDrawList &draw = *ImGui::GetWindowDrawList();
		const float pad = engine::ui::Scaled(10.0f);
		const float middle = from.x + size.x * 0.5f, foot = from.y + size.y - pad, tall = size.y - pad * 2.0f;
		const float scale = (size.x * 0.5f - pad) / WIDEST;
		constexpr int STEPS = 48;
		for (int step = 0; step < STEPS; ++step) {
			const float low = float(step) / STEPS, high = float(step + 1) / STEPS;
			const float below = engine::scene::StrandWidth(style, low) * scale;
			const float above = engine::scene::StrandWidth(style, high) * scale;
			draw.AddQuadFilled(
				{middle - below, foot - low * tall},
				{middle + below, foot - low * tall},
				{middle + above, foot - high * tall},
				{middle - above, foot - high * tall},
				StrandInk(StrandGradient(style, (low + high) * 0.5f) * colour)
			);
		}
		// The layers it is cut into.
		const int layers = std::max(int(style.Layers), 1);
		for (int layer = 1; layer <= layers; ++layer) {
			const float y =
				foot - engine::scene::StrandLayer(style.LayerCurve, float(layer) / float(layers)) * tall;
			draw.AddLine(
				{from.x + 1.0f, y}, {from.x + size.x - 1.0f, y}, ImGui::GetColorU32(ImGuiCol_Text, 0.3f)
			);
		}
		const auto width = [&](ImVec2 at) { return std::clamp((at.x - middle) / scale, 0.0f, WIDEST); };
		bool held = StrandHandle("##root", {middle + style.RootWidth * scale, foot}, [&](ImVec2 at) {
			style.RootWidth = width(at);
		});
		held = StrandHandle(
				   "##middle",
				   {middle + style.MiddleWidth * scale, foot - style.MiddleAt * tall},
				   [&](ImVec2 at) {
					   style.MiddleWidth = width(at);
					   style.MiddleAt = std::clamp((foot - at.y) / tall, 0.05f, 0.95f);
				   }
			   ) ||
			   held;
		held = StrandHandle(
				   "##tip",
				   {middle + style.TipWidth * scale, foot - tall},
				   [&](ImVec2 at) { style.TipWidth = width(at); }
			   ) ||
			   held;
		ImGui::SetCursorScreenPos(from);
		ImGui::Dummy(size);
		return held;
	}

	void Editor::OpenStrandEditor() {
		ShowStrandEditor = true;
		ImGui::SetWindowFocus("Strand Editor");
	}

	void Editor::DrawStrandEditor() {
		StrandEditorPanel &panel = State->Strands;
		panel.PictureWanted = false;
		if (!ShowStrandEditor || Universe == nullptr) return;
		ImGui::SetNextWindowSize(
			{engine::ui::Scaled(760.0f), engine::ui::Scaled(640.0f)}, ImGuiCond_FirstUseEver
		);
		if (!BeginPanel("Strand Editor", &ShowStrandEditor)) {
			ImGui::End();
			return;
		}
		++panel.PictureAge;

		// --- read ---------------------------------------------------------------
		const WorldId world = SelectionWorld.IsValid() ? static_cast<WorldId>(SelectionWorld) : Active;
		const bool editable =
			world.IsValid() && AuthorityOf(world) == EditAuthority::Authoritative && Commands != nullptr;
		std::vector<Entity> parts;
		Entity chosen = NULL_ENTITY, wrong = NULL_ENTITY;
		std::optional<StrandCoat> held;
		if (world.IsValid())
			Universe->Enter(world, [&](Store &store) {
				for (const Entity selected : Selection) {
					if (!store.Alive(selected)) continue;
					const bool material = store.Has<engine::scene::MaterialRef>(selected);
					if (!material && WearsMaterial(store, selected)) parts.push_back(selected);
					const Entity worn = material ? selected : engine::scene::MaterialOf(store, selected);
					if (chosen != NULL_ENTITY || worn == NULL_ENTITY) continue;
					if (CoatOf(store, worn))
						chosen = worn;
					else if (material)
						wrong = worn;
				}
				// Selecting something else keeps the coat that was open.
				if (chosen == NULL_ENTITY && panel.World == world && wrong == NULL_ENTITY)
					chosen = panel.Material;
				held = CoatOf(store, chosen);
				if (held) panel.MaterialName = store.InstanceNameOf(chosen).Text();
			});
		if (!held) chosen = NULL_ENTITY;
		const bool other = panel.Material != chosen || panel.World != world;
		panel.Material = chosen;
		panel.World = world;
		if (held && (other || !ImGui::IsAnyItemActive())) panel.Draft = *held;

		// --- what is edited -----------------------------------------------------
		std::function<bool(Store &, CommandLog &)> edit;
		const char *description = "";
		ImGui::AlignTextToFramePadding();
		if (held)
			ImGui::Text("Material %s", panel.MaterialName.c_str());
		else
			ImGui::TextDisabled("Not on a Material yet");
		ImGui::SameLine();
		if (held && ImGui::Button("Let go")) {
			panel.Material = NULL_ENTITY;
			ClearRootSelection();
		}
		if (held) ImGui::SetItemTooltip("Goes on with this coat apart from the Material");
		if (held) ImGui::SameLine();
		ImGui::BeginDisabled(!editable);
		if (wrong != NULL_ENTITY) {
			if (ImGui::Button("Put on this Material")) {
				description = "Edit a coat of strands";
				edit = [wrong, world, coat = panel.Draft](Store &store, CommandLog &commands) {
					return WriteCoat(store, world, wrong, coat, commands);
				};
			}
			ImGui::SetItemTooltip("Its shader becomes %s. Its maps stay", COAT_SHADER);
			ImGui::SameLine();
		}
		if (ImGui::Button("New Material")) {
			description = "New coat of strands";
			edit = [&panel, parts, world, coat = panel.Draft](Store &store, CommandLog &commands) {
				panel.Material = CreateCoat(store, world, "Coat", coat, parts, commands);
				return panel.Material != NULL_ENTITY;
			};
		}
		ImGui::SetItemTooltip(
			parts.empty() ? "Makes a Material with this coat"
						  : "Makes a Material with this coat for the selected parts"
		);
		ImGui::SameLine();
		if (ImGui::Button("Insert head")) {
			description = "Insert a head of hair";
			panel.KeepPiece();
			const Vector3 place = CameraFrame.Position + CameraFrame.LookVector() * 5.0f;
			edit = [&panel, world, place](Store &store, CommandLog &commands) {
				return InsertHead(store, world, place, panel.Head, commands) != NULL_ENTITY;
			};
		}
		ImGui::SetItemTooltip("Puts the head with its hair, moustache and stubble before the camera");
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button("Copy text"))
			ImGui::SetClipboardText(engine::scene::FormatStrandStyle(panel.Draft.Style).c_str());
		ImGui::SetItemTooltip("The style as a script sets it: material:SetMaterialTexture(\"strand\", text)");
		ImGui::SameLine();
		if (ImGui::Button("Paste")) {
			const char *const text = ImGui::GetClipboardText();
			std::string problem;
			(void)engine::scene::ParseStrandStyle(text != nullptr ? text : "", panel.Draft.Style, &problem);
			panel.Status = std::move(problem);
		}
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}

		// --- the strand and the picture -----------------------------------------
		const float left = std::clamp(
			ImGui::GetContentRegionAvail().x * 0.48f, engine::ui::Scaled(240.0f), engine::ui::Scaled(520.0f)
		);
		ImGui::BeginChild("strand", {left, 0.0f}, ImGuiChildFlags_None);
		const float gap = ImGui::GetStyle().ItemSpacing.x;
		const float cut = std::min((left - gap) * 0.5f, engine::ui::Scaled(190.0f));
		(void)DrawStrandCut(panel.Draft.Style, cut, panel.Shown());
		ImGui::SameLine();
		(void)DrawStrandSide(panel.Draft.Style, {cut, cut}, panel.Shown());

		ImGui::SetNextItemWidth(cut);
		if (ImGui::BeginCombo("##preset", "Start from")) {
			for (const CoatPreset &preset : CoatPresets())
				if (ImGui::Selectable(preset.Name)) {
					panel.Draft = preset.Coat;
					panel.Colour = preset.Colour;
				}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(engine::ui::Scaled(80.0f));
		int shape = static_cast<int>(panel.Shape);
		if (ImGui::Combo("##shape", &shape, STRAND_SHAPES, IM_ARRAYSIZE(STRAND_SHAPES))) {
			panel.KeepPiece();
			panel.Shape = static_cast<StrandShape>(shape);
			if (panel.Shape == StrandShape::Head && !held) panel.Draft = panel.Head[size_t(panel.Piece)];
		}
		ImGui::SameLine();
		if (panel.Shape == StrandShape::Head) {
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##piece", HeadShapes()[size_t(panel.Piece)].Name)) {
				for (size_t index = 0; index < HEAD_PIECES; ++index) {
					if (!ImGui::Selectable(HeadShapes()[index].Name, index == size_t(panel.Piece))) continue;
					panel.KeepPiece();
					panel.Piece = static_cast<HeadPiece>(index);
					if (!held) panel.Draft = panel.Head[index];
				}
				ImGui::EndCombo();
			}
		} else {
			float shown[3] = {panel.Colour.R, panel.Colour.G, panel.Colour.B};
			if (ImGui::ColorEdit3(
					"##colour", shown, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs
				))
				panel.Colour = {shown[0], shown[1], shown[2]};
			ImGui::SetItemTooltip("The colour of the picture. A part or its maps give the real one");
		}

		const float side = std::min(
			ImGui::GetContentRegionAvail().x,
			ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeightWithSpacing()
		);
		if (panel.PictureHandle != nullptr && side > 8.0f) {
			ImGui::Image(ImTextureRef(panel.PictureHandle), {side, side});
			ImGui::SetCursorScreenPos(ImGui::GetItemRectMin());
			ImGui::InvisibleButton("##picture", {side, side});
			if (ImGui::IsItemActive()) {
				panel.Orbit -= ImGui::GetIO().MouseDelta.x * 0.01f;
				panel.Tip = std::clamp(panel.Tip + ImGui::GetIO().MouseDelta.y * 0.01f, -1.3f, 1.3f);
			}
			if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f)
				panel.Near =
					std::clamp(panel.Near * std::exp2(ImGui::GetIO().MouseWheel * 0.25f), 0.05f, 8.0f);
			ImGui::Text(
				"%llu triangles in %u draws",
				static_cast<unsigned long long>(panel.Triangles),
				panel.DrawCalls
			);
			ImGui::SetItemTooltip("The picture takes as many layers as its size on screen needs");
		} else if (side > 8.0f) {
			ImGui::Dummy({side, side});
		}
		if (!panel.ShaderError.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			ImGui::TextWrapped("%s", panel.ShaderError.c_str());
			ImGui::PopStyleColor();
		}
		ImGui::EndChild();
		ImGui::SameLine();

		// --- sliders ------------------------------------------------------------
		ImGui::BeginChild("numbers", {0.0f, 0.0f}, ImGuiChildFlags_None);
		ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.58f);
		DrawStrandSliders(panel.Draft);
		ImGui::PopItemWidth();
		ImGui::EndChild();
		ImGui::End();

		// --- write --------------------------------------------------------------
		panel.KeepPiece();
		uint64_t key = uint64_t(panel.Shape) * 31 + uint64_t(panel.Piece) + 1;
		for (const float value :
			 {panel.Orbit, panel.Tip, panel.Near, panel.Colour.R, panel.Colour.G, panel.Colour.B})
			key = StrandKey(key, value);
		const auto fold = [&key](const StrandCoat &coat) {
			for (const StrandField &field : engine::scene::StrandFields())
				for (const float value : engine::scene::StrandValue(coat.Style, field))
					key = StrandKey(key, value);
			for (const float value : {coat.Size, coat.Height, coat.Droop, coat.Wind})
				key = StrandKey(key, value);
		};
		fold(panel.Draft);
		for (const StrandCoat &coat : panel.Head)
			fold(coat);
		panel.PictureKey = key;
		panel.PictureWanted = panel.ShaderError.empty() && key != panel.Pictured;

		// A drag is one edit, written when it is let go.
		if (!edit && editable && held && panel.Material == chosen && panel.Draft != *held &&
			!ImGui::IsAnyItemActive()) {
			description = "Edit a coat of strands";
			edit = [chosen, world, coat = panel.Draft](Store &store, CommandLog &commands) {
				return WriteCoat(store, world, chosen, coat, commands);
			};
		}
		if (!edit || !editable) return;
		const auto recording = Commands->TryBeginRecording(description);
		bool changed = false;
		if (recording) {
			Universe->Enter(world, [&](Store &store) { changed = edit(store, *Commands); });
			FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
		}
		if (changed) MarkModified();
		panel.Status = recording ? "" : "finish the active edit first";
	}

	bool Editor::RenderStrandPreviewSlot() {
		using namespace engine;
		StrandEditorPanel &panel = State->Strands;
		if (!panel.PictureWanted || Renderer.Backend().Device == nullptr || panel.PictureAge < STRAND_SPACING)
			return false;
		ENGINE_PROFILE_CAT("strand preview", core::ProfileCategory::Render);
		// Compiled here rather than by a world, because no part of any world wears it.
		if (!panel.ShaderTried) {
			panel.ShaderTried = true;
			const auto modules = [](std::string_view module) -> std::optional<std::string> {
				if (const auto text = scene::StockShaderModule(module)) return std::string(*text);
				return std::nullopt;
			};
			const render::ShaderAssembly assembled = render::AssembleShader(
				STRAND_SHADER.Text(), scene::StockSurfaceShader(COAT_SHADER).value_or(""), modules
			);
			panel.ShaderError = assembled.Error;
			const auto words = [&](const std::string &text, render::ShaderStage stage) {
				if (text.empty() || !panel.ShaderError.empty()) return std::vector<uint32_t>{};
				auto compiled = MaterialPreviewCompiler.Compile(text, stage, STRAND_SHADER.Text());
				if (compiled.Failed) panel.ShaderError = compiled.Error;
				return std::move(compiled.SpirV);
			};
			std::vector<std::vector<uint32_t>> vertex;
			for (const std::string &stage : assembled.Vertex)
				vertex.push_back(words(stage, render::ShaderStage::Vertex));
			const auto forward = words(assembled.Forward, render::ShaderStage::Fragment);
			const auto gbuffer = words(assembled.GBuffer, render::ShaderStage::Fragment);
			if (panel.ShaderError.empty() &&
				!Renderer.AddMaterialShader(
					STRAND_SHADER, forward, STRAND_OWNER, gbuffer, vertex, assembled.Shells
				))
				panel.ShaderError = "the renderer refused the coat's shader";
			if (!panel.ShaderError.empty()) return false;
		}
		static const Name BALL("studio.strand-editor/ball"), BLOCK("studio.strand-editor/block"),
			JAW("studio.strand-editor/jaw");
		const auto pieceMesh = [](size_t index) {
			return Name("studio.strand-editor/head" + std::to_string(index));
		};
		if (!panel.MeshesAdded) {
			(void)Renderer.AddMesh(BALL, assets::MakeBuiltin(assets::BuiltinMesh::Sphere), STRAND_OWNER);
			(void)Renderer.AddMesh(BLOCK, assets::MakeBuiltin(assets::BuiltinMesh::Cube), STRAND_OWNER);
			for (size_t index = 0; index < HEAD_PIECES; ++index)
				(void)Renderer.AddMesh(pieceMesh(index), HeadShapes()[index].Mesh, STRAND_OWNER);
			(void)Renderer.AddTexture(JAW, HeadStubbleMap(), STRAND_OWNER);
			panel.MeshesAdded = true;
		}
		if (LastPostProcessShader.IsValid()) {
			Renderer.ClearPostProcessShader();
			LastPostProcessShader = {};
		}

		// Texture slot 1 is the shader's `strand`.
		const auto wearing = [](const StrandCoat &coat,
								Name mesh,
								const Vector3 &half,
								const Vector3 &middle,
								const Color3 &colour) {
			scene::DrawInstance instance;
			instance.Mesh = mesh;
			instance.HalfExtent = half;
			instance.Frame = core::CFrame(middle);
			instance.Shader = STRAND_SHADER;
			instance.Tint = colour;
			instance.MaterialTexture1 = Name(scene::FormatStrandStyle(coat.Style));
			PutCoatValues(coat, instance.MaterialParameters, instance.MaterialParameterMask);
			return instance;
		};
		std::vector<scene::DrawInstance> rows;
		if (panel.Shape == StrandShape::Head) {
			for (size_t index = 0; index < HEAD_PIECES; ++index) {
				const HeadPieceShape &shape = HeadShapes()[index];
				const auto &[low, high] = std::pair{shape.Mesh.Minimum, shape.Mesh.Maximum};
				const bool edited = index == size_t(panel.Piece);
				rows.push_back(wearing(
					edited ? panel.Draft : panel.Head[index],
					pieceMesh(index),
					(high - low) * 0.5f,
					(high + low) * 0.5f,
					FindCoatPreset(shape.Preset)->Colour
				));
				if (index == size_t(HeadPiece::Stubble)) rows.back().MaterialTexture0 = JAW;
			}
		} else {
			// A coat is judged on something a few of its sizes across.
			const float half = panel.Draft.Size;
			rows.push_back(wearing(
				panel.Draft,
				panel.Shape == StrandShape::Ball ? BALL : BLOCK,
				{half, half, half},
				{},
				panel.Colour
			));
		}
		const float radius =
			panel.Shape == StrandShape::Head ? 1.55f : panel.Draft.Size * (1.0f + panel.Draft.Height);

		scene::Camera camera;
		camera.FieldOfViewRadians = 0.6109f;
		const float away = radius / std::tan(camera.FieldOfViewRadians * 0.5f) * 1.08f;
		// Coming nearer goes to the skin and not into it.
		const float distance = radius * 0.75f + std::max(away - radius * 0.75f, 0.0f) / panel.Near;
		camera.NearPlane = std::max(0.002f, radius * 0.01f);
		camera.FarPlane = radius * 200.0f;
		const Vector3 direction{
			std::sin(panel.Orbit) * std::cos(panel.Tip),
			std::sin(panel.Tip),
			std::cos(panel.Orbit) * std::cos(panel.Tip)
		};
		render::SceneTarget target;
		target.Width = target.Height = STRAND_PICTURE;
		render::View view;
		view.Camera = camera;
		view.CameraFrame = core::CFrame::LookAt(direction * distance, {});
		view.Instances = rows;
		view.Target = &target;
		view.Slot = PreviewSlot();
		view.WorldName = STRAND_OWNER;
		view.ContentOwner = STRAND_OWNER;
		const auto drawn =
			Renderer.Render(std::span<const render::View>(&view, 1), Overlay, nullptr, true, &Interface);
		panel.DrawCalls = drawn.DrawCalls;
		panel.Triangles = drawn.Triangles;

		const int next = panel.PictureShown == 0 ? 1 : 0;
		if (!panel.Pictures[next].IsValid())
			panel.Pictures[next] = Name("studio.strand-editor/picture" + std::to_string(next));
		if (render::CaptureSceneTexture(Renderer, PreviewSlot(), panel.Pictures[next]))
			if (void *const handle = Renderer.TextureHandle(panel.Pictures[next]); handle != nullptr) {
				panel.PictureHandle = handle;
				panel.PictureShown = next;
				panel.Pictured = panel.PictureKey;
			}
		panel.PictureAge = 0;
		return true;
	}
}
