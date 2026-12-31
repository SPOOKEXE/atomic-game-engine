#include "BiomeEditor.hpp"

#include "EditorState.hpp"
#include "PartMaterials.hpp"
#include "SliderBoard.hpp"
#include "StyledMaterials.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iterator>
#include <nlohmann/json.hpp>
#include <random>
#include <studio/Commands.hpp>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <utility>

namespace studio {
	namespace {
		using engine::core::Color3;
		using engine::core::Name;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::scene::CellMask;
		using engine::scene::ScatterBiome;
		using engine::scene::ScatterMaterial;
		using engine::scene::ScatterPiece;
		using engine::scene::ScatterStyle;
		using engine::scene::ShellNoise;
		using engine::scene::ShellShape;
		using engine::scene::StyleField;
		using engine::scene::StyleKind;

		constexpr const char *PRESET_FILE = "biome-presets.json";
		constexpr const char *STARTING_STACK = "Mushroom glade";
		// How many sizes the map is wide, which is what the picture's ground is.
		constexpr float MAP_SIZES = 3.2f;
		const char *const BIOME_SHAPES[] = {"Ground", "Ball", "Block"};

		StyledMaterial BiomeLook(const ScatterMaterial &scatter, const char *description) {
			StyledMaterial look;
			look.Shader = engine::scene::SCATTER_SHADER;
			look.Slot = engine::scene::ScatterLayout().FindTexture("scatter");
			look.Text = engine::scene::FormatScatterStyle(scatter.Style);
			look.Put = [scatter](std::span<float, 16> values, uint16_t &mask) {
				engine::scene::PutScatterValues(scatter, values, mask);
			};
			look.Description = description;
			return look;
		}

		std::optional<ScatterMaterial> StackOf(std::string_view text, float size, float height) {
			ScatterMaterial scatter;
			if (!engine::scene::ParseScatterStyle(text, scatter.Style)) return std::nullopt;
			scatter.Size = size;
			scatter.Height = height;
			return scatter;
		}
		std::optional<ScatterMaterial> PresetStack(const BiomeEditorPanel &panel, std::string_view name) {
			for (const BiomePreset &preset : panel.Own)
				if (preset.Name == name) return StackOf(preset.Text, preset.Size, preset.Height);
			const engine::scene::ScatterPreset *const preset = engine::scene::FindScatterPreset(name);
			return preset != nullptr ? StackOf(preset->Text, preset->Size, preset->Height) : std::nullopt;
		}

		size_t DepthOf(const ScatterStyle &style, const ScatterBiome &biome) {
			size_t depth = 0;
			for (const ScatterBiome *at = &biome; !at->In.empty() && depth < style.Biomes.size(); ++depth) {
				at = engine::scene::FindBiome(style, at->In);
				if (at == nullptr) break;
			}
			return depth;
		}

		// A row of a list: whether it is shown, its mark and its name.
		//
		// @return Whether it was chosen.
		bool
		ListRow(size_t index, const std::string &name, size_t depth, ImU32 ink, float &show, bool chosen) {
			ImGui::PushID(int(index));
			const float high = ImGui::GetTextLineHeight(), step = engine::ui::Scaled(12.0f);
			const ImVec2 from = ImGui::GetCursorScreenPos();
			ImDrawList &draw = *ImGui::GetWindowDrawList();
			const auto square = [&](float x, float side, ImU32 colour, bool filled) {
				const ImVec2 low{x, from.y + std::floor((high - side) * 0.5f)},
					top{low.x + side, low.y + side};
				if (filled)
					draw.AddRectFilled(low, top, colour);
				else
					draw.AddRect(low, top, colour);
			};
			const float eye = engine::ui::Scaled(9.0f);
			if (ImGui::InvisibleButton("##show", {eye + engine::ui::Scaled(6.0f), high}))
				show = show >= 0.5f ? 0.0f : 1.0f;
			ImGui::SetItemTooltip(
				show >= 0.5f ? "Shown. A click leaves it out" : "Left out. A click shows it"
			);
			square(from.x, eye, engine::ui::MutedColour(), show >= 0.5f);
			ImGui::SameLine(0.0f, 0.0f);
			ImGui::Dummy({step * float(depth), high});
			ImGui::SameLine(0.0f, 0.0f);
			const float mark = ImGui::GetCursorScreenPos().x;
			ImGui::Dummy({engine::ui::Scaled(13.0f), high});
			square(mark, eye, ink, true);
			ImGui::SameLine(0.0f, 0.0f);
			if (show < 0.5f) ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::MutedColour());
			const bool pressed = ImGui::Selectable(name.c_str(), chosen);
			if (show < 0.5f) ImGui::PopStyleColor();
			ImGui::PopID();
			return pressed;
		}

		// The box that renames what is chosen: `rename` is asked once, when it is let go.
		void NameBox(
			std::string &typed,
			const std::string &name,
			const std::function<void(const std::string &)> &rename
		) {
			ImGui::SetNextItemWidth(-1.0f);
			std::array<char, engine::scene::MAXIMUM_SCATTER_NAME + 1> shown{};
			name.copy(shown.data(), shown.size() - 1);
			if (ImGui::InputText("##name", shown.data(), shown.size())) typed = shown.data();
			if (ImGui::IsItemActivated()) typed = name;
			ImGui::SetItemTooltip("Letters, digits and spaces");
			if (ImGui::IsItemDeactivatedAfterEdit() && typed != name) rename(typed);
		}

		// Which biome something lies in: all the ground, or one of the stack.
		//
		// @return Whether another was picked, which is then in `in`.
		bool InsideBox(const ScatterStyle &style, std::string &in) {
			bool picked = false;
			ImGui::SetNextItemWidth(-1.0f);
			if (!ImGui::BeginCombo("##in", in.empty() ? "On all the ground" : ("In " + in).c_str()))
				return false;
			if (ImGui::Selectable("On all the ground", in.empty())) {
				picked = !in.empty();
				in.clear();
			}
			for (size_t at = 0; at < style.Biomes.size(); ++at) {
				const ScatterBiome &biome = style.Biomes[at];
				const std::string label(DepthOf(style, biome) * 2, ' ');
				ImGui::PushID(int(at));
				if (ImGui::Selectable((label + biome.Name).c_str(), in == biome.Name)) {
					picked = in != biome.Name;
					in = biome.Name;
				}
				ImGui::PopID();
			}
			ImGui::EndCombo();
			return picked;
		}

