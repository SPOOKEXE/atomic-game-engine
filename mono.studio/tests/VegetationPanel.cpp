// The Vegetation panel: its edits and their undo, its climate maps, and the panel
// itself drawn through a backend-free ImGui frame.

#include "EditorState.hpp"
#include "PanelPicture.hpp"
#include "TexturePicture.hpp"
#include "VegetationLayers.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.vegetation_panel")
TEST_DEPENDS("engine.vegetation.streaming")
TEST_DEPENDS("studio.commands")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::vegetation::SpeciesRecipe;
using engine::vegetation::VegetationLayer;

namespace studio {
	struct VegetationPanelProbe {
		static bool Initialise(Editor &editor) {
			Options options;
			options.Headless = true;
			options.StartViewports = 1;
			const bool ready = editor.Initialise(options);
			editor.ShowVegetation = true;
			return ready;
		}
		// As in a Studio with a person before it, whose frames do not wait for a shader.
		static void GoOn(Editor &editor) {
			editor.Settings.Headless = false;
		}
		static bool Slot(Editor &editor) {
			return editor.RenderVegetationPreviewSlot();
		}
		// The picture that is shown.
		static engine::assets::TextureData Picture(Editor &editor) {
			for (const engine::core::Name name : Panel(editor).Pictures)
				if (editor.Renderer.TextureHandle(name) == Panel(editor).PictureHandle)
					return texturepicture::Read(editor.Renderer, name);
			return {};
		}
		static void Open(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.ShowVegetation = true;
		}
		static void Hide(Editor &editor) {
			editor.ShowVegetation = false;
		}
		static void Draw(Editor &editor) {
			editor.DrawVegetation();
		}
		static VegetationPanel &Panel(Editor &editor) {
			return editor.State->Vegetation;
		}
		static CommandLog &Log(Editor &editor) {
			return *editor.Commands;
		}
	};
}

using studio::VegetationPanelProbe;

namespace {
	struct VegetationJobs {
		VegetationJobs() {
			engine::parallel::Jobs::Start(2);
		}
		~VegetationJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	engine::world::WorldId OpenGarden(engine::world::Universe &universe, const char *name) {
		engine::scene::RegisterSceneClasses();
		engine::vegetation::RegisterVegetationClasses();
		const auto world = universe.Create({.Name = Name(name)});
		universe.Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
		return world;
	}

