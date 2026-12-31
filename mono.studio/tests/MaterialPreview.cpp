#include "EditorState.hpp"
#include "PanelPicture.hpp"
#include "TexturePicture.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <studio/Editor.hpp>
#include <thread>

TEST_SUITE_ID("studio.materialpreview")
TEST_DEPENDS("studio.viewports")

namespace studio {
	// Reaches the panel's state the way the editor's own frame does.
	struct MaterialPreviewProbe {
		static bool Initialise(Editor &editor) {
			Options options;
			options.Headless = true;
			options.StartViewports = 1;
			return editor.Initialise(options);
		}

		// A graph in the active world, selected.
		static engine::ecs::Entity SelectGraph(Editor &editor, const char *document) {
			engine::ecs::Entity graph{};
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				graph = store.CreateInstance(engine::scene::MaterialGraphClass(), "Glow");
				REQUIRE(engine::scene::SetShaderSource(store, graph, document));
			});
			editor.SelectionWorld = editor.Active;
			editor.Selection = std::vector<engine::ecs::Entity>{graph};
			editor.ShowMaterialPreview = true;
			return graph;
		}

		static void Edit(Editor &editor, engine::ecs::Entity graph, const char *document) {
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				REQUIRE(engine::scene::SetShaderSource(store, graph, document));
			});
		}

		// One frame of the panel, then the preview slot as the editor's
		// rotation would draw it.
		static bool Frame(Editor &editor) {
			ImGui::NewFrame();
			editor.DrawMaterialPreview();
			ImGui::Render();
			return editor.RenderMaterialPreviewSlot();
		}

		// A dissolve graph worn by two materials that differ in one value.
		struct Dissolve {
			engine::ecs::Entity Graph, Solid, Eaten;
		};
		static Dissolve AddDissolve(Editor &editor, const char *document) {
			Dissolve out;
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				out.Graph = store.CreateInstance(engine::scene::MaterialGraphClass(), "Dissolve");
				REQUIRE(engine::scene::SetShaderSource(store, out.Graph, document));
				for (engine::ecs::Entity *made : {&out.Solid, &out.Eaten}) {
					*made = store.CreateInstance(engine::scene::MaterialClass(), "Material");
					auto &row = *store.GetMutable<engine::scene::MaterialRef>(*made);
					row.Shader = engine::core::Name("Dissolve");
					row.Parameters[0] = made == &out.Solid ? 0.0f : 0.55f;
					row.ParameterMask = 1;
				}
			});
			editor.ShowMaterialPreview = true;
			editor.ShowMaterialGraph = true;
			// Pictures are compared, so the turntable stands still.
			editor.MaterialPreviewTurning = false;
			return out;
		}

		static void Select(Editor &editor, engine::ecs::Entity entity) {
			editor.SelectionWorld = editor.Active;
			editor.Selection = std::vector<engine::ecs::Entity>{entity};
		}

		// Both panels, then the slot.
		static bool PanelsFrame(Editor &editor) {
			ImGui::NewFrame();
			editor.DrawMaterialPreview();
			editor.DrawMaterialGraph();
			ImGui::Render();
			return editor.RenderMaterialPreviewSlot();
		}

		// The graph panel alone over the whole display, saved as a picture when
		// `STUDIO_PANEL_PICTURES` asks. The first frame lays the canvas out.
		static void SaveGraphPanel(Editor &editor, const char *name) {
			const engine::assets::TextureData ball = Picture(editor);
			for (int frame = 0; frame < 3; ++frame) {
				ImGui::NewFrame();
				ImGui::SetNextWindowPos({0, 0}, ImGuiCond_Always);
				ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize, ImGuiCond_Always);
				ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
				editor.DrawMaterialGraph();
				ImGui::Render();
			}
			panelpicture::SavePanelPicture(
				name,
				{ImTextureRef(editor.MaterialPreviewHandle).GetTexID(),
				 static_cast<int>(ball.Width),
				 static_cast<int>(ball.Height),
				 reinterpret_cast<const unsigned char *>(ball.Pixels.data())}
			);
		}

		static const MaterialGraphPanel &Panel(const Editor &editor) {
			return editor.State->MaterialGraph;
		}

		static bool Bake(Editor &editor, std::string &status) {
			return editor.BakeMaterialGraphAsset(status);
		}

		static bool Publish(Editor &editor, const std::string &seed, std::string &status) {
			return editor.PublishMaterialGraph(seed, status);
		}

		template <typename Function> static void Enter(Editor &editor, Function &&function) {
			editor.Universe->Enter(editor.Active, std::forward<Function>(function));
		}

		// As in a Studio with a person before it, whose frames do not wait for a shader.
		static void GoOn(Editor &editor) {
			editor.Settings.Headless = false;
		}

		// The flat shape, standing to face the camera.
		static void Flat(Editor &editor) {
			editor.MaterialPreviewShape = 2;
			editor.MaterialPreviewTurning = false;
		}

		static const std::string &Error(const Editor &editor) {
			return editor.MaterialPreviewError;
		}

		// The picture last captured, as 8-bit RGBA (red first), or empty.
		static engine::assets::TextureData Picture(Editor &editor) {
			if (editor.MaterialPreviewShown < 0) return {};
			return texturepicture::Read(
				editor.Renderer, editor.MaterialPreviewTextures[editor.MaterialPreviewShown]
			);
		}
	};
}