		void DrawBiomeTab(BiomeEditorPanel &panel) {
			ScatterStyle &style = panel.Draft.Style;
			for (size_t at = 0; at < style.Biomes.size(); ++at) {
				ScatterBiome &biome = style.Biomes[at];
				if (ListRow(
						at,
						biome.Name,
						DepthOf(style, biome),
						BiomeInk(at),
						biome.Numbers.Show,
						biome.Name == panel.Biome
					))
					panel.Biome = biome.Name;
			}
			const bool room = style.Biomes.size() < engine::scene::MAXIMUM_SCATTER_BIOMES;
			const auto add = [&](const std::string &in) {
				ScatterBiome made;
				made.Name = engine::scene::FreeBiomeName(style, "Biome");
				made.Numbers.Seed = float(style.Biomes.size() * 7);
				panel.Biome = made.Name;
				style.Biomes.push_back(std::move(made));
				(void)engine::scene::PutBiome(style, panel.Biome, in);
			};
			ScatterBiome *biome = engine::scene::FindBiome(style, panel.Biome);
			ImGui::BeginDisabled(!room);
			if (BarChip("Add", false, "A new biome beside the chosen one"))
				add(biome != nullptr ? biome->In : "");
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
			ImGui::BeginDisabled(biome == nullptr);
			if (BarChip("Add inside", false, "A new biome that lies in the chosen one")) add(panel.Biome);
			ImGui::EndDisabled();
			ImGui::EndDisabled();
			ImGui::BeginDisabled(biome == nullptr);
			for (const bool later : {false, true}) {
				ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
				if (BarChip(
						later ? "Down" : "Up",
						false,
						"Later ones lie over the ones before them, by their claim"
					))
					(void)engine::scene::MoveBiome(style, panel.Biome, later);
			}
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
			if (BarChip("Remove", false, "Takes it out with all that is in it"))
				(void)engine::scene::RemoveBiome(style, panel.Biome);
			ImGui::EndDisabled();
			panel.Settle();
			biome = engine::scene::FindBiome(style, panel.Biome);
			if (biome == nullptr) {
				ImGui::TextDisabled("No biome yet");
				return;
			}
			ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
			NameBox(panel.Named, biome->Name, [&](const std::string &name) {
				if (engine::scene::RenameBiome(style, panel.Biome, name))
					panel.Biome = name;
				else
					panel.Status = "that name is taken, or no name";
			});
			std::string in = biome->In;
			if (InsideBox(style, in) && !engine::scene::PutBiome(style, panel.Biome, in))
				panel.Status = "a biome cannot lie in itself";
			biome = engine::scene::FindBiome(style, panel.Biome);
			ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
			engine::scene::BiomeNumbers usual;
			const auto noise = static_cast<ShellNoise>(biome->Numbers.Noise);
			SliderBoard board;
			board.Fields = engine::scene::BiomeFields();
			board.Values = engine::scene::StyleValues(biome->Numbers);
			board.Usual = engine::scene::StyleValues(usual);
			board.Shows = [&](const StyleField &field) {
				return field.Kind != StyleKind::Switch && engine::scene::StyleUses(field, noise);
			};
			(void)DrawSliderBoard(board);
		}

		void DrawStackTab(BiomeEditorPanel &panel) {
			engine::scene::ScatterCommon usual;
			ScatterMaterial &draft = panel.Draft;
			static const ScatterMaterial USUAL;
			SliderBoard board;
			board.Fields = engine::scene::ScatterCommonFields();
			board.Values = engine::scene::StyleValues(draft.Style.Common);
			board.Usual = engine::scene::StyleValues(usual);
			board.More = [&](std::string_view) {
				(void)BarSlider(
					"##size",
					"Size",
					draft.Size,
					0.02f,
					50.0f,
					USUAL.Size,
					"%.2f m",
					"Every length of the stack is a share of it"
				);
				(void)BarSlider(
					"##height",
					"Height",
					draft.Height,
					0.01f,
					2.0f,
					USUAL.Height,
					"%.2f",
					"How tall the tallest piece is, in sizes"
				);
				(void)BarSlider(
					"##wind", "Wind", draft.Wind, 0.0f, 2.0f, USUAL.Wind, "%.2f", "How far the pieces sway"
				);
				if (BarChip("Over the world", draft.World, "Parts side by side share one pattern"))
					draft.World = !draft.World;
			};
			(void)DrawSliderBoard(board);
		}

		void DrawPieceTab(BiomeEditorPanel &panel) {
			ScatterStyle &style = panel.Draft.Style;
			const auto inked = [&](const ScatterPiece &piece) {
				for (size_t at = 0; at < style.Biomes.size(); ++at)
					if (style.Biomes[at].Name == piece.In) return BiomeInk(at);
				return engine::ui::MutedColour();
			};
			for (size_t at = 0; at < style.Pieces.size(); ++at) {
				ScatterPiece &piece = style.Pieces[at];
				if (ListRow(at, piece.Name, 0, inked(piece), piece.Numbers.Show, at == panel.Piece))
					panel.Piece = at;
			}
			const bool chosen = panel.Piece < style.Pieces.size();
			const auto add = [&](ScatterPiece piece) {
				style.Pieces.push_back(std::move(piece));
				panel.Piece = style.Pieces.size() - 1;
			};
			ImGui::BeginDisabled(style.Pieces.size() >= engine::scene::MAXIMUM_SCATTER_PIECES);
			if (BarChip("Add", false, "A new piece in the chosen biome")) add({"Piece", panel.Biome, {}, {}});
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
			ImGui::BeginDisabled(!chosen);
			if (BarChip("Copy", false, "The same piece again")) add(style.Pieces[panel.Piece]);
			ImGui::EndDisabled();
			ImGui::EndDisabled();
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
			ImGui::BeginDisabled(!chosen);
			if (BarChip("Remove", false)) style.Pieces.erase(style.Pieces.begin() + ptrdiff_t(panel.Piece));
			ImGui::EndDisabled();
			panel.Settle();
			if (panel.Piece >= style.Pieces.size()) {
				ImGui::TextDisabled("No piece yet");
				return;
			}
			ScatterPiece &piece = style.Pieces[panel.Piece];
			ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
			NameBox(panel.Named, piece.Name, [&](const std::string &name) {
				if (engine::scene::IsScatterName(name))
					piece.Name = name;
				else
					panel.Status = "that is no name";
			});
			(void)InsideBox(style, piece.In);
			ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
			engine::scene::PieceNumbers usual;
			const auto shape = static_cast<ShellShape>(piece.Numbers.Shape);
			if (shape == ShellShape::Custom) {
				ImGui::SetNextItemWidth(-engine::ui::Scaled(46.0f));
				if (ImGui::BeginCombo("##mask", ("Cut out of " + piece.Mask).c_str())) {
					for (const CellMask &mask : style.Masks)
						if (ImGui::Selectable(mask.Name.c_str(), mask.Name == piece.Mask))
							piece.Mask = mask.Name;
					ImGui::EndCombo();
				}
				ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
				if (BarChip("Edit", false, "Paints the mask this piece is cut out of")) {
					panel.Mask = piece.Mask;
					panel.ShowMasks = true;
				}
			}
			SliderBoard board;
			board.Fields = engine::scene::PieceFields();
			board.Values = engine::scene::StyleValues(piece.Numbers);
			board.Usual = engine::scene::StyleValues(usual);
			board.Shows = [&](const StyleField &field) {
				return field.Kind != StyleKind::Switch && engine::scene::StyleUses(field, shape);
			};
			(void)DrawSliderBoard(board);
			// From a ready block to one's own is that block, to go on with.
			const CellMask *const stock = engine::scene::StockMask(shape);
			if (stock == nullptr || static_cast<ShellShape>(piece.Numbers.Shape) != ShellShape::Custom)
				return;
			const std::string own = panel.AddMask(stock->Name, *stock);
			if (!own.empty()) piece.Mask = own;
		}