	// Runs one recorded edit and answers whether it changed the world.
	template <class Body>
	bool Edit(
		engine::world::Universe &universe,
		engine::world::WorldId world,
		studio::CommandLog &commands,
		Body &&body
	) {
		const auto recording = commands.TryBeginRecording("vegetation");
		REQUIRE(recording.has_value());
		bool changed = false;
		universe.Enter(world, [&](Store &store) { changed = body(store); });
		REQUIRE(commands.FinishRecording(
			*recording, changed ? studio::FinishOperation::Commit : studio::FinishOperation::Cancel
		));
		return changed;
	}
}

TEST_CASE("layers, their species and recipes are edited and undone", "[studio][vegetation]") {
	VegetationJobs jobs;
	engine::world::Universe universe;
	const auto world = OpenGarden(universe, "studio.vegetation-edits");
	studio::CommandLog commands(universe);
	const auto read = [&](auto body) { universe.Enter(world, [&](Store &store) { body(store); }); };

	Entity layer;
	REQUIRE(Edit(universe, world, commands, [&](Store &store) {
		layer = studio::CreateVegetationLayer(store, world, commands, Name("Meadow"));
		return layer != NULL_ENTITY;
	}));
	read([&](Store &store) {
		const auto rows = studio::VegetationLayersOf(store);
		REQUIRE(rows.size() == 1);
		CHECK(rows[0].Entity == layer);
		CHECK(rows[0].Layer.Mask == Name("Meadow"));
	});

	// Exactly these, and back to the biome when the list is the biome's own.
	const auto species = [&](const std::vector<std::string> &names) {
		return Edit(universe, world, commands, [&](Store &store) {
			return studio::SetLayerSpecies(store, world, layer, commands, names);
		});
	};
	std::vector<std::string> ofBiome;
	read([&](Store &store) { ofBiome = studio::SpeciesNamesOf(store, *store.Get<VegetationLayer>(layer)); });
	REQUIRE(ofBiome.size() > 2);
	REQUIRE(species({"Oak", "Moss"}));
	read([&](Store &store) {
		CHECK(studio::SpeciesNamesOf(store, *store.Get<VegetationLayer>(layer)).size() == 2);
	});
	REQUIRE(species(ofBiome));
	read([&](Store &store) { CHECK(store.Get<VegetationLayer>(layer)->Species.empty()); });
	REQUIRE(commands.Undo());
	read([&](Store &store) {
		CHECK(studio::SpeciesNamesOf(store, *store.Get<VegetationLayer>(layer)).size() == 2);
	});

	// The first edit stores a recipe, the second changes it, and undoing both
	// leaves the built-in species.
	SpeciesRecipe builtIn;
	read([&](Store &store) { REQUIRE(engine::vegetation::FindSpecies(store, "Oak", builtIn)); });
	const auto grow = [&](float height) {
		SpeciesRecipe recipe = builtIn;
		recipe.Height = height;
		return Edit(universe, world, commands, [&](Store &store) {
			return studio::EditSpecies(store, world, commands, recipe);
		});
	};
	const auto height = [&] {
		SpeciesRecipe recipe;
		read([&](Store &store) { REQUIRE(engine::vegetation::FindSpecies(store, "Oak", recipe)); });
		return recipe.Height;
	};
	REQUIRE(grow(7.0f));
	REQUIRE(grow(9.0f));
	CHECK_FALSE(grow(9.0f));
	CHECK(height() == 9.0f);
	REQUIRE(commands.Undo());
	CHECK(height() == 7.0f);
	REQUIRE(commands.Undo());
	CHECK(height() == builtIn.Height);
	REQUIRE(commands.Redo());
	CHECK(height() == 7.0f);
	REQUIRE(Edit(universe, world, commands, [&](Store &store) {
		return studio::ResetSpecies(store, world, commands, "Oak");
	}));
	CHECK(height() == builtIn.Height);
	REQUIRE(commands.Undo());
	CHECK(height() == 7.0f);
	read([&](Store &store) {
		CHECK(studio::FreeSpeciesName(store, "Oak") == "Oak 2");
		CHECK(studio::FreeSpeciesName(store, "Nettle") == "Nettle");
	});

	// Growing back what was cleared is one step, and undo clears it again.
	const auto cleared = [&] {
		size_t count = 0;
		read([&](Store &store) { count = studio::VegetationLayersOf(store).at(0).Cleared; });
		return count;
	};
	read([&](Store &store) {
		REQUIRE(engine::vegetation::ClearVegetation(store, layer, {1.0f, 2.0f, 3.0f}, 4.0f));
	});
	REQUIRE(cleared() == 1);
	REQUIRE(Edit(universe, world, commands, [&](Store &store) {
		return studio::RestoreCleared(store, world, layer, commands);
	}));
	CHECK(cleared() == 0);
	REQUIRE(commands.Undo());
	CHECK(cleared() == 1);
}

TEST_CASE("climate maps show the layer's own climate", "[studio][vegetation]") {
	constexpr uint32_t SIDE = 32;
	VegetationLayer layer;
	layer.TemperatureVariation = 8.0f;
	const engine::world::WorldPoint centre{100.0, 5.0, -40.0};
	const auto warmth = studio::DrawClimate(layer, studio::ClimateMap::Temperature, centre, 400.0f, SIDE);
	REQUIRE(warmth.Texture.Pixels.size() == size_t(SIDE) * SIDE * 4);
	CHECK(warmth.Low < warmth.High);
	CHECK(warmth.Low >= layer.Temperature - layer.TemperatureVariation - 1.0f);
	CHECK(warmth.High <= layer.Temperature + layer.TemperatureVariation + 1.0f);
	CHECK(
		warmth.Texture.Pixels ==
		studio::DrawClimate(layer, studio::ClimateMap::Temperature, centre, 400.0f, SIDE).Texture.Pixels
	);

	// Another seed is another map, and higher ground is colder by the lapse rate.
	VegetationLayer other = layer;
	other.Seed = 2;
	CHECK(
		warmth.Texture.Pixels !=
		studio::DrawClimate(other, studio::ClimateMap::Temperature, centre, 400.0f, SIDE).Texture.Pixels
	);
	const auto high =
		studio::DrawClimate(layer, studio::ClimateMap::Temperature, {100.0, 1005.0, -40.0}, 400.0f, SIDE);
	CHECK(high.Low < warmth.Low);

	// The ground is not one flat green.
	const auto ground = studio::DrawClimate(layer, studio::ClimateMap::GroundColour, centre, 400.0f, SIDE);
	int least = 255;
	int most = 0;
	for (size_t at = 0; at < ground.Texture.Pixels.size(); at += 4) {
		const int red = std::to_integer<int>(ground.Texture.Pixels[at]);
		least = std::min(least, red);
		most = std::max(most, red);
	}
	CHECK(most - least > 20);
}

TEST_CASE("the vegetation panel makes a layer and grows the shown species", "[studio][vegetation]") {
	VegetationJobs jobs;
	panelpicture::Context context({900.0f, 640.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const auto world = OpenGarden(*editor.Universe, "studio.vegetation-panel");
	VegetationPanelProbe::Open(editor, world);
	studio::VegetationPanel &panel = VegetationPanelProbe::Panel(editor);
	const auto draw = [&] { VegetationPanelProbe::Draw(editor); };
	const auto layers = [&] {
		std::vector<studio::VegetationLayerRow> rows;
		editor.Universe->Enter(world, [&](Store &store) { rows = studio::VegetationLayersOf(store); });
		return rows;
	};

	// A closed panel asks for nothing.
	VegetationPanelProbe::Hide(editor);
	panelpicture::Frame(draw);
	CHECK_FALSE(panel.Plant.Growing());
	CHECK(panel.Species.empty());
	VegetationPanelProbe::Open(editor, world);

	panel.Mask = "Meadow";
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	const ImGuiWindow *window = ImGui::FindWindowByName("Vegetation");
	REQUIRE(window != nullptr);
	const ImGuiStyle &style = ImGui::GetStyle();
	// The button after the mask field, in the panel's first row.
	const ImVec2 button{
		window->InnerRect.Min.x + style.WindowPadding.x + 150.0f + style.ItemSpacing.x + 12.0f,
		window->InnerRect.Min.y + style.WindowPadding.y + ImGui::GetFrameHeight() * 0.5f
	};
	panelpicture::Click(draw, button);
	REQUIRE(layers().size() == 1);
	CHECK(layers()[0].Layer.Mask == Name("Meadow"));
	CHECK(panel.Layer == layers()[0].Entity);

	// The shown species grows on a worker and arrives.
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
	while (panel.Plant.Growing() && std::chrono::steady_clock::now() < deadline) {
		panelpicture::Frame(draw);
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	REQUIRE_FALSE(panel.Plant.Growing());
	CHECK(panel.Plant.Mesh().IsValid());
	CHECK(panel.Plant.Triangles() > 0);
	CHECK(panel.PictureWanted);
	const uint64_t first = panel.Plant.Revision();

	// The same plant is not grown twice, and another individual is.
	panelpicture::Frame(draw);
	CHECK_FALSE(panel.Plant.Growing());
	panel.Seed = 7;
	panelpicture::Frame(draw);
	while (panel.Plant.Growing() && std::chrono::steady_clock::now() < deadline) {
		panelpicture::Frame(draw);
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	CHECK(panel.Plant.Revision() == first + 1);
	panel.ShowClimate = true;
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	CHECK(panel.ClimateLayer.has_value());
	panelpicture::SavePanelPicture("vegetation");

	REQUIRE(VegetationPanelProbe::Log(editor).Undo());
	panelpicture::Frame(draw);
	CHECK(layers().empty());
	CHECK(panel.Layer == NULL_ENTITY);

	// Closing the panel gives up a plant still growing.
	panel.Seed = 8;
	panelpicture::Frame(draw);
	panel.Plant.Stop();
	CHECK_FALSE(panel.Plant.Growing());
}

TEST_CASE(
	"the picture of a plant waits for its shader without holding a frame", "[studio][vegetation][gpu][.]"
) {
	VegetationJobs jobs;
	studio::Editor editor;
	REQUIRE(VegetationPanelProbe::Initialise(editor));
	VegetationPanelProbe::GoOn(editor);
	studio::VegetationPanel &panel = VegetationPanelProbe::Panel(editor);
	ImGui::GetIO().DisplaySize = {900.0f, 640.0f};
	const auto frame = [&] {
		ImGui::NewFrame();
		VegetationPanelProbe::Draw(editor);
		ImGui::Render();
	};
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
	while (!panel.PictureWanted && std::chrono::steady_clock::now() < deadline) {
		frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	REQUIRE(panel.PictureWanted);
	// The first call asks for the shader and goes on, and a later one draws.
	CHECK_FALSE(VegetationPanelProbe::Slot(editor));
	CHECK(panel.ShaderError.empty());
	CHECK(panel.ShaderWorld != nullptr);
	bool drawn = false;
	while (!drawn && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
		frame();
		drawn = VegetationPanelProbe::Slot(editor);
	}
	REQUIRE(drawn);
	CHECK(panel.ShaderWorld == nullptr);
	// A plant before one plain colour: some of the picture is not as its corner.
	const engine::assets::TextureData picture = VegetationPanelProbe::Picture(editor);
	REQUIRE(picture.Pixels.size() > 4);
	size_t plant = 0;
	for (size_t at = 0; at < picture.Pixels.size(); at += 4)
		plant += std::memcmp(&picture.Pixels[at], picture.Pixels.data(), 3) != 0;
	CHECK(plant > picture.Pixels.size() / 4 / 50);
}
