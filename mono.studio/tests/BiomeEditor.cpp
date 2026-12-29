// The Biome Editor: the slider board, the presets of a person, stacks on Materials and their undo,
// a stack put into a stack, and the window drawn through a backend-free ImGui frame.

#include "BiomeEditor.hpp"

#include "EditorState.hpp"
#include "PanelPicture.hpp"
#include "SliderBoard.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <vector>

TEST_SUITE_ID("studio.biome_editor")
TEST_DEPENDS("engine.scene.scatterstyle")
TEST_DEPENDS("studio.commands")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::MaterialRef;
using engine::scene::ScatterMaterial;

namespace studio {
	struct BiomeEditorProbe {
		static bool Initialise(Editor &editor) {
			Options options;
			options.Headless = true;
			options.StartViewports = 1;
			const bool ready = editor.Initialise(options);
			editor.ShowBiomeEditor = true;
			return ready;
		}
		static void Open(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.ShowBiomeEditor = true;
		}
		static void Select(Editor &editor, engine::world::WorldId world, std::vector<Entity> entities) {
			editor.SelectionWorld = world;
			editor.Selection = std::move(entities);
		}
		static void Draw(Editor &editor) {
			editor.DrawBiomeEditor();
		}
		static bool Slot(Editor &editor) {
			return editor.RenderBiomePreviewSlot();
		}
		static BiomeEditorPanel &Panel(Editor &editor) {
			return editor.State->Biomes;
		}
		static CommandLog &Log(Editor &editor) {
			return *editor.Commands;
		}

		// The picture on screen, RGBA with 8 bits each, and its side.
		static std::vector<unsigned char> Picture(Editor &editor, uint32_t &side) {
			const BiomeEditorPanel &panel = editor.State->Biomes;
			std::vector<unsigned char> out;
			if (panel.PictureShown < 0) return out;
			const Name name = panel.Pictures[size_t(panel.PictureShown)];
			auto *const texture = static_cast<SDL_GPUTexture *>(editor.Renderer.TextureHandle(name));
			auto *const device = static_cast<SDL_GPUDevice *>(editor.Renderer.Backend().Device);
			uint32_t height = 0;
			if (texture == nullptr || !editor.Renderer.TextureSize(name, side, height)) return out;
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = side * height * 4;
			SDL_GPUTransferBuffer *const transfer = SDL_CreateGPUTransferBuffer(device, &info);
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			SDL_GPUTextureRegion region{};
			region.texture = texture;
			region.w = side;
			region.h = height;
			region.d = 1;
			SDL_GPUTextureTransferInfo destination{};
			destination.transfer_buffer = transfer;
			SDL_DownloadFromGPUTexture(copy, &region, &destination);
			SDL_EndGPUCopyPass(copy);
			SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			SDL_WaitForGPUFences(device, true, &fence, 1);
			SDL_ReleaseGPUFence(device, fence);
			out.resize(info.size);
			if (const void *const mapped = SDL_MapGPUTransferBuffer(device, transfer, false)) {
				std::memcpy(out.data(), mapped, out.size());
				SDL_UnmapGPUTransferBuffer(device, transfer);
			}
			SDL_ReleaseGPUTransferBuffer(device, transfer);
			const auto format = static_cast<SDL_GPUTextureFormat>(editor.Renderer.Backend().ColourFormat);
			if (format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
				format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB)
				for (size_t at = 0; at < out.size(); at += 4)
					std::swap(out[at], out[at + 2]);
			return out;
		}
	};
}

using studio::BiomeEditorProbe;

namespace {
	// Presets go to a folder of the test's own.
	struct OwnFolder {
		std::filesystem::path Before = studio::ConfigRoot();
		std::filesystem::path Folder;
		explicit OwnFolder(const char *name) : Folder(std::filesystem::temp_directory_path() / name) {
			std::filesystem::remove_all(Folder);
			studio::SetConfigRoot(Folder);
		}
		~OwnFolder() {
			studio::SetConfigRoot(Before);
			std::error_code ignored;
			std::filesystem::remove_all(Folder, ignored);
		}
	};

	void Press(const auto &draw, ImVec2 from, ImVec2 to) {
		panelpicture::Frame(draw, from);
		panelpicture::Frame(draw, from);
		panelpicture::Frame(draw, from, true);
		panelpicture::Frame(draw, to, true);
		panelpicture::Frame(draw, to, true);
		panelpicture::Frame(draw, to);
		panelpicture::Frame(draw);
	}
}