		// The cells of one layer to paint on, over the outline of the layer under it.
		void DrawMaskGrid(BiomeEditorPanel &panel, const CellMask &mask) {
			const float side = std::min(ImGui::GetContentRegionAvail().x, engine::ui::Scaled(420.0f));
			const float cell = side / float(mask.Cells);
			const ImVec2 from = ImGui::GetCursorScreenPos(), mouse = ImGui::GetIO().MousePos;
			const ImVec2 at{(mouse.x - from.x) / cell, (mouse.y - from.y) / cell};
			ImGui::InvisibleButton(
				"##grid", {side, side}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight
			);
			if (ImGui::IsItemActive()) {
				panel.PaintMask(
					ImGui::IsItemActivated() ? at : panel.BrushAt,
					at,
					ImGui::IsMouseDown(ImGuiMouseButton_Left)
				);
				panel.BrushAt = at;
			}
			ImGui::SetItemTooltip("Left paints, right empties");
			ImDrawList &draw = *ImGui::GetWindowDrawList();
			draw.AddRectFilled(from, {from.x + side, from.y + side}, ImGui::GetColorU32(ImGuiCol_FrameBg));
			const ImU32 solid = ImGui::GetColorU32(ImGuiCol_Text),
						under = ImGui::GetColorU32(ImGuiCol_Text, 0.25f);
			const auto ink = [&](uint32_t column, uint32_t row) {
				if (mask.Solid[mask.At(column, row, panel.MaskLayer)] != 0) return solid;
				const bool below =
					panel.MaskLayer > 0 && mask.Solid[mask.At(column, row, panel.MaskLayer - 1)] != 0;
				return below ? under : ImU32(0);
			};
			const auto edge = [&](float start, uint32_t count) {
				return std::floor(start + cell * float(count));
			};
			for (uint32_t row = 0; row < mask.Cells; ++row)
				for (uint32_t column = 0; column < mask.Cells;) {
					const ImU32 colour = ink(column, row);
					uint32_t end = column + 1;
					while (end < mask.Cells && ink(end, row) == colour)
						++end;
					if (colour != 0)
						draw.AddRectFilled(
							{edge(from.x, column), edge(from.y, row)},
							{edge(from.x, end), edge(from.y, row + 1)},
							colour
						);
					column = end;
				}
			if (cell < engine::ui::Scaled(5.0f)) return;
			const ImU32 line = ImGui::GetColorU32(ImGuiCol_Border);
			for (uint32_t count = 0; count <= mask.Cells; ++count) {
				draw.AddLine({edge(from.x, count), from.y}, {edge(from.x, count), from.y + side}, line);
				draw.AddLine({from.x, edge(from.y, count)}, {from.x + side, edge(from.y, count)}, line);
			}
		}