TEST_CASE(
	"the material preview draws the selected graph and reports one that does not compile",
	"[studio][material][gpu][.]"
) {
	studio::Editor editor;
	REQUIRE(studio::MaterialPreviewProbe::Initialise(editor));
	// A graph that glows red whatever the light.
	studio::MaterialPreviewProbe::SelectGraph(
		editor,
		"parameter vec3 colour = 1, 0, 0\n"
		"output Albedo = colour\n"
		"output Emissive = colour\n"
	);
	bool drawn = false;
	for (int frame = 0; frame < 30 && !drawn; ++frame)
		drawn = studio::MaterialPreviewProbe::Frame(editor);
	INFO(studio::MaterialPreviewProbe::Error(editor));
	REQUIRE(studio::MaterialPreviewProbe::Error(editor).empty());
	REQUIRE(drawn);
	const auto picture = studio::MaterialPreviewProbe::Picture(editor);
	REQUIRE(picture.Width > 0);
	REQUIRE(picture.Pixels.size() >= size_t(picture.Width) * picture.Height * 4);
	// The middle of the picture is the shape, wearing the graph.
	const size_t at = (size_t(picture.Height / 2) * picture.Width + picture.Width / 2) * 4;
	const int r = std::to_integer<int>(picture.Pixels[at]), g = std::to_integer<int>(picture.Pixels[at + 1]),
			  b = std::to_integer<int>(picture.Pixels[at + 2]);
	INFO("centre " << r << " " << g << " " << b);
	CHECK(r > 120);
	CHECK(r > 3 * g);
	CHECK(r > 3 * b);

	// The next graph selected does not compile, and its first line says why.
	studio::MaterialPreviewProbe::SelectGraph(editor, "node a = add uv normal\n");
	(void)studio::MaterialPreviewProbe::Frame(editor);
	CHECK(studio::MaterialPreviewProbe::Error(editor).starts_with("1: "));
}