TEST_CASE("a slider board drags, types in groups and goes back", "[studio][biomes]") {
	panelpicture::Context context({640.0f, 700.0f});
	engine::scene::BiomeNumbers numbers, usual;
	ImVec2 from;
	const auto draw = [&] {
		ImGui::Begin("board");
		from = ImGui::GetCursorScreenPos();
		studio::SliderBoard board;
		board.Fields = engine::scene::BiomeFields();
		board.Values = engine::scene::StyleValues(numbers);
		board.Usual = engine::scene::StyleValues(usual);
		board.Shows = [](const engine::scene::StyleField &field) {
			return field.Kind != engine::scene::StyleKind::Switch;
		};
		(void)studio::DrawSliderBoard(board);
		ImGui::End();
	};
	panelpicture::Frame(draw);
	// The first group is the noise: its head, the choice, and then the size.
	const float text = ImGui::GetFontSize(), row = text + 5.0f + 2.0f,
				wide = (640.0f - 2.0f * from.x - 16.0f) / 3.0f;
	const auto at = [&](float share, int line) {
		return ImVec2{from.x + wide * share, from.y + text + 2.0f + row * (float(line) + 0.5f)};
	};
	const float before = numbers.Rough;
	Press(draw, at(0.5f, 3), at(0.8f, 3));
	CHECK(numbers.Rough == Approx(0.8f).margin(0.04));
	CHECK(numbers.Size == usual.Size);
	// The right button brings one back.
	ImGui::GetIO().AddMousePosEvent(at(0.3f, 3).x, at(0.3f, 3).y);
	panelpicture::Frame(draw, at(0.3f, 3));
	ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
	panelpicture::Frame(draw, at(0.3f, 3));
	ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
	panelpicture::Frame(draw, at(0.3f, 3));
	CHECK(numbers.Rough == before);
	// Reset brings the group back and no other.
	numbers.Detail = 5.0f;
	numbers.Warp = 1.0f;
	numbers.Claim = 0.7f;
	panelpicture::Click(draw, {from.x + wide - 10.0f, from.y + text * 0.5f});
	CHECK(numbers.Detail == usual.Detail);
	CHECK(numbers.Warp == usual.Warp);
	CHECK(numbers.Claim == 0.7f);
	panelpicture::SavePanelPicture("slider-board");
}

TEST_CASE("kept stacks come back, and a broken one is left out", "[studio][biomes]") {
	const OwnFolder folder("atomic-biome-presets");
	std::string error;
	CHECK(studio::ReadBiomePresets(error).empty());
	CHECK(error.empty());
	const std::vector<studio::BiomePreset> kept{
		{"Fairy ring", std::string(engine::scene::FindScatterPreset("Mushroom glade")->Text), 0.5f, 0.3f},
		{"Broken", "scatter:|biome=A;in=B", 1.0f, 0.2f},
	};
	REQUIRE(studio::WriteBiomePresets(kept, error));
	const auto again = studio::ReadBiomePresets(error);
	REQUIRE(again.size() == 1);
	CHECK(again.front() == kept.front());
}