		void DrawMaskTab(BiomeEditorPanel &panel) {
			ScatterStyle &style = panel.Draft.Style;
			const float near = engine::ui::Scaled(4.0f);
			for (const CellMask &mask : style.Masks) {
				const auto worn = std::ranges::count(style.Pieces, mask.Name, &ScatterPiece::Mask);
				ImGui::PushID(mask.Name.c_str());
				if (ImGui::Selectable("##mask", mask.Name == panel.Mask)) panel.Mask = mask.Name;
				ImGui::SameLine(0.0f, 0.0f);
				ImGui::TextUnformatted(mask.Name.c_str());
				ImGui::SameLine();
				ImGui::TextDisabled(
					"%u x %u x %u, worn by %d", mask.Cells, mask.Cells, mask.Layers, int(worn)
				);
				ImGui::PopID();
			}
			ImGui::BeginDisabled(style.Masks.size() >= engine::scene::MAXIMUM_SCATTER_MASKS);
			if (BarChip("Add", false, "A new mask, empty or like one of the ready shapes"))
				ImGui::OpenPopup("##stock");
			ImGui::EndDisabled();
			if (ImGui::BeginPopup("##stock")) {
				if (ImGui::Selectable("Empty"))
					(void)panel.AddMask("Mask", engine::scene::EmptyMask("Mask", 24, 12));
				for (int member = int(ShellShape::Custom) + 1;; ++member) {
					const CellMask *const stock = engine::scene::StockMask(static_cast<ShellShape>(member));
					if (stock == nullptr) break;
					if (ImGui::Selectable(stock->Name.c_str())) (void)panel.AddMask(stock->Name, *stock);
				}
				ImGui::EndPopup();
			}
			panel.Settle();
			CellMask *mask = engine::scene::FindMask(style, panel.Mask);
			if (mask == nullptr) {
				ImGui::TextDisabled("No mask yet. A mask is a shape of your own");
				return;
			}
			ImGui::SameLine(0.0f, near);
			ImGui::BeginDisabled(style.Masks.size() >= engine::scene::MAXIMUM_SCATTER_MASKS);
			const bool copy = BarChip("Copy", false, "The same mask again");
			ImGui::EndDisabled();
			ImGui::SameLine(0.0f, near);
			const bool remove = BarChip("Remove", false, "Pieces that wear it are boxes");
			ImGui::SameLine(0.0f, near);
			ImGui::BeginDisabled(panel.Piece >= style.Pieces.size());
			if (BarChip("Wear it", false, "Cuts the chosen piece out of it") &&
				panel.Piece < style.Pieces.size()) {
				ScatterPiece &piece = style.Pieces[panel.Piece];
				piece.Mask = mask->Name;
				piece.Numbers.Shape = float(ShellShape::Custom);
			}
			ImGui::EndDisabled();
			if (copy) (void)panel.AddMask(mask->Name, CellMask(*mask));
			if (remove) (void)engine::scene::RemoveMask(style, panel.Mask);
			if (copy || remove) panel.Settle();
			mask = engine::scene::FindMask(style, panel.Mask);
			if (mask == nullptr) return;

			ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
			NameBox(panel.Named, mask->Name, [&](const std::string &name) {
				if (engine::scene::RenameMask(style, panel.Mask, name))
					panel.Mask = name;
				else
					panel.Status = "that name is taken, or no name";
			});
			ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
			ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
			const auto whole = [](const char *id,
								  const char *label,
								  uint32_t &value,
								  uint32_t least,
								  uint32_t most,
								  uint32_t usual,
								  const char *help) {
				auto number = float(value);
				const bool changed =
					BarSlider(id, label, number, float(least), float(most), float(usual), "%.0f", help);
				value = std::clamp(static_cast<uint32_t>(std::round(number)), least, most);
				return changed;
			};
			if (!ImGui::IsAnyItemActive()) panel.MaskBefore = *mask;
			uint32_t cells = mask->Cells, layers = mask->Layers;
			bool sized = whole(
				"##cells",
				"Cells",
				cells,
				CellMask::LEAST_CELLS,
				CellMask::MOST_CELLS,
				24,
				"On a side. Its corners are rounded over one cell"
			);
			sized = whole("##layers", "Layers", layers, 1, CellMask::MOST_LAYERS, 12, "Over one another") ||
					sized;
			if (sized) {
				const std::string name = mask->Name;
				*mask = engine::scene::ResizeMask(panel.MaskBefore, cells, layers);
				mask->Name = name;
			}
			uint32_t shown = std::min(panel.MaskLayer, mask->Layers - 1) + 1;
			(void)whole(
				"##layer",
				"Shown layer",
				shown,
				1,
				mask->Layers,
				1,
				"From the foot up. The one under it is dim"
			);
			panel.MaskLayer = shown - 1;
			ImGui::PopItemWidth();

			struct Way {
				const char *Label, *Help;
			};
			static constexpr Way WAYS[] = {
				{"This layer", "The brush paints the shown layer"},
				{"And over it", "The brush paints the shown layer and all over it"},
				{"All layers", "The brush paints straight through"},
			};
			for (size_t way = 0; way < std::size(WAYS); ++way) {
				if (way > 0) ImGui::SameLine(0.0f, near);
				if (BarChip(WAYS[way].Label, size_t(panel.Reach) == way, WAYS[way].Help))
					panel.Reach = MaskReach(way);
			}
			DrawMaskGrid(panel, *mask);
			const float all = float(mask->Cells);
			if (BarChip("Clear", false, "Empties as many layers as the brush paints"))
				for (uint32_t row = 0; row < mask->Cells; ++row)
					panel.PaintMask({0.5f, float(row) + 0.5f}, {all - 0.5f, float(row) + 0.5f}, false);
			ImGui::SameLine(0.0f, near);
			ImGui::BeginDisabled(panel.MaskLayer == 0);
			if (BarChip("As under it", false, "The shown layer becomes like the one under it") &&
				panel.MaskLayer > 0) {
				const size_t sheet = size_t(mask->Cells) * mask->Cells;
				const auto under = mask->Solid.begin() + ptrdiff_t(sheet * (panel.MaskLayer - 1));
				std::copy_n(under, sheet, under + ptrdiff_t(sheet));
			}
			ImGui::EndDisabled();
		}

