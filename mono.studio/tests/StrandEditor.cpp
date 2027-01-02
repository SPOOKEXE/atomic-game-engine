// The Strand Editor: coats on Materials and their undo, the head it inserts, the handles of
// one strand, and the window drawn through a backend-free ImGui frame.

#include "StrandEditor.hpp"

#include "EditorState.hpp"
#include "PanelPicture.hpp"
#include "StrandCoats.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/StrandStyle.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.strand_editor")
TEST_DEPENDS("engine.scene.strandstyle")
TEST_DEPENDS("studio.commands")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::MaterialRef;
using engine::scene::StrandStyle;

namespace studio {
	struct StrandEditorProbe {
		static bool Initialise(Editor &editor) {
			Options options;
			options.Headless = true;
			options.StartViewports = 1;
			const bool ready = editor.Initialise(options);
			editor.ShowStrandEditor = true;
			return ready;
		}
		static void Open(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.ShowStrandEditor = true;
		}
		static void Select(Editor &editor, engine::world::WorldId world, std::vector<Entity> entities) {
			editor.SelectionWorld = world;
			editor.Selection = std::move(entities);
		}
		static void Draw(Editor &editor) {
			editor.DrawStrandEditor();
		}
		static bool Slot(Editor &editor) {
			return editor.RenderStrandPreviewSlot();
		}
		static StrandEditorPanel &Panel(Editor &editor) {
			return editor.State->Strands;
		}
		static CommandLog &Log(Editor &editor) {
			return *editor.Commands;
		}
		static bool Ready(Editor &editor, ShellPicture &panel, engine::render::ShaderEdits edits) {
			return panel.Ready(editor.Renderer, editor.Shaders, edits);
		}
		static ShellPicture &Biomes(Editor &editor) {
			return editor.State->Biomes;
		}
		static bool HasShader(Editor &editor, const ShellPicture &panel) {
			return editor.Renderer.HasShader(panel.PictureShader, panel.PictureOwner);
		}