TEST_CASE("the Biome Editor writes a drag as one edit and nests stacks", "[studio][biomes]") {
	const OwnFolder folder("atomic-biome-panel");
	panelpicture::Context context({1300.0f, 900.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::scene::RegisterSceneClasses();
	const auto world = editor.Universe->Create({.Name = Name("studio.biome-panel")});
	editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
	BiomeEditorProbe::Open(editor, world);
	const auto draw = [&] { BiomeEditorProbe::Draw(editor); };
	studio::BiomeEditorPanel &panel = BiomeEditorProbe::Panel(editor);

	Entity material, part;
	editor.Universe->Enter(world, [&](Store &store) {
		material = store.CreateInstance(engine::scene::MaterialClass(), "Meadow");
		MaterialRef &row = *store.GetMutable<MaterialRef>(material);
		row.Shader = Name(engine::scene::SCATTER_SHADER);
		row.MaterialTexture0 = Name("scatter:biome=Field;noise=Everywhere|piece=Grass;in=Field");
	});
	const auto stack = [&] {
		std::optional<ScatterMaterial> held;
		editor.Universe->Enter(world, [&](Store &store) {
			held = engine::scene::ScatterOf(store, material);
		});
		REQUIRE(held.has_value());
		return *held;
	};
	BiomeEditorProbe::Select(editor, world, {material});
	for (int frame = 0; frame < 3; ++frame)
		panelpicture::Frame(draw);
	CHECK(panel.Material == material);
	CHECK(panel.MaterialName == "Meadow");
	CHECK(panel.Biome == "Field");
	CHECK(panel.PictureWanted);
	studio::CommandLog &log = BiomeEditorProbe::Log(editor);
	CHECK_FALSE(log.CanUndo());

	// A glade at a quarter of its size goes into the field, and a daisy bed into the glade.
	panel.PutScale = 0.25f;
	panel.PutAmount = 0.8f;
	const auto preset = [](const char *name) {
		engine::scene::ScatterStyle style;
		REQUIRE(engine::scene::ParseScatterStyle(engine::scene::FindScatterPreset(name)->Text, style));
		return style;
	};
	REQUIRE(panel.PutIn(preset("Mushroom glade"), "Fairy ring", false));
	CHECK(panel.Biome == "Fairy ring");
	REQUIRE(panel.PutIn(preset("Blossom"), "Petals", false));
	CHECK(engine::scene::FindBiome(panel.Draft.Style, "Petals")->In == "Fairy ring");
	// Before anything is held the panel follows its Material, so an edit of the draft is written
	// at the end of the frame that makes it. Here that is the one below.
	const ScatterMaterial nested = panel.Draft;
	const auto redraw = [&] {
		panelpicture::Frame([&] {
			ImGui::SetActiveID(1, nullptr);
			BiomeEditorProbe::Draw(editor);
			ImGui::ClearActiveID();
		});
	};
	redraw();
	panel.Draft = nested;
	redraw();
	CHECK(stack().Style.Biomes.size() == 1);

	// The button of the preset board does it with one click and one edit.
	panelpicture::Frame(draw);
	CHECK(panel.Draft.Style.Biomes.size() == 1);
	panelpicture::Click(draw, panelpicture::TabAt("Presets"));
	panelpicture::Frame(draw);
	panel.Preset = "Mushroom glade";
	panelpicture::Frame(draw);
	const ImGuiWindow *right = nullptr;
	for (const ImGuiWindow *const window : GImGui->Windows)
		if (window->WasActive && std::string(window->Name).find("/right_") != std::string::npos &&
			std::string(window->Name).find("/board_") != std::string::npos)
			right = window;
	REQUIRE(right != nullptr);
	// Every place down the board's left edge under the list, until the stack has grown.
	const float row = GImGui->FontSize + GImGui->Style.ItemSpacing.y;
	const float list = row * float(engine::scene::ScatterPresets().size() + 4);
	for (float y = right->DC.CursorStartPos.y + list; y < right->Pos.y + right->Size.y && !log.CanUndo();
		 y += 9.0f)
		if (panel.Preset == "Mushroom glade") panelpicture::Click(draw, {right->Pos.x + 24.0f, y});
	REQUIRE(log.CanUndo());
	const size_t grown = stack().Style.Biomes.size();
	CHECK(grown > 1);
	REQUIRE(log.Undo());
	CHECK(stack().Style.Biomes.size() == 1);
	CHECK_FALSE(log.CanUndo());
	panelpicture::Frame(draw);
	CHECK(panel.Draft == stack());

	// New Material for the selected part.
	REQUIRE(log.Redo());
	for (int frame = 0; frame < 2; ++frame)
		panelpicture::Frame(draw);
	panelpicture::SavePanelPicture("biome-editor presets");
	panelpicture::Click(draw, panelpicture::TabAt("Pieces"));
	panel.Map = true;
	for (int frame = 0; frame < 2; ++frame)
		panelpicture::Frame(draw);
	CHECK(panel.MapCells.size() == size_t(panel.MAP_SIDE) * panel.MAP_SIDE);
	panelpicture::SavePanelPicture("biome-editor map");

	const auto recording = log.TryBeginRecording("test");
	REQUIRE(recording.has_value());
	editor.Universe->Enter(world, [&](Store &store) {
		part = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "Bank");
		(void)store.SetParent(part, engine::scene::WorkspaceOf(store));
		const Entity made =
			studio::CreateBiomes(store, world, "Bank biomes", nested, std::span(&part, 1), log);
		REQUIRE(made != NULL_ENTITY);
		CHECK(engine::scene::MaterialOf(store, part) == made);
		const auto worn = engine::scene::ScatterOf(store, made);
		REQUIRE(worn.has_value());
		CHECK(*worn == nested);
		CHECK_FALSE(studio::WriteBiomes(store, world, made, nested, log));
	});
	REQUIRE(log.FinishRecording(*recording, studio::FinishOperation::Commit));

	// Random look moves every biome and changes nothing else.
	panel.Draft = nested;
	panel.Shuffle();
	CHECK(panel.Draft != nested);
	CHECK(panel.Draft.Style.Biomes.size() == nested.Style.Biomes.size());
	CHECK(panel.Draft.Style.Pieces == nested.Style.Pieces);
}

TEST_CASE("the Biome Editor paints a mask and cuts a piece out of it", "[studio][biomes]") {
	using engine::scene::CellMask;
	using engine::scene::ShellShape;
	const OwnFolder folder("atomic-biome-masks");
	panelpicture::Context context({1300.0f, 900.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::scene::RegisterSceneClasses();
	const auto world = editor.Universe->Create({.Name = Name("studio.biome-masks")});
	editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
	BiomeEditorProbe::Open(editor, world);
	const auto draw = [&] { BiomeEditorProbe::Draw(editor); };
	studio::BiomeEditorPanel &panel = BiomeEditorProbe::Panel(editor);

	Entity material;
	editor.Universe->Enter(world, [&](Store &store) {
		material = store.CreateInstance(engine::scene::MaterialClass(), "Stones");
		MaterialRef &row = *store.GetMutable<MaterialRef>(material);
		row.Shader = Name(engine::scene::SCATTER_SHADER);
		row.MaterialTexture0 =
			Name("scatter:|piece=Steps;shape=Custom;mask=Step|piece=Bar|mask=Step;cells=8;layers=4");
	});
	const auto stack = [&] {
		std::optional<ScatterMaterial> held;
		editor.Universe->Enter(world, [&](Store &store) {
			held = engine::scene::ScatterOf(store, material);
		});
		REQUIRE(held.has_value());
		return held->Style;
	};
	const auto solid = [](const CellMask &mask) { return std::ranges::count(mask.Solid, 1); };
	BiomeEditorProbe::Select(editor, world, {material});
	for (int frame = 0; frame < 3; ++frame)
		panelpicture::Frame(draw);
	CHECK(panel.Mask == "Step");

	// A stroke across the grid is one edit. It goes through all layers, and one of the right hand.
	panelpicture::Click(draw, panelpicture::TabAt("Masks"));
	panelpicture::Frame(draw);
	const ImGuiWindow *board = nullptr;
	for (const ImGuiWindow *const window : GImGui->Windows)
		if (window->WasActive && std::string(window->Name).find("/right_") != std::string::npos &&
			std::string(window->Name).find("/board_") != std::string::npos)
			board = window;
	REQUIRE(board != nullptr);
	studio::CommandLog &log = BiomeEditorProbe::Log(editor);
	CHECK_FALSE(log.CanUndo());
	const float side = board->ContentRegionRect.GetWidth();
	// The grid is as high as it is wide, and one row of buttons is under it.
	const ImVec2 left{board->Pos.x + side * 0.1f, board->DC.CursorMaxPos.y - 30.0f - side * 0.5f};
	Press(draw, left, {left.x + side * 0.75f, left.y});
	REQUIRE(log.CanUndo());
	const CellMask painted = stack().Masks.at(0);
	CHECK(solid(painted) >= 6 * 4);
	CHECK(solid(painted) <= 8 * 4);
	CHECK(solid(painted) % 4 == 0);
	panelpicture::SavePanelPicture("biome-editor masks");
	REQUIRE(log.Undo());
	CHECK(solid(stack().Masks.at(0)) == 0);
	CHECK_FALSE(log.CanUndo());

	// How far the brush goes through, and strokes that leave the grid.
	panel.Draft.Style = stack();
	panel.Settle();
	panel.MaskLayer = 1;
	const auto mask = [&]() -> CellMask & { return *engine::scene::FindMask(panel.Draft.Style, panel.Mask); };
	panel.Reach = studio::MaskReach::Layer;
	panel.PaintMask({-900.0f, 2.5f}, {900.0f, 2.5f}, true);
	CHECK(solid(mask()) == 8);
	CHECK(mask().Solid[mask().At(0, 2, 1)] == 1);
	panel.Reach = studio::MaskReach::Up;
	panel.PaintMask({3.5f, 3.5f}, {3.5f, 3.5f}, true);
	CHECK(solid(mask()) == 8 + 3);
	panel.Reach = studio::MaskReach::All;
	panel.PaintMask({0.0f, 0.0f}, {7.9f, 7.9f}, true);
	// The diagonal crosses the row once and the cell three layers high.
	CHECK(solid(mask()) == 8 + 3 + 8 * 4 - 1 - 3);
	for (float row = 0.5f; row < 8.0f; ++row)
		panel.PaintMask({0.5f, row}, {7.5f, row}, false);
	CHECK(solid(mask()) == 0);
	panel.PaintMask({-3.0f, -3.0f}, {-1.0f, 99.0f}, true);
	CHECK(solid(mask()) == 0);

	// A piece that asks for one and has none gets the first, or a box where the stack has none.
	panel.Draft.Style.Pieces[1].Numbers.Shape = float(ShellShape::Custom);
	panel.Settle();
	CHECK(panel.Draft.Style.Pieces[1].Mask == "Step");
	CHECK(engine::scene::RemoveMask(panel.Draft.Style, "Step"));
	panel.Settle();
	CHECK(panel.Mask.empty());
	panel.Draft.Style.Pieces[1].Numbers.Shape = float(ShellShape::Custom);
	panel.Settle();
	REQUIRE(panel.Draft.Style.Masks.size() == 1);
	CHECK(panel.Draft.Style.Masks[0].Solid == engine::scene::StockMask(ShellShape::Box)->Solid);
	CHECK(engine::scene::CheckScatterStyle(panel.Draft.Style));
	const CellMask heart = *engine::scene::StockMask(ShellShape::Heart);
	while (panel.Draft.Style.Masks.size() < engine::scene::MAXIMUM_SCATTER_MASKS)
		CHECK(panel.AddMask("Heart", heart) == panel.Mask);
	CHECK(panel.AddMask("Heart", heart).empty());
	CHECK_FALSE(panel.Status.empty());
	CHECK(engine::scene::CheckScatterStyle(panel.Draft.Style));
}

TEST_CASE("the Biome Editor pictures its presets", "[studio][biomes][gpu][.]") {
	const OwnFolder folder("atomic-biome-pictures");
	studio::Editor editor;
	REQUIRE(BiomeEditorProbe::Initialise(editor));
	studio::BiomeEditorPanel &panel = BiomeEditorProbe::Panel(editor);
	ImGui::GetIO().DisplaySize = {1300.0f, 800.0f};
	const auto show = [&](const std::string &name) {
		for (int frame = 0; frame < 12; ++frame) {
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({0, 0}, ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize, ImGuiCond_Always);
			ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
			BiomeEditorProbe::Draw(editor);
			ImGui::Render();
			(void)BiomeEditorProbe::Slot(editor);
		}
		INFO(name << " " << panel.ShaderError);
		REQUIRE(panel.ShaderError.empty());
		REQUIRE(panel.Pictured == panel.PictureKey);
		uint32_t side = 0;
		const auto picture = BiomeEditorProbe::Picture(editor, side);
		REQUIRE(side > 0);
		panelpicture::SavePanelPicture(
			name,
			{ImTextureRef(panel.PictureHandle).GetTexID(),
			 static_cast<int>(side),
			 static_cast<int>(side),
			 picture.data()}
		);
		return picture;
	};
	std::vector<unsigned char> last;
	for (const engine::scene::ScatterPreset &preset : engine::scene::ScatterPresets()) {
		REQUIRE(engine::scene::ParseScatterStyle(preset.Text, panel.Draft.Style));
		panel.Draft.Size = preset.Size;
		panel.Draft.Height = preset.Height;
		auto picture = show("biome-editor " + std::string(preset.Name));
		CHECK(picture != last);
		CHECK(panel.Triangles > 0);
		last = std::move(picture);
	}
	// A glade a third as large in a meadow.
	engine::scene::ScatterStyle glade;
	REQUIRE(
		engine::scene::ParseScatterStyle(engine::scene::FindScatterPreset("Meadow")->Text, panel.Draft.Style)
	);
	REQUIRE(
		engine::scene::ParseScatterStyle(engine::scene::FindScatterPreset("Mushroom glade")->Text, glade)
	);
	panel.Settle();
	panel.PutScale = 0.35f;
	REQUIRE(panel.PutIn(glade, "Fairy ring", false));
	CHECK(show("biome-editor nested") != last);
}