		void DrawPresetTab(BiomeEditorPanel &panel) {
			const auto row = [&](std::string_view name) {
				if (ImGui::Selectable(std::string(name).c_str(), panel.Preset == name)) panel.Preset = name;
			};
			ImGui::TextDisabled("Built in");
			for (const engine::scene::ScatterPreset &preset : engine::scene::ScatterPresets())
				row(preset.Name);
			ImGui::TextDisabled("Yours");
			for (const BiomePreset &preset : panel.Own)
				row(preset.Name);
			if (panel.Own.empty()) ImGui::TextDisabled("  none kept yet");

			const auto write = [&] {
				std::string error;
				if (!WriteBiomePresets(panel.Own, error)) panel.Status = error;
			};
			const auto keep = [&](const ScatterStyle &style, const std::string &wanted) {
				BiomePreset preset;
				const auto taken = [&](const std::string &name) {
					return engine::scene::FindScatterPreset(name) != nullptr ||
						   std::ranges::find(panel.Own, name, &BiomePreset::Name) != panel.Own.end();
				};
				preset.Name = wanted;
				for (int number = 2; taken(preset.Name); ++number)
					preset.Name = wanted + " " + std::to_string(number);
				preset.Text = engine::scene::FormatScatterStyle(style);
				preset.Size = panel.Draft.Size;
				preset.Height = panel.Draft.Height;
				panel.Preset = preset.Name;
				panel.Own.push_back(std::move(preset));
				write();
			};
			const ScatterBiome *const biome = engine::scene::FindBiome(panel.Draft.Style, panel.Biome);
			const auto own = std::ranges::find(panel.Own, panel.Preset, &BiomePreset::Name);
			const std::optional<ScatterMaterial> stack = PresetStack(panel, panel.Preset);
			ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
			ImGui::BeginDisabled(!stack);
			if (BarChip("Start from it", false, "Takes the place of the whole stack") && stack) {
				panel.Draft = *stack;
				panel.Settle();
			}
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
			ImGui::BeginDisabled(own == panel.Own.end());
			const bool drop = BarChip("Forget", false, "Takes it out of yours");
			ImGui::EndDisabled();
			ImGui::EndDisabled();
			if (drop) {
				panel.Own.erase(own);
				write();
			}

			ImGui::Dummy({0.0f, engine::ui::Scaled(4.0f)});
			ImGui::TextUnformatted("Put it into this stack");
			ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
			(void)BarSlider(
				"##scale",
				"Scale",
				panel.PutScale,
				0.05f,
				10.0f,
				0.5f,
				"%.2f",
				"How large all in it is: a small world in a large one"
			);
			(void)BarSlider(
				"##amount", "Amount", panel.PutAmount, 0.0f, 1.0f, 1.0f, "%.2f", "How dense its pieces stand"
			);
			ImGui::PopItemWidth();
			ImGui::BeginDisabled(!stack);
			ImGui::BeginDisabled(biome == nullptr);
			const std::string into =
				"Into " + (biome != nullptr ? biome->Name : std::string("a biome")) + "###into";
			if (BarChip(into.c_str(), false, "It becomes a biome that lies in the chosen one") && stack)
				(void)panel.PutIn(stack->Style, panel.Preset, false);
			ImGui::EndDisabled();
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
			if (BarChip("Beside all", false, "It becomes a biome on all the ground") && stack)
				(void)panel.PutIn(stack->Style, panel.Preset, true);
			ImGui::EndDisabled();

			ImGui::Dummy({0.0f, engine::ui::Scaled(4.0f)});
			ImGui::TextUnformatted("Keep as yours");
			if (BarChip("This stack", false)) keep(panel.Draft.Style, "My stack");
			ImGui::SameLine(0.0f, engine::ui::Scaled(4.0f));
			ImGui::BeginDisabled(biome == nullptr);
			const std::string only = (biome != nullptr ? biome->Name : std::string("A biome")) + "###only";
			if (BarChip(only.c_str(), false, "The chosen biome with all that is in it") && biome != nullptr)
				keep(engine::scene::TakeBiome(panel.Draft.Style, biome->Name), biome->Name);
			ImGui::EndDisabled();
			if (own != panel.Own.end() && !drop) {
				ImGui::Dummy({0.0f, engine::ui::Scaled(2.0f)});
				NameBox(panel.Named, panel.Preset, [&](const std::string &name) {
					const bool taken =
						engine::scene::FindScatterPreset(name) != nullptr ||
						std::ranges::find(panel.Own, name, &BiomePreset::Name) != panel.Own.end();
					const auto kept = std::ranges::find(panel.Own, panel.Preset, &BiomePreset::Name);
					if (name.empty() || taken || kept == panel.Own.end()) {
						panel.Status = "that name is taken, or no name";
						return;
					}
					kept->Name = panel.Preset = name;
					write();
				});
			}
		}

		// Where each biome lies on flat ground, in the colours of the list.
		void DrawBiomeMap(BiomeEditorPanel &panel, float side) {
			constexpr int CELLS = BiomeEditorPanel::MAP_SIDE;
			const ScatterStyle &style = panel.Draft.Style;
			const auto place = [](float x, float y) {
				return Vector3{(x / CELLS - 0.5f) * MAP_SIZES, 0.0f, (y / CELLS - 0.5f) * MAP_SIZES};
			};
			const uint64_t key = Name(engine::scene::FormatScatterStyle(style)).Id();
			if (panel.MapCells.empty() || panel.MapKey != key) {
				panel.MapKey = key;
				panel.MapCells.resize(size_t(CELLS) * CELLS);
				for (int y = 0; y < CELLS; ++y)
					for (int x = 0; x < CELLS; ++x) {
						const auto weights =
							engine::scene::SampleBiomes(style, place(float(x) + 0.5f, float(y) + 0.5f));
						ImVec4 sum{0.0f, 0.0f, 0.0f, 1.0f};
						for (size_t at = 0; at < weights.size(); ++at) {
							const ImVec4 ink = ImGui::ColorConvertU32ToFloat4(BiomeInk(at));
							const float weight = std::clamp(weights[at], 0.0f, 1.0f);
							sum.x += (ink.x - sum.x) * weight;
							sum.y += (ink.y - sum.y) * weight;
							sum.z += (ink.z - sum.z) * weight;
						}
						panel.MapCells[size_t(y * CELLS + x)] = ImGui::ColorConvertFloat4ToU32(sum);
					}
			}
			const ImVec2 from = ImGui::GetCursorScreenPos();
			ImGui::InvisibleButton("##map", {side, side});
			ImDrawList &draw = *ImGui::GetWindowDrawList();
			const auto edge = [&](float start, int cell) {
				return std::floor(start + side * float(cell) / CELLS);
			};
			for (int y = 0; y < CELLS; ++y)
				for (int x = 0; x < CELLS;) {
					const ImU32 colour = panel.MapCells[size_t(y * CELLS + x)];
					int end = x + 1;
					while (end < CELLS && panel.MapCells[size_t(y * CELLS + end)] == colour)
						++end;
					draw.AddRectFilled(
						{edge(from.x, x), edge(from.y, y)}, {edge(from.x, end), edge(from.y, y + 1)}, colour
					);
					x = end;
				}
			if (!ImGui::IsItemHovered() || !ImGui::BeginTooltip()) return;
			const ImVec2 mouse = ImGui::GetIO().MousePos;
			const auto weights = engine::scene::SampleBiomes(
				style, place((mouse.x - from.x) / side * CELLS, (mouse.y - from.y) / side * CELLS)
			);
			for (size_t at = 0; at < weights.size(); ++at)
				if (weights[at] >= 0.005f)
					ImGui::Text("%3.0f %%  %s", double(weights[at] * 100.0f), style.Biomes[at].Name.c_str());
			ImGui::EndTooltip();
		}