TEST_CASE(
	"a dissolve with two instances is baked, published, broken by an edit and still drawn",
	"[studio][material][gpu][.]"
) {
	using Probe = studio::MaterialPreviewProbe;
	studio::Editor editor;
	REQUIRE(Probe::Initialise(editor));
	const std::string document = "parameter float amount = 0\n"
								 "node n = noise position 5\n"
								 "output Albedo = vec3 1 0 0\n"
								 "output Emissive = vec3 1 0 0\n"
								 "discard step amount n\n";
	const Probe::Dissolve world = Probe::AddDissolve(editor, document.c_str());
	// The seed of `engine::assets::DevelopmentSigningKey`, which a fresh install trusts.
	const std::string seed = "a70e1c9d54338b62f1402ad67718bc0593ee6f214cb80d7a35c2998650fb1348";

	// Red pixels of the preview wearing what is selected.
	const auto red = [&](engine::ecs::Entity selected, const char *shot) {
		Probe::Select(editor, selected);
		int drawn = 0;
		for (int frame = 0; frame < 60 && drawn < 2; ++frame)
			drawn += Probe::PanelsFrame(editor) ? 1 : 0;
		// A capture left from before would pass for a picture.
		REQUIRE(drawn == 2);
		const auto picture = Probe::Picture(editor);
		REQUIRE(picture.Width > 0);
		if (const char *folder = std::getenv("MONO_RENDER_PREVIEW_DIR")) {
			std::vector<std::byte> png;
			std::string failure;
			REQUIRE(
				engine::imagecodec::EncodePng(picture.Width, picture.Height, picture.Pixels, png, failure)
			);
			std::ofstream(std::filesystem::path(folder) / shot, std::ios::binary)
				.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
		}
		size_t count = 0;
		for (size_t at = 0; at + 3 < picture.Pixels.size(); at += 4)
			count += std::to_integer<int>(picture.Pixels[at]) > 120 &&
					 std::to_integer<int>(picture.Pixels[at + 1]) < 60;
		return count;
	};
	const size_t solid = red(world.Solid, "dissolve-solid.png");
	const size_t eaten = red(world.Eaten, "dissolve-eaten.png");
	INFO(Probe::Error(editor) << " solid " << solid << " eaten " << eaten);
	REQUIRE(Probe::Error(editor).empty());
	CHECK(eaten > 0);
	CHECK(eaten < solid * 9 / 10);
	// Two materials, one shader.
	CHECK(Probe::Panel(editor).Instances.size() == 2);
	CHECK(Probe::Panel(editor).Permutations.Used.size() == 1);
	Probe::SaveGraphPanel(editor, "material-graph-canvas");

	// Baked and named on the graph. Content is memory-only until somebody
	// publishes, which writes the store.
	std::string status;
	const bool baked = Probe::Bake(editor, status);
	INFO(status);
	REQUIRE(baked);
	CHECK(status == "baked 1 of 1 shaders into Dissolve.ashader, in memory only");
	const std::filesystem::path stored = engine::assets::DefaultLocalPaths().Baked / "Dissolve.ashader";
	CHECK_FALSE(std::filesystem::exists(stored));
	engine::core::Name named;
	Probe::Enter(editor, [&](engine::ecs::Store &store) {
		if (const auto *row = store.Get<engine::scene::BakedShader>(world.Graph)) named = row->Asset;
	});
	CHECK(named == engine::core::Name("Dissolve.ashader"));
	CHECK_FALSE(Probe::Publish(editor, "", status));
	CHECK_FALSE(Probe::Publish(editor, std::string(64, '7'), status));
	CHECK(status == "signing key does not match the configured content publisher");
	CHECK_FALSE(std::filesystem::exists(stored));
	const bool published = Probe::Publish(editor, seed, status);
	INFO(status);
	CHECK(published);
	CHECK(status.starts_with("1 asset(s) in 1 bundle(s)"));
	REQUIRE(std::filesystem::exists(stored));
	const auto goodBake = std::filesystem::file_size(stored);
	CHECK(goodBake > 0);

	// An edit that does not compile marks its line and the picture stays.
	Probe::Select(editor, world.Eaten);
	(void)Probe::PanelsFrame(editor);
	Probe::Enter(editor, [&](engine::ecs::Store &store) {
		REQUIRE(engine::scene::SetShaderSource(store, world.Graph, document + "node bad = add uv normal\n"));
	});
	CHECK(red(world.Eaten, "dissolve-eaten-after-a-bad-edit.png") == eaten);
	CHECK(Probe::Error(editor).starts_with("6: "));
	REQUIRE(Probe::Panel(editor).Faults.size() == 1);
	CHECK(Probe::Panel(editor).Faults.front().Line == 6);
	Probe::SaveGraphPanel(editor, "material-graph-canvas-fault");
	// The message is on the node itself.
	const auto *marked = Probe::Panel(editor).View->StatusOf("node:bad");
	REQUIRE(marked != nullptr);
	CHECK(marked->Status == engine::ang::NodeStatus::Failed);
	CHECK(marked->Note == Probe::Panel(editor).Faults.front().Message);
	CHECK_FALSE(Probe::Publish(editor, seed, status));
	CHECK(status.starts_with("not baked: "));
	CHECK(std::filesystem::file_size(stored) == goodBake);
}