		// The picture on screen, RGBA with 8 bits each, and its side.
		static std::vector<unsigned char> Picture(Editor &editor, uint32_t &side) {
			const StrandEditorPanel &panel = editor.State->Strands;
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

using studio::StrandEditorProbe;

namespace {
	engine::world::WorldId OpenSalon(engine::world::Universe &universe, const char *name) {
		engine::scene::RegisterSceneClasses();
		const auto world = universe.Create({.Name = Name(name)});
		universe.Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		return world;
	}

	const studio::StrandCoat &PresetCoat(const char *name) {
		const studio::CoatPreset *const preset = studio::FindCoatPreset(name);
		REQUIRE(preset != nullptr);
		return preset->Coat;
	}

	// Presses at `from`, drags to `to` and lets go.
	template <class Draw> void Drag(const Draw &draw, ImVec2 from, ImVec2 to) {
		panelpicture::Frame(draw, from);
		panelpicture::Frame(draw, from);
		panelpicture::Frame(draw, from, true);
		panelpicture::Frame(draw, to, true);
		panelpicture::Frame(draw, to, true);
		panelpicture::Frame(draw, to);
		panelpicture::Frame(draw);
	}
}

TEST_CASE("a coat is put on a Material, read back, undone, and a head is made", "[studio][strands]") {
	engine::world::Universe universe;
	const auto world = OpenSalon(universe, "studio.strand-coats");
	studio::CommandLog commands(universe);
	const auto read = [&](auto body) { universe.Enter(world, [&](Store &store) { body(store); }); };
	const auto edit = [&](auto body) {
		const auto recording = commands.TryBeginRecording("strands");
		REQUIRE(recording.has_value());
		bool changed = false;
		universe.Enter(world, [&](Store &store) { changed = body(store); });
		REQUIRE(commands.FinishRecording(
			*recording, changed ? studio::FinishOperation::Commit : studio::FinishOperation::Cancel
		));
		return changed;
	};

	// Every preset is a style its text gives back.
	for (const studio::CoatPreset &preset : studio::CoatPresets()) {
		INFO(preset.Name);
		StrandStyle again;
		REQUIRE(engine::scene::ParseStrandStyle(engine::scene::FormatStrandStyle(preset.Coat.Style), again));
		CHECK(again == preset.Coat.Style);
	}

	Entity material;
	const studio::StrandCoat &wool = PresetCoat("Wool"), &fox = PresetCoat("Fox");
	REQUIRE(edit([&](Store &store) {
		material = studio::CreateCoat(store, world, "Coat", wool, {}, commands);
		return material != NULL_ENTITY;
	}));
	const auto coat = [&] {
		std::optional<studio::StrandCoat> held;
		read([&](Store &store) { held = studio::CoatOf(store, material); });
		return held;
	};
	REQUIRE(coat().has_value());
	CHECK(*coat() == wool);
	const auto write = [&](const studio::StrandCoat &next) {
		return edit([&](Store &store) { return studio::WriteCoat(store, world, material, next, commands); });
	};
	REQUIRE(write(fox));
	CHECK_FALSE(write(fox));
	CHECK(*coat() == fox);
	REQUIRE(commands.Undo());
	CHECK(*coat() == wool);
	REQUIRE(commands.Redo());
	CHECK(*coat() == fox);

	// One made with the numbers of the shader becomes a style; another shader is no coat.
	read([&](Store &store) {
		MaterialRef &row = *store.GetMutable<MaterialRef>(material);
		row = {};
		row.Shader = Name(studio::COAT_SHADER);
		const auto *const strands = engine::scene::FurLayout().Find("strands");
		REQUIRE(strands != nullptr);
		row.Parameters[strands->Offset] = 42.0f;
		row.ParameterMask = static_cast<uint16_t>(1u << strands->Offset);
	});
	REQUIRE(coat().has_value());
	CHECK(coat()->Style.Strands == 42.0f);
	read([&](Store &store) { store.GetMutable<MaterialRef>(material)->Shader = Name("engine.Glass"); });
	CHECK_FALSE(coat().has_value());

	for (const studio::HeadPieceShape &shape : studio::HeadShapes()) {
		INFO(shape.Name);
		CHECK_FALSE(shape.Mesh.Indices.empty());
		CHECK(std::ranges::all_of(shape.Mesh.Vertices, [](const engine::assets::MeshVertex &vertex) {
			float sum = 0.0f;
			for (const float value : vertex.Position)
				sum += value;
			for (const float value : vertex.Normal)
				sum += value;
			return std::isfinite(sum);
		}));
	}

	// The head is a Model of four parts whose Materials are the coats it was given.
	const auto coats = studio::StrandEditorPanel::StartingHead();
	Entity head;
	REQUIRE(edit([&](Store &store) {
		head = studio::InsertHead(store, world, {0.0f, 5.0f, 0.0f}, coats, commands);
		return head != NULL_ENTITY;
	}));
	read([&](Store &store) {
		for (size_t index = 0; index < studio::HEAD_PIECES; ++index) {
			const Entity part = store.FindFirstChild(head, studio::HeadShapes()[index].Name);
			INFO(studio::HeadShapes()[index].Name);
			REQUIRE(part != NULL_ENTITY);
			const auto worn = studio::CoatOf(store, engine::scene::MaterialOf(store, part));
			REQUIRE(worn.has_value());
			CHECK(*worn == coats[index]);
			const auto &row = *store.Get<MaterialRef>(engine::scene::MaterialOf(store, part));
			CHECK(row.MaterialTexture0.IsValid() == (index == size_t(studio::HeadPiece::Stubble)));
		}
	});
	// Stubble grows on the jaw and not on the brow.
	const engine::assets::TextureData &map = studio::HeadStubbleMap();
	const auto grown = [&](float u, float v) {
		const size_t at = size_t(v * float(map.Height)) * map.Width + size_t(u * float(map.Width));
		return std::to_integer<int>(map.Pixels[at * 4]);
	};
	CHECK(grown(0.5f, 0.1f) > 60);
	CHECK(grown(0.3f, 0.2f) > 60);
	CHECK(grown(0.5f, 0.6f) == 0);
	REQUIRE(commands.Undo());
	read([&](Store &store) { CHECK_FALSE(store.Alive(head)); });
}

TEST_CASE("the handles of one strand shape its cut and its side", "[studio][strands]") {
	// A circle passes 1 on its diagonal and a square its corner.
	CHECK(studio::SquareThrough(1.0f) == Approx(0.0f).margin(1e-3));
	CHECK(studio::SquareThrough(1.41f) == Approx(1.0f).margin(0.05));
	CHECK(studio::SquareThrough(0.7f) < -0.6f);

	panelpicture::Context context({400.0f, 300.0f});
	constexpr float SIDE = 200.0f;
	StrandStyle style;
	ImVec2 from;
	const auto cut = [&] {
		ImGui::Begin("cut");
		from = ImGui::GetCursorScreenPos();
		(void)studio::DrawStrandCut(style, SIDE);
		ImGui::End();
	};
	panelpicture::Frame(cut);
	const ImVec2 middle{from.x + SIDE * 0.5f, from.y + SIDE * 0.5f};
	const float reach = SIDE * 0.33f;
	Drag(cut, {middle.x, middle.y - reach * style.Aspect}, {middle.x, middle.y - reach * 0.4f});
	CHECK(style.Aspect == Approx(0.4f).margin(0.03));
	const float round = style.Square;
	Drag(
		cut,
		{middle.x + reach * 0.7071f, middle.y - reach * 0.7071f * style.Aspect},
		{middle.x + reach * 0.95f, middle.y - reach * 0.95f * style.Aspect}
	);
	CHECK(style.Square > round + 0.3f);

	const auto side = [&] {
		ImGui::Begin("side");
		from = ImGui::GetCursorScreenPos();
		(void)studio::DrawStrandSide(style, {SIDE, SIDE});
		ImGui::End();
	};
	panelpicture::Frame(side);
	const float pad = 10.0f, foot = from.y + SIDE - pad, tall = SIDE - pad * 2.0f;
	const float scale = (SIDE * 0.5f - pad) / 1.5f;
	const float centre = from.x + SIDE * 0.5f;
	Drag(side, {centre + style.RootWidth * scale, foot}, {centre + 0.6f * scale, foot});
	CHECK(style.RootWidth == Approx(0.6f).margin(0.03));
	Drag(
		side,
		{centre + style.MiddleWidth * scale, foot - style.MiddleAt * tall},
		{centre + 1.2f * scale, foot - 0.7f * tall}
	);
	CHECK(style.MiddleWidth == Approx(1.2f).margin(0.03));
	CHECK(style.MiddleAt == Approx(0.7f).margin(0.02));
	Drag(side, {centre + style.TipWidth * scale, foot - tall}, {centre + 0.5f * scale, foot - tall});
	CHECK(style.TipWidth == Approx(0.5f).margin(0.03));
}

TEST_CASE("a drag in the Strand Editor is one edit of the selected Material", "[studio][strands]") {
	panelpicture::Context context({900.0f, 1000.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const auto world = OpenSalon(*editor.Universe, "studio.strand-panel");
	StrandEditorProbe::Open(editor, world);
	const auto draw = [&] { StrandEditorProbe::Draw(editor); };
	studio::StrandEditorPanel &panel = StrandEditorProbe::Panel(editor);

	Entity material;
	editor.Universe->Enter(world, [&](Store &store) {
		material = store.CreateInstance(engine::scene::MaterialClass(), "Beard");
		MaterialRef &row = *store.GetMutable<MaterialRef>(material);
		row.Shader = Name(studio::COAT_SHADER);
		row.MaterialTexture1 = Name(engine::scene::FormatStrandStyle(PresetCoat("Wool").Style));
	});
	StrandEditorProbe::Select(editor, world, {material});
	for (int frame = 0; frame < 3; ++frame)
		panelpicture::Frame(draw);
	CHECK(panel.Material == material);
	CHECK(panel.MaterialName == "Beard");
	CHECK(panel.Draft.Style == PresetCoat("Wool").Style);
	CHECK(panel.PictureWanted);
	CHECK_FALSE(StrandEditorProbe::Log(editor).CanUndo());

	// The strand's cut is the first thing of the left side.
	const ImGuiWindow *left = nullptr;
	for (const ImGuiWindow *const window : GImGui->Windows)
		if (std::string(window->Name).find("/strand_") != std::string::npos) left = window;
	REQUIRE(left != nullptr);
	const float cut = std::min((left->Size.x - ImGui::GetStyle().ItemSpacing.x) * 0.5f, 190.0f);
	const ImVec2 middle{left->DC.CursorStartPos.x + cut * 0.5f, left->DC.CursorStartPos.y + cut * 0.5f};
	const float reach = cut * 0.33f, before = panel.Draft.Style.Aspect;
	Drag(draw, {middle.x, middle.y - reach * before}, {middle.x, middle.y - reach * 0.5f});
	const auto aspect = [&] {
		std::optional<studio::StrandCoat> held;
		editor.Universe->Enter(world, [&](Store &store) { held = studio::CoatOf(store, material); });
		return held ? held->Style.Aspect : -1.0f;
	};
	CHECK(aspect() == Approx(0.5f).margin(0.03));
	REQUIRE(StrandEditorProbe::Log(editor).CanUndo());
	REQUIRE(StrandEditorProbe::Log(editor).Undo());
	CHECK(aspect() == Approx(before));
	panelpicture::Frame(draw);
	CHECK(panel.Draft.Style.Aspect == Approx(before));
	CHECK_FALSE(StrandEditorProbe::Log(editor).CanUndo());
	panelpicture::SavePanelPicture("strand-editor");
}

TEST_CASE("a picture of layers waits for its shader without holding a frame", "[studio][strands][gpu][.]") {
	studio::Editor editor;
	REQUIRE(StrandEditorProbe::Initialise(editor));
	for (studio::ShellPicture *const panel :
		 {static_cast<studio::ShellPicture *>(&StrandEditorProbe::Panel(editor)),
		  &StrandEditorProbe::Biomes(editor)}) {
		INFO(panel->PictureOwner.Text());
		panel->PictureWanted = true;
		panel->PictureAge = 100;
		const auto ready = [&](engine::render::ShaderEdits edits) {
			return StrandEditorProbe::Ready(editor, *panel, edits);
		};
		// Asked for and not made: that call would have taken as long as the compiler.
		CHECK_FALSE(ready(engine::render::ShaderEdits::Behind));
		CHECK_FALSE(StrandEditorProbe::HasShader(editor, *panel));
		CHECK(panel->ShaderWorld != nullptr);
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
		while (!ready(engine::render::ShaderEdits::Behind) && std::chrono::steady_clock::now() < end) {
			REQUIRE(panel->ShaderError.empty());
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(StrandEditorProbe::HasShader(editor, *panel));
		CHECK(panel->ShaderWorld == nullptr);
		CHECK(ready(engine::render::ShaderEdits::Behind));
	}
}

TEST_CASE("the Strand Editor pictures its coats and the head", "[studio][strands][gpu][.]") {
	studio::Editor editor;
	REQUIRE(StrandEditorProbe::Initialise(editor));
	studio::StrandEditorPanel &panel = StrandEditorProbe::Panel(editor);
	ImGui::GetIO().DisplaySize = {1200.0f, 1100.0f};
	const auto show = [&](const char *name) {
		for (int frame = 0; frame < 12; ++frame) {
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({0, 0}, ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize, ImGuiCond_Always);
			ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
			StrandEditorProbe::Draw(editor);
			ImGui::Render();
			(void)StrandEditorProbe::Slot(editor);
		}
		INFO(name << " " << panel.ShaderError);
		REQUIRE(panel.ShaderError.empty());
		REQUIRE(panel.Pictured == panel.PictureKey);
		uint32_t side = 0;
		const auto picture = StrandEditorProbe::Picture(editor, side);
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
	for (const studio::CoatPreset &preset : studio::CoatPresets()) {
		panel.Draft = preset.Coat;
		panel.Colour = preset.Colour;
		auto picture = show((std::string("strand-editor ") + preset.Name).c_str());
		CHECK(picture != last);
		CHECK(panel.Triangles > 0);
		last = std::move(picture);
	}
	panel.Shape = studio::StrandShape::Head;
	panel.Piece = studio::HeadPiece::Hair;
	panel.Draft = panel.Head[size_t(panel.Piece)];
	CHECK(show("strand-editor head") != last);
}