		uint64_t FoldText(uint64_t key, std::string_view text) {
			for (const char letter : text)
				key = (key ^ uint64_t(static_cast<unsigned char>(letter))) * 0x100000001b3ull;
			return key;
		}
	}

	std::vector<BiomePreset> ReadBiomePresets(std::string &error) {
		std::vector<BiomePreset> presets;
		std::error_code missing;
		if (!std::filesystem::exists(ConfigPath(PRESET_FILE), missing)) return presets;
		nlohmann::json document;
		if (!ReadConfigDocument(PRESET_FILE, document, error)) return presets;
		const auto list = document.find("presets");
		if (list == document.end() || !list->is_array()) return presets;
		for (const nlohmann::json &entry : *list) {
			if (!entry.is_object()) continue;
			BiomePreset preset;
			const auto text = [&](const char *key) {
				const auto found = entry.find(key);
				return found != entry.end() && found->is_string() ? found->get<std::string>() : std::string{};
			};
			const auto number = [&](const char *key, float fallback, float most) {
				const auto found = entry.find(key);
				return found != entry.end() && found->is_number()
						   ? std::clamp(found->get<float>(), 0.001f, most)
						   : fallback;
			};
			preset.Name = text("name");
			preset.Text = text("text");
			preset.Size = number("size", preset.Size, 1000.0f);
			preset.Height = number("height", preset.Height, 10.0f);
			if (!preset.Name.empty() && StackOf(preset.Text, preset.Size, preset.Height))
				presets.push_back(std::move(preset));
		}
		return presets;
	}

	bool WriteBiomePresets(const std::vector<BiomePreset> &presets, std::string &error) {
		nlohmann::json list = nlohmann::json::array();
		for (const BiomePreset &preset : presets)
			list.push_back(
				{{"name", preset.Name},
				 {"text", preset.Text},
				 {"size", preset.Size},
				 {"height", preset.Height}}
			);
		return WriteConfigDocument(PRESET_FILE, {{"presets", std::move(list)}}, error);
	}

	ImU32 BiomeInk(size_t index) {
		// A golden step apart, so neighbours in the list never look alike.
		const float hue = std::fmod(0.3f + float(index) * 0.618034f, 1.0f);
		return ImColor::HSV(hue, 0.6f, 0.85f);
	}

	BiomeEditorPanel::BiomeEditorPanel()
		: ShellPicture("studio.biome-editor", engine::scene::SCATTER_SHADER, 0.35f, 0.55f) {
		if (const auto stack = PresetStack(*this, STARTING_STACK)) Draft = *stack;
		Preset = STARTING_STACK;
		Settle();
	}

	void BiomeEditorPanel::Settle() {
		const ScatterStyle &style = Draft.Style;
		if (engine::scene::FindBiome(style, Biome) == nullptr)
			Biome = style.Biomes.empty() ? "" : style.Biomes.front().Name;
		Piece = std::min(Piece, style.Pieces.empty() ? size_t(0) : style.Pieces.size() - 1);
		for (size_t at = 0; at < style.Pieces.size(); ++at) {
			const ScatterPiece &piece = style.Pieces[at];
			if (static_cast<ShellShape>(piece.Numbers.Shape) != ShellShape::Custom ||
				engine::scene::FindMask(style, piece.Mask) != nullptr)
				continue;
			const std::string given = style.Masks.empty()
										  ? AddMask("Mask", *engine::scene::StockMask(ShellShape::Box))
										  : style.Masks.front().Name;
			Draft.Style.Pieces[at].Mask = given;
		}
		const CellMask *const mask = engine::scene::FindMask(style, Mask);
		if (mask == nullptr) Mask = style.Masks.empty() ? "" : style.Masks.front().Name;
		if (mask != nullptr) MaskLayer = std::min(MaskLayer, mask->Layers - 1);
	}

	std::string BiomeEditorPanel::AddMask(std::string_view name, const CellMask &like) {
		std::vector<CellMask> &masks = Draft.Style.Masks;
		if (masks.size() >= engine::scene::MAXIMUM_SCATTER_MASKS) {
			Status = "a stack holds no more masks";
			return {};
		}
		CellMask made = like;
		made.Name = Mask = engine::scene::FreeMaskName(Draft.Style, name);
		masks.push_back(std::move(made));
		return Mask;
	}

	void BiomeEditorPanel::PaintMask(ImVec2 from, ImVec2 to, bool solid) {
		CellMask *const mask = engine::scene::FindMask(Draft.Style, Mask);
		if (mask == nullptr) return;
		const uint32_t least = Reach == MaskReach::All ? 0 : MaskLayer;
		const uint32_t end = Reach == MaskReach::Layer ? MaskLayer + 1 : mask->Layers;
		const ImVec2 way{to.x - from.x, to.y - from.y};
		const float far = std::max(std::abs(way.x), std::abs(way.y));
		// A pointer that is nowhere stands at the least number there is.
		if (!(far < 1e5f)) return;
		// Two steps in a cell leave no gap in a fast stroke.
		const int steps = int(far * 2.0f) + 1;
		for (int step = 0; step <= steps; ++step) {
			const float share = float(step) / float(steps);
			const float x = std::floor(from.x + way.x * share), y = std::floor(from.y + way.y * share);
			if (!(x >= 0.0f && y >= 0.0f && x < float(mask->Cells) && y < float(mask->Cells))) continue;
			for (uint32_t layer = least; layer < std::min(end, mask->Layers); ++layer)
				mask->Solid[mask->At(uint32_t(x), uint32_t(y), layer)] = solid ? 1 : 0;
		}
	}

	void BiomeEditorPanel::Shuffle() {
		static std::minstd_rand random{std::random_device{}()};
		std::uniform_int_distribution<int> seed(0, 999);
		Draft.Style.Common.Seed = float(seed(random));
		for (ScatterBiome &biome : Draft.Style.Biomes)
			biome.Numbers.Seed = float(seed(random));
	}

	bool BiomeEditorPanel::PutIn(const ScatterStyle &stack, std::string_view name, bool everywhere) {
		std::string problem;
		const std::string added = engine::scene::AddStack(
			Draft.Style,
			stack,
			name,
			everywhere ? std::string_view{} : std::string_view(Biome),
			PutScale,
			PutAmount,
			&problem
		);
		Status = problem;
		if (!added.empty()) Biome = added;
		return !added.empty();
	}

	bool WriteBiomes(
		Store &store,
		engine::world::WorldId world,
		Entity material,
		const ScatterMaterial &scatter,
		CommandLog &commands
	) {
		return WriteStyledMaterial(
			store, world, material, BiomeLook(scatter, "Edit a stack of biomes"), commands
		);
	}

	Entity CreateBiomes(
		Store &store,
		engine::world::WorldId world,
		const std::string &name,
		const ScatterMaterial &scatter,
		std::span<const Entity> parts,
		CommandLog &commands
	) {
		return CreateStyledMaterial(
			store, world, name, BiomeLook(scatter, "New stack of biomes"), parts, commands
		);
	}

	void Editor::OpenBiomeEditor() {
		ShowBiomeEditor = true;
		ImGui::SetWindowFocus("Biome Editor");
	}

	void Editor::DrawBiomeEditor() {
		BiomeEditorPanel &panel = State->Biomes;
		panel.PictureWanted = false;
		if (!ShowBiomeEditor || Universe == nullptr) return;
		ImGui::SetNextWindowSize(
			{engine::ui::Scaled(1040.0f), engine::ui::Scaled(700.0f)}, ImGuiCond_FirstUseEver
		);
		if (!BeginPanel("Biome Editor", &ShowBiomeEditor)) {
			ImGui::End();
			return;
		}
		++panel.PictureAge;
		if (!panel.OwnRead) {
			panel.OwnRead = true;
			panel.Own = ReadBiomePresets(panel.Status);
		}

		// --- read ---------------------------------------------------------------
		const WorldId world = SelectionWorld.IsValid() ? static_cast<WorldId>(SelectionWorld) : Active;
		const bool editable =
			world.IsValid() && AuthorityOf(world) == EditAuthority::Authoritative && Commands != nullptr;
		std::vector<Entity> parts;
		Entity chosen = NULL_ENTITY, wrong = NULL_ENTITY;
		std::optional<ScatterMaterial> held;
		if (world.IsValid())
			Universe->Enter(world, [&](Store &store) {
				for (const Entity selected : Selection) {
					if (!store.Alive(selected)) continue;
					const bool material = store.Has<engine::scene::MaterialRef>(selected);
					if (!material && WearsMaterial(store, selected)) parts.push_back(selected);
					const Entity worn = material ? selected : engine::scene::MaterialOf(store, selected);
					if (chosen != NULL_ENTITY || worn == NULL_ENTITY) continue;
					if (engine::scene::ScatterOf(store, worn))
						chosen = worn;
					else if (material)
						wrong = worn;
				}
				// Selecting something else keeps the stack that was open.
				if (chosen == NULL_ENTITY && panel.World == world && wrong == NULL_ENTITY)
					chosen = panel.Material;
				held = engine::scene::ScatterOf(store, chosen);
				if (held) panel.MaterialName = store.InstanceNameOf(chosen).Text();
			});
		if (!held) chosen = NULL_ENTITY;
		const bool other = panel.Material != chosen || panel.World != world;
		panel.Material = chosen;
		panel.World = world;
		if (held && (other || !ImGui::IsAnyItemActive())) panel.Draft = *held;
		panel.Settle();

		// --- what is edited -----------------------------------------------------
		std::function<bool(Store &, CommandLog &)> edit;
		const char *description = "";
		ImGui::AlignTextToFramePadding();
		if (held)
			ImGui::Text("Material %s", panel.MaterialName.c_str());
		else
			ImGui::TextDisabled("Not on a Material yet");
		ImGui::SameLine();
		if (held) {
			if (ImGui::Button("Let go")) {
				panel.Material = NULL_ENTITY;
				ClearRootSelection();
			}
			ImGui::SetItemTooltip("Goes on with this stack apart from the Material");
			ImGui::SameLine();
		}
		ImGui::BeginDisabled(!editable);
		if (wrong != NULL_ENTITY) {
			if (ImGui::Button("Put on this Material")) {
				description = "Edit a stack of biomes";
				edit = [wrong, world, stack = panel.Draft](Store &store, CommandLog &commands) {
					return WriteBiomes(store, world, wrong, stack, commands);
				};
			}
			ImGui::SetItemTooltip("Its shader becomes %s. Its maps stay", engine::scene::SCATTER_SHADER);
			ImGui::SameLine();
		}
		if (ImGui::Button("New Material")) {
			description = "New stack of biomes";
			edit = [&panel, parts, world, stack = panel.Draft](Store &store, CommandLog &commands) {
				panel.Material = CreateBiomes(store, world, "Biomes", stack, parts, commands);
				return panel.Material != NULL_ENTITY;
			};
		}
		ImGui::SetItemTooltip(
			parts.empty() ? "Makes a Material with this stack"
						  : "Makes a Material with this stack for the selected parts"
		);
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button("Copy text"))
			ImGui::SetClipboardText(engine::scene::FormatScatterStyle(panel.Draft.Style).c_str());
		ImGui::SetItemTooltip(
			"The stack as a script sets it: material:SetMaterialTexture(\"scatter\", text)"
		);
		ImGui::SameLine();
		if (ImGui::Button("Paste")) {
			const char *const text = ImGui::GetClipboardText();
			std::string problem;
			if (!engine::scene::ParseScatterStyle(text != nullptr ? text : "", panel.Draft.Style, &problem))
				panel.Status = std::move(problem);
			else
				panel.Status.clear();
			panel.Settle();
		}
		if (!panel.Status.empty()) {
			ImGui::SameLine();
			ImGui::TextUnformatted(panel.Status.c_str());
		}

		// --- the boards and the picture -----------------------------------------
		const ImVec2 room = ImGui::GetContentRegionAvail();
		const float gap = ImGui::GetStyle().ItemSpacing.x;
		const float board =
			std::floor(std::clamp(room.x * 0.29f, engine::ui::Scaled(215.0f), engine::ui::Scaled(640.0f)));
		const float middle = std::max(room.x - (board + gap) * 2.0f, engine::ui::Scaled(160.0f));
		const auto tab = [](const char *label, const auto &draw, ImGuiTabItemFlags flags = 0) {
			if (!ImGui::BeginTabItem(label, nullptr, flags)) return;
			ImGui::BeginChild("board", {0.0f, 0.0f});
			draw();
			ImGui::EndChild();
			ImGui::EndTabItem();
		};
		ImGui::BeginChild("left", {board, 0.0f});
		if (ImGui::BeginTabBar("##left")) {
			tab("Biomes", [&] { DrawBiomeTab(panel); });
			tab("Stack", [&] { DrawStackTab(panel); });
			ImGui::EndTabBar();
		}
		ImGui::EndChild();
		ImGui::SameLine();

		ImGui::BeginChild("middle", {middle, 0.0f});
		const float near = engine::ui::Scaled(4.0f);
		struct Look {
			const char *Label;
			float Orbit, Tip;
		};
		for (const Look &look :
			 {Look{"Front", 0.0f, 0.35f},
			  Look{"Side", 1.5708f, 0.35f},
			  Look{"Back", 3.1416f, 0.35f},
			  Look{"Top", 0.0f, 1.5f}}) {
			if (BarChip(look.Label, false)) {
				panel.Orbit = look.Orbit;
				panel.Tip = look.Tip;
			}
			ImGui::SameLine(0.0f, near);
		}
		if (BarChip("Random look", false, "New seeds: the same kinds of place, laid elsewhere"))
			panel.Shuffle();
		ImGui::SameLine(0.0f, near);
		if (BarChip("Map", panel.Map, "Where the biomes lie on flat ground, in the colours of the list"))
			panel.Map = !panel.Map;
		for (size_t shape = 0; shape < std::size(BIOME_SHAPES); ++shape) {
			if (shape > 0) ImGui::SameLine(0.0f, near);
			if (BarChip(BIOME_SHAPES[shape], size_t(panel.Shape) == shape)) panel.Shape = BiomeShape(shape);
		}
		ImGui::SameLine(0.0f, near);
		float shown[3] = {panel.Colour.R, panel.Colour.G, panel.Colour.B};
		if (ImGui::ColorEdit3("##colour", shown, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoInputs))
			panel.Colour = {shown[0], shown[1], shown[2]};
		ImGui::SetItemTooltip("The bare ground of the picture. A part or its maps give the real one");
		const float side = std::min(
			ImGui::GetContentRegionAvail().x,
			ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeightWithSpacing() * 2.0f
		);
		const float indent = std::floor((ImGui::GetContentRegionAvail().x - side) * 0.5f);
		if (indent > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
		if (panel.Map && side > 8.0f)
			DrawBiomeMap(panel, side);
		else
			panel.ShowPicture(side);
		if (!panel.ShaderError.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			ImGui::TextWrapped("%s", panel.ShaderError.c_str());
			ImGui::PopStyleColor();
		}
		const ScatterStyle &style = panel.Draft.Style;
		if (ImGui::BeginTable("counts", 5)) {
			const auto count = [](const char *label, const std::string &number) {
				ImGui::TableNextColumn();
				ImGui::TextDisabled("%s", label);
				ImGui::TextUnformatted(number.c_str());
			};
			count("Triangles", std::to_string(panel.Triangles));
			count("Draws", std::to_string(panel.DrawCalls));
			count("Layers", std::to_string(int(style.Common.Layers)));
			count(
				"Biomes",
				std::to_string(style.Biomes.size()) + " / " +
					std::to_string(engine::scene::MAXIMUM_SCATTER_BIOMES)
			);
			count(
				"Pieces",
				std::to_string(style.Pieces.size()) + " / " +
					std::to_string(engine::scene::MAXIMUM_SCATTER_PIECES)
			);
			ImGui::EndTable();
		}
		ImGui::EndChild();
		ImGui::SameLine();

		ImGui::BeginChild("right", {0.0f, 0.0f});
		if (ImGui::BeginTabBar("##right")) {
			tab("Pieces", [&] { DrawPieceTab(panel); });
			const ImGuiTabItemFlags front = std::exchange(panel.ShowMasks, false)
												? ImGuiTabItemFlags_SetSelected
												: ImGuiTabItemFlags_None;
			tab("Masks", [&] { DrawMaskTab(panel); }, front);
			tab("Presets", [&] { DrawPresetTab(panel); });
			ImGui::EndTabBar();
		}
		ImGui::EndChild();
		ImGui::End();

		// --- write --------------------------------------------------------------
		uint64_t key =
			FoldText(uint64_t(panel.Shape) + 1, engine::scene::FormatScatterStyle(panel.Draft.Style));
		for (const float value :
			 {panel.Draft.Size,
			  panel.Draft.Height,
			  panel.Draft.Wind,
			  panel.Colour.R,
			  panel.Colour.G,
			  panel.Colour.B})
			key = ShellPicture::Fold(key, value);
		panel.Want(key);

		// A drag is one edit, written when it is let go.
		if (!edit && editable && held && panel.Material == chosen && panel.Draft != *held &&
			!ImGui::IsAnyItemActive()) {
			description = "Edit a stack of biomes";
			edit = [chosen, world, stack = panel.Draft](Store &store, CommandLog &commands) {
				return WriteBiomes(store, world, chosen, stack, commands);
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
		if (!recording) panel.Status = "finish the active edit first";
	}

	bool Editor::RenderBiomePreviewSlot() {
		using namespace engine;
		BiomeEditorPanel &panel = State->Biomes;
		if (Renderer.Backend().Device == nullptr || !panel.PictureWanted || panel.Map) return false;
		ENGINE_PROFILE_CAT("biome preview", core::ProfileCategory::Render);
		if (!panel.Ready(Renderer, Shaders, ShaderEditsNow())) return false;
		if (LastPostProcessShader.IsValid()) {
			Renderer.ClearPostProcessShader();
			LastPostProcessShader = {};
		}
		const float size = panel.Draft.Size;
		scene::DrawInstance instance;
		instance.Mesh = panel.PictureName(panel.Shape == BiomeShape::Ball ? "ball" : "block");
		// The ground is as wide as the map, and lies a little under the middle of the picture.
		const float half = MAP_SIZES * 0.5f;
		instance.HalfExtent =
			panel.Shape == BiomeShape::Ground ? Vector3{half, 0.1f, half} * size : Vector3{size, size, size};
		if (panel.Shape == BiomeShape::Ground) instance.Frame = core::CFrame({0.0f, -0.25f * size, 0.0f});
		instance.Shader = panel.PictureShader;
		instance.Tint = panel.Colour;
		instance.MaterialTexture0 = Name(scene::FormatScatterStyle(panel.Draft.Style));
		scene::PutScatterValues(panel.Draft, instance.MaterialParameters, instance.MaterialParameterMask);
		const float radius = panel.Shape == BiomeShape::Ground ? size * half * 1.42f
							 : panel.Shape == BiomeShape::Ball ? size * (1.0f + panel.Draft.Height)
															   : size * (1.45f + panel.Draft.Height);
		panel.Capture(Renderer, Overlay, Interface, PreviewSlot(), std::span(&instance, 1), radius);
		return true;
	}
}