TEST_CASE("a graph's noise runs on across its cells and around a ball", "[studio][material][gpu][.]") {
	using Probe = studio::MaterialPreviewProbe;
	struct Case {
		const char *Noise;
		const char *Shot;
		bool Flat;
	};
	// The ball's `uv` starts again in the middle of the picture, so there only `position` can pass.
	for (const Case &one :
		 {Case{"noise uv 8", "graph-noise.png", true},
		  Case{"noise position 5", "graph-noise-position.png", false}}) {
		studio::Editor editor;
		REQUIRE(Probe::Initialise(editor));
		const std::string document =
			"node n = " + std::string(one.Noise) +
			"\noutput Albedo = vec3 0 0 0\noutput Roughness = 1\noutput Emissive = vec3 n n n\n";
		Probe::SelectGraph(editor, document.c_str());
		if (one.Flat) Probe::Flat(editor);
		int drawn = 0;
		for (int frame = 0; frame < 60 && drawn < 2; ++frame)
			drawn += Probe::Frame(editor) ? 1 : 0;
		INFO(one.Noise << ' ' << Probe::Error(editor));
		REQUIRE(drawn == 2);
		const auto picture = Probe::Picture(editor);
		REQUIRE(picture.Width > 0);
		if (const char *folder = std::getenv("MONO_RENDER_PREVIEW_DIR")) {
			std::vector<std::byte> png;
			std::string failure;
			REQUIRE(
				engine::imagecodec::EncodePng(picture.Width, picture.Height, picture.Pixels, png, failure)
			);
			std::ofstream(std::filesystem::path(folder) / one.Shot, std::ios::binary)
				.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
		}
		const auto at = [&](uint32_t x, uint32_t y) {
			return std::to_integer<int>(picture.Pixels[(size_t(y) * picture.Width + x) * 4]);
		};
		// Inside the shape, which fills the middle of the picture. A cell is over twenty pixels wide.
		int steepest = 0, lowest = 255, highest = 0;
		for (uint32_t y = picture.Height * 3 / 8; y < picture.Height * 5 / 8; ++y)
			for (uint32_t x = picture.Width * 3 / 8; x < picture.Width * 5 / 8; ++x) {
				steepest = std::max(
					{steepest, std::abs(at(x, y) - at(x + 1, y)), std::abs(at(x, y) - at(x, y + 1))}
				);
				lowest = std::min(lowest, at(x, y));
				highest = std::max(highest, at(x, y));
			}
		INFO("steepest step " << steepest << ", from " << lowest << " to " << highest);
		CHECK(highest - lowest > 80);
		CHECK(steepest < 30);
	}
}

TEST_CASE(
	"the material preview waits for a graph's shader without holding a frame", "[studio][material][gpu][.]"
) {
	using Probe = studio::MaterialPreviewProbe;
	studio::Editor editor;
	REQUIRE(Probe::Initialise(editor));
	Probe::GoOn(editor);
	const engine::ecs::Entity first = Probe::SelectGraph(
		editor, "node n = noise position 5\noutput Albedo = vec3 n 0 0\noutput Emissive = vec3 1 0 0\n"
	);
	// Frames until the picture is new. The first call that asks never has the shader yet.
	const auto drawn = [&] {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
		while (std::chrono::steady_clock::now() < deadline) {
			if (Probe::Frame(editor)) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		return false;
	};
	CHECK_FALSE(Probe::Frame(editor));
	CHECK_FALSE(Probe::Panel(editor).PreviewReady);
	CHECK(Probe::Error(editor).empty());
	REQUIRE(drawn());
	const auto red = [&] {
		const auto picture = Probe::Picture(editor);
		const size_t middle = (size_t(picture.Height) / 2 * picture.Width + picture.Width / 2) * 4;
		return std::to_integer<int>(picture.Pixels[middle]) -
			   std::to_integer<int>(picture.Pixels[middle + 2]);
	};
	CHECK(red() > 50);

	// An edit leaves the last one that made sense there until the new one is made.
	Probe::Edit(editor, first, "output Albedo = vec3 0 0 1\noutput Emissive = vec3 0 0 1\n");
	(void)Probe::Frame(editor);
	CHECK(Probe::Panel(editor).PreviewReady);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
	while (red() > -50 && std::chrono::steady_clock::now() < deadline)
		REQUIRE(drawn());
	CHECK(red() < -50);
	Probe::Edit(editor, first, "node a = add uv normal\n");
	(void)Probe::Frame(editor);
	CHECK(Probe::Error(editor).starts_with("1: "));
	CHECK(Probe::Panel(editor).PreviewReady);

	// Another graph of that name does not start out with this one's shader.
	Probe::SelectGraph(editor, "output Albedo = vec3 0 1 0\n");
	(void)Probe::Frame(editor);
	CHECK_FALSE(Probe::Panel(editor).PreviewReady);
	CHECK(Probe::Error(editor).empty());
	REQUIRE(drawn());
}
