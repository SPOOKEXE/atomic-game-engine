// What the World Streaming panel says is streamed in: the numbers read from a
// world, and the panel drawn over a play with a server and a client.

#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <vector>

TEST_SUITE_ID("studio.streaming_panel")
TEST_DEPENDS("engine.scene.worldstreaming")
TEST_DEPENDS("studio.playlink")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Transform;

namespace studio {
	struct StreamingPanelProbe {
		static void Open(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.ShowWorldStreaming = true;
		}
		// Joins one client to `world`.
		static void Play(Editor &editor, engine::world::WorldId world) {
			auto &run = editor.Runs.emplace_back();
			run.World = world;
			run.Mode = RunMode::Play;
			run.Links.push_back(std::make_unique<PlayLink>());
			std::string error;
			REQUIRE(run.Links.back()->Start(*editor.Universe, world, 60.0, error, "client 1"));
		}
		static void Simulate(Editor &editor, float frameSeconds) {
			editor.Simulate(frameSeconds);
		}
		static void Draw(Editor &editor) {
			editor.DrawWorldStreaming();
		}
		static StreamingPanel &Panel(Editor &editor) {
			return editor.State->Streaming;
		}
	};
}

using studio::StreamingPanelProbe;

namespace {
	struct StreamingJobs {
		StreamingJobs() {
			engine::parallel::Jobs::Start(1);
		}
		~StreamingJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	template <class T> void Set(Store &store, Entity instance, const char *property, const T &value) {
		REQUIRE(store.SetProperty(instance, Name(property), &value, sizeof(T)));
	}
}

TEST_CASE("a world tells what it has streamed in", "[studio][streaming]") {
	StreamingJobs jobs;
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	engine::vegetation::RegisterVegetationClasses();
	Store store("studio.world-activity");
	const Entity workspace = engine::scene::InstallServices(store);

	// Nothing is cut, grown or raised here, and each of them says so.
	const studio::WorldActivity empty = studio::ReadWorldActivity(store);
	CHECK_FALSE(empty.Partitioned);
	CHECK(empty.Cells == 0);
	CHECK_FALSE(empty.Ground);
	CHECK(empty.PlantLayers == 0);

	const Entity service = engine::scene::WorldStreamingServiceOf(store);
	Set(store, service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
	Set(store, service, "StreamingRange", 15.0f);
	Set(store, service, "LeaveRange", 25.0f);
	Set(store, service, "NearRange", 5.0f);
	Set(store, service, "SimulationRange", 10.0f);
	Set(store, service, "Enabled", true);
	const auto part = [&](const char *name, const Vector3 &at) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), name);
		REQUIRE(store.SetParent(made, workspace));
		Set(store, made, "Position", at);
		return made;
	};
	part("House", {5.0f, 5.0f, 5.0f});
	part("Shed", {6.0f, 5.0f, 5.0f});
	const Entity well = part("Well", {45.0f, 5.0f, 5.0f});
	(void)engine::scene::DeclareCells(store);
	(void)engine::scene::AssignCells(store);

	studio::WorldActivity cells = studio::ReadWorldActivity(store);
	CHECK(cells.Partitioned);
	CHECK(cells.LoadRange == 15.0f);
	CHECK(cells.LeaveRange == 25.0f);
	CHECK(cells.SimulationRange == 10.0f);
	CHECK(cells.Cells == 2);
	CHECK(cells.CellsHere == 2);

	// A cell nothing of which is here stays declared.
	store.DestroyInstance(well);
	cells = studio::ReadWorldActivity(store);
	CHECK(cells.Cells == 2);
	CHECK(cells.CellsHere == 1);

	const Entity terrain = engine::scene::TerrainInstanceOf(store);
	REQUIRE(terrain != engine::ecs::NULL_ENTITY);
	store.GetMutable<engine::scene::SmoothTerrain>(terrain)->Smooth = true;
	store.GetMutable<engine::scene::SmoothTerrain>(terrain)->Horizon = 512.0f;

	// A layer that is off grows nothing and is not counted.
	engine::vegetation::VegetationLayer grown;
	grown.ViewDistance = 120.0f;
	grown.FarDistance = 700.0f;
	store.Set(store.Create(), grown);
	grown.Enabled = false;
	grown.FarDistance = 9000.0f;
	store.Set(store.Create(), grown);

	const studio::WorldActivity ground = studio::ReadWorldActivity(store);
	CHECK(ground.Ground);
	CHECK(ground.GroundRange == 512.0f);
	CHECK(ground.PlantLayers == 1);
	CHECK(ground.PlantRange == 700.0f);
}

TEST_CASE("the streaming panel shows the server and the client of a play", "[studio][streaming]") {
	StreamingJobs jobs;
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	engine::vegetation::RegisterVegetationClasses();
	panelpicture::Context context({900.0f, 640.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::world::Universe &universe = *editor.Universe;
	const auto world = universe.Create({.Name = Name("Meadow"), .TickRate = 60.0});
	Entity crate;
	universe.Enter(world, [&](Store &store) {
		store.Observe<Transform>();
		const Entity workspace = engine::scene::InstallServices(store);
		crate = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "Crate");
		REQUIRE(store.SetParent(crate, workspace));
	});
	StreamingPanelProbe::Open(editor, world);
	studio::StreamingPanel &panel = StreamingPanelProbe::Panel(editor);
	const auto draw = [&] { StreamingPanelProbe::Draw(editor); };

	// While nothing plays it is the open world, and a world without cells still has a column.
	panelpicture::Frame(draw);
	panelpicture::Frame(draw);
	REQUIRE(panel.Worlds.size() == 1);
	CHECK(panel.Worlds[0].Name == "Meadow");
	CHECK_FALSE(panel.Worlds[0].Client);
	CHECK(panelpicture::TableOf(2) != nullptr);

	// The crate moves every tick, so that there is always something to send. The editor
	// steps the play, because a link measures on the clock the editor moves on for it.
	StreamingPanelProbe::Play(editor, world);
	for (int tick = 0; tick < 90; tick++) {
		universe.Enter(world, [&](Store &store) {
			store.Set(crate, Transform{CFrame(Vector3{static_cast<float>(tick), 0.0f, 0.0f})});
		});
		StreamingPanelProbe::Simulate(editor, 1.0f / 60.0f);
	}

	// It is measured a few times a second, not every frame.
	panelpicture::Frame(draw);
	CHECK(panel.Worlds.size() == 1);
	panel.MeasuredAt = -1.0e9;
	panelpicture::Frame(draw);
	panelpicture::Frame(draw);
	REQUIRE(panel.Worlds.size() == 2);
	CHECK(panel.WorldsLeftOut == 0);
	CHECK_FALSE(panel.Worlds[0].Client);
	const studio::MeasuredWorld &client = panel.Worlds[1];
	CHECK(client.Client);
	CHECK(client.Entities > 0);
	CHECK(client.ServerEntities > 0);
	// The link is inside the process, and what it carries counts all the same.
	CHECK(client.DownPerSecond > 0.0);
	CHECK(client.UpPerSecond > 0.0);
	CHECK(panelpicture::TableOf(3) != nullptr);
	panelpicture::SavePanelPicture("streaming");
}
