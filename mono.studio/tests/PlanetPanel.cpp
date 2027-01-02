// The Planet panel: the globe, the work on it in the background, and a bake that lands on its
// planet through an editor without a window. Every way a bake can end is tried, and none may leave
// a file or a change behind but the one that lands.

#include "PlanetPanel.hpp"

#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.planet_panel")
TEST_DEPENDS("engine.scene.planetbake")
TEST_DEPENDS("engine.scene.planetmap")
TEST_DEPENDS("studio.commands")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::PlanetGround;
using engine::scene::PlanetMap;
using engine::scene::TerrainPlanet;
using studio::GlobeLayer;
using studio::PlanetPanel;
using studio::PlanetWork;

namespace studio {
	struct PlanetPanelProbe {
		static void Open(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.ShowPlanet = true;
		}
		static void Select(Editor &editor, engine::world::WorldId world, std::vector<Entity> entities) {
			editor.SelectionWorld = world;
			editor.Selection = std::move(entities);
		}
		static void Draw(Editor &editor) {
			editor.DrawPlanetPanel();
		}
		static void Pump(Editor &editor) {
			editor.PumpPlanets();
		}
		static PlanetPanel &Panel(Editor &editor) {
			return editor.State->Planets;
		}
		static CommandLog &Log(Editor &editor) {
			return *editor.Commands;
		}
	};
}
using studio::PlanetPanelProbe;

namespace {
	// Half of the bakes here are stopped in the middle, which needs somebody else to run them.
	struct Workers {
		Workers() {
			engine::parallel::Jobs::Start(4);
		}
		~Workers() {
			engine::parallel::Jobs::Stop();
		}
	};

	struct OwnFolder {
		std::filesystem::path Path;
		explicit OwnFolder(const char *name) : Path(std::filesystem::temp_directory_path() / name) {
			std::filesystem::remove_all(Path);
		}
		~OwnFolder() {
			std::error_code ignored;
			std::filesystem::remove_all(Path, ignored);
		}
		// Every file below it, by name.
		std::set<std::string> Files() const {
			std::set<std::string> names;
			std::error_code none;
			for (const auto &entry : std::filesystem::recursive_directory_iterator(Path, none))
				if (entry.is_regular_file()) names.insert(entry.path().filename().string());
			return names;
		}
	};

	TerrainPlanet Small() {
		TerrainPlanet planet;
		planet.Radius = 60'000.0f;
		planet.Position = {0.0f, -60'000.0f, 0.0f};
		planet.Seed = 3, planet.Plates = 9, planet.Age = 30.0f, planet.LandShare = 0.4f;
		return planet;
	}

	// Goes on until `done`, or for two minutes at most.
	bool Until(const std::function<bool()> &done) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(2);
		while (!done()) {
			if (std::chrono::steady_clock::now() > end) return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	}
	bool Finish(PlanetWork &work) {
		return Until([&] { return work.Poll(); });
	}

	// An editor with one world, one planet in it, and the panel open on it.
	struct Desk {
		studio::Editor Editor;
		engine::world::WorldId World;
		Entity Planet;

		explicit Desk(const std::filesystem::path &folder, const TerrainPlanet &planet = Small()) {
			Editor.Universe = std::make_unique<engine::world::Universe>();
			engine::scene::RegisterSceneClasses();
			World = Editor.Universe->Create({.Name = Name("studio.planet-panel")});
			PlanetPanelProbe::Open(Editor, World);
			Panel().Folder = folder;
			Panel().Side = 64;
			Panel().Work.Samples = 2'000;
			Editor.Universe->Enter(World, [&](Store &store) {
				engine::scene::InstallServices(store);
				Planet = store.CreateInstance(engine::ecs::Classes::Find(Name("TerrainPlanet")), "Au relia!");
				(void)store.SetParent(Planet, engine::scene::TerrainInstanceOf(store));
				*store.GetMutable<TerrainPlanet>(Planet) = planet;
			});
		}
		PlanetPanel &Panel() {
			return PlanetPanelProbe::Panel(Editor);
		}
		studio::CommandLog &Log() {
			return PlanetPanelProbe::Log(Editor);
		}
		TerrainPlanet Row() {
			TerrainPlanet row;
			Editor.Universe->Enter(World, [&](Store &store) { row = *store.Get<TerrainPlanet>(Planet); });
			return row;
		}
		std::shared_ptr<const PlanetMap> Map(Name name) {
			std::shared_ptr<const PlanetMap> map;
			Editor.Universe->Enter(World, [&](Store &store) {
				map = engine::scene::PlanetMapOf(store, name);
			});
			return map;
		}
		void Frame() {
			PlanetPanelProbe::Pump(Editor);
			panelpicture::Frame([&] { PlanetPanelProbe::Draw(Editor); });
		}
		// Frames until nothing runs and nothing waits.
		bool Settle() {
			return Until([&] {
				Frame();
				return !Panel().Work.Running() && !Panel().Looks.Running() && Panel().Waiting == nullptr;
			});
		}
		void Picture(const char *name) {
			const PlanetPanel &panel = Panel();
			panelpicture::SavePanelPicture(
				name,
				{ImTextureID(reinterpret_cast<uintptr_t>(panel.PictureHandle)),
				 int(panel.PixelSide),
				 int(panel.PixelSide),
				 reinterpret_cast<const unsigned char *>(panel.Pixels.data())}
			);
		}
	};
}

TEST_CASE("a globe shows the map it is made of, from every side", "[studio][planets]") {
	const Workers workers;
	const TerrainPlanet planet = Small();
	engine::scene::PlanetBakeOptions options;
	options.Side = 64, options.Samples = 2'000, options.KeepLayers = true;
	engine::scene::PlanetBakeReport report;
	const auto map = engine::scene::BakePlanet(planet, options, &report);
	REQUIRE(map != nullptr);
	const auto ground = PlanetGround::Make(planet, map);
	const auto globe = studio::MakeGlobe(*ground, report.Layers);
	REQUIRE(globe != nullptr);
	CHECK(globe->Side == 64);
	CHECK(globe->LandShare == Approx(report.LandShare).margin(0.05));
	CHECK(globe->HasPlates);
	float shares = 0.0f;
	for (const float share : globe->BiomeShares)
		shares += share;
	CHECK(shares == Approx(1.0f).margin(1e-4));
	// A square of the globe is the cell of the map that lies there.
	size_t wrong = 0;
	for (size_t cell = 0; cell < map->Cells().size(); ++cell) {
		const auto &square = globe->At(map->WayOf(uint32_t(cell)));
		wrong += square.Plate != report.Layers.Plate[cell] || square.Flow != map->Cells()[cell].Flow;
	}
	CHECK(wrong == 0);

	constexpr uint32_t SIDE = 96;
	const auto draw = [&](const studio::GlobeView &view, GlobeLayer layer, bool fine = false) {
		std::vector<std::byte> pixels(size_t(SIDE) * SIDE * 4);
		studio::DrawGlobe(*globe, view, layer, SIDE, fine, pixels);
		return pixels;
	};
	std::set<std::vector<std::byte>> pictures;
	for (const GlobeLayer layer : studio::GLOBE_LAYERS)
		pictures.insert(draw({}, layer));
	pictures.insert(draw({3.14f, 0.0f, 1.0f}, GlobeLayer::Height));
	pictures.insert(draw({0.0f, 1.5f, 1.0f}, GlobeLayer::Height));
	pictures.insert(draw({0.0f, 0.0f, 4.0f}, GlobeLayer::Height));
	pictures.insert(draw({}, GlobeLayer::Height, true));
	CHECK(pictures.size() == 9);
	// The ball fills the picture but for its corners, which are clear.
	const auto pixels = draw({}, GlobeLayer::Height);
	size_t solid = 0;
	for (size_t at = 3; at < pixels.size(); at += 4)
		solid += pixels[at] == std::byte{255};
	CHECK(double(solid) / (SIDE * SIDE) == Approx(0.74).margin(0.03));
	CHECK(pixels[3] == std::byte{0});

	// The place under the middle is the one the eye is over, and the pole is north.
	const studio::GlobeView view{0.7f, 0.4f, 1.0f};
	const auto under = studio::GlobePlaceAt(view, 0.5f, 0.5f);
	REQUIRE(under.has_value());
	CHECK((*under)[1] == Approx(std::sin(0.4)).margin(1e-6));
	CHECK(studio::DescribePlace(*globe, *under).starts_with("22.9 N 40.1 E"));
	CHECK_FALSE(studio::GlobePlaceAt(view, 0.01f, 0.01f).has_value());

	// A ball of noise has no map to tell its plates or its rivers, and a stopped look gives nothing.
	const auto noise = studio::MakeGlobe(*PlanetGround::Make(planet, nullptr), {}, 32);
	REQUIRE(noise != nullptr);
	CHECK_FALSE(noise->Shows(GlobeLayer::Plates));
	CHECK_FALSE(noise->Shows(GlobeLayer::Flow));
	CHECK(noise->Shows(GlobeLayer::Biomes));
	const std::atomic<bool> stop{true};
	CHECK(studio::MakeGlobe(*ground, {}, 64, &stop) == nullptr);
}

TEST_CASE("planet work ends in one way at a time and leaves nothing of a stop", "[studio][planets]") {
	const Workers workers;
	const OwnFolder folder("atomic-planet-work");
	CHECK(
		studio::PlanetContentName("Au relia!", 0x0123456789abcdefull) == "planets/au-relia-88888888.planet"
	);
	CHECK(studio::PlanetContentName("../..", 1) == "planets/planet-00000001.planet");

	PlanetWork work;
	work.Samples = 2'000;
	REQUIRE(work.Bake(Small(), 64, "One", folder.Path, 0));
	CHECK(work.Running());
	// One at a time.
	CHECK_FALSE(work.Preview(Small(), 64));
	CHECK_FALSE(work.Bake(Small(), 64, "Two", folder.Path));
	REQUIRE(Finish(work));
	CHECK(work.Failure().empty());
	CHECK(work.TakeGlobe() != nullptr);
	CHECK(folder.Files().size() == 1);
	std::string content;
	{
		const auto baked = work.TakeBaked();
		REQUIRE(baked != nullptr);
		CHECK(baked->Bytes == std::filesystem::file_size(baked->Partial));
		CHECK(baked->Report.Layers.Plate.empty());
		std::string error;
		REQUIRE(baked->Keep(error));
		content = baked->Content;
	}
	// Kept, it stays: whole, and what the planet was baked as.
	std::ifstream file(folder.Path / content, std::ios::binary);
	const std::string bytes((std::istreambuf_iterator<char>(file)), {});
	const auto read = PlanetMap::Read(std::as_bytes(std::span(bytes)));
	REQUIRE(read != nullptr);
	CHECK(read->About().Seed == 3);

	// Not kept, it goes.
	TerrainPlanet next = Small();
	next.Seed = 4;
	REQUIRE(work.Bake(next, 64, "One", folder.Path, 0));
	REQUIRE(Finish(work));
	CHECK(folder.Files().size() == 2);
	work.TakeBaked().reset();
	CHECK(folder.Files().size() == 1);

	// Stopped in the middle, by a person and by the end of the program.
	next.Age = 500.0f;
	for (const bool ends : {false, true}) {
		REQUIRE(work.Bake(next, 256, "One", folder.Path, 128));
		REQUIRE(Until([&] { return work.Fraction() > 0.0f; }));
		CHECK_FALSE(work.Stage().empty());
		if (ends) {
			work.End();
		} else {
			work.Cancel();
			REQUIRE(Finish(work));
			CHECK(work.Failure() == "stopped");
		}
		CHECK_FALSE(work.Running());
		CHECK(work.TakeBaked() == nullptr);
		CHECK(work.TakeGlobe() == nullptr);
		CHECK(folder.Files().size() == 1);
	}

	// Numbers that are none, and a side nobody could hold.
	TerrainPlanet junk;
	junk.Radius = std::numeric_limits<float>::quiet_NaN();
	junk.LandShare = std::numeric_limits<float>::infinity();
	junk.Age = -1.0e30f, junk.Plates = 4'000'000'000u, junk.Temperature = 1.0e30f;
	REQUIRE(work.Bake(junk, 1, "", folder.Path, 0));
	REQUIRE(Finish(work));
	CHECK(work.Failure().empty());
	const auto baked = work.TakeBaked();
	REQUIRE(baked != nullptr);
	CHECK(baked->Map->About().Side == 64);
	CHECK(baked->Numbers.Plates <= engine::scene::PLANET_PLATES[1]);

	// A folder that cannot be made.
	{ std::ofstream(folder.Path / "wall") << "a file"; }
	REQUIRE(work.Bake(Small(), 64, "One", folder.Path / "wall", 0));
	REQUIRE(Finish(work));
	CHECK(work.TakeBaked() == nullptr);
	CHECK(work.Failure().starts_with("could not write"));
}

TEST_CASE("a bake lands on its planet as one step, and only there", "[studio][planets]") {
	const Workers workers;
	const OwnFolder folder("atomic-planet-panel");
	panelpicture::Context context({900.0f, 620.0f});
	std::string content;
	{
		Desk desk(folder.Path);
		PlanetPanel &panel = desk.Panel();
		REQUIRE(desk.Settle());
		// Found without a selection, and looked at as it is.
		CHECK(panel.Planet == desk.Planet);
		REQUIRE(panel.Globe != nullptr);
		CHECK_FALSE(panel.Globe->HasPlates);
		CHECK(panel.Shown.starts_with("noise"));
		desk.Frame();
		desk.Frame();
		CHECK(panel.PixelsFine);
		desk.Picture("planet noise");

		// The numbers are the panel's until the bake is done, and the rest follows the planet.
		panel.Draft.Seed = 11, panel.Draft.Plates = 14;
		desk.Frame();
		CHECK(desk.Row().Seed == 3);
		desk.Editor.Universe->Enter(desk.World, [&](Store &store) {
			store.GetMutable<TerrainPlanet>(desk.Planet)->Temperature = 20.0f;
		});
		desk.Frame();
		CHECK(panel.Draft.Seed == 11);
		CHECK(panel.Draft.Temperature == 20.0f);

		// A preview says what it is of, whatever is asked for since, and is not made twice.
		REQUIRE(panel.AskPreview());
		panel.Draft.Seed = 12;
		REQUIRE(desk.Settle());
		CHECK(panel.Shown == "seed 11, as it would be");
		CHECK_FALSE(desk.Row().Map.IsValid());
		REQUIRE(panel.Tried.has_value());
		CHECK_FALSE(studio::SameBake(*panel.Tried, panel.Draft));
		panel.Draft.Seed = 11;
		CHECK(studio::SameBake(*panel.Tried, panel.Draft));

		REQUIRE(panel.AskBake());
		// Two at once, of the panel or of another planet.
		CHECK_FALSE(panel.AskBake());
		CHECK_FALSE(panel.AskPreview());
		REQUIRE(desk.Settle());
		INFO(panel.Status);
		REQUIRE(panel.Last.has_value());
		content = panel.Last->Content;
		CHECK(content.starts_with("planets/au-relia-"));
		CHECK(desk.Row().Map == Name(content));
		CHECK(desk.Row().Seed == 11);
		CHECK(desk.Row().Plates == 14);
		CHECK(desk.Map(Name(content)) != nullptr);
		CHECK(folder.Files() == std::set{std::filesystem::path(content).filename().string()});
		// The globe is of the bake and not of a second look, which would not know the plates.
		CHECK(panel.Globe->HasPlates);
		panel.PictureHandle = reinterpret_cast<void *>(uintptr_t(77));
		for (const GlobeLayer layer : studio::GLOBE_LAYERS) {
			panel.Layer = layer;
			for (int frame = 0; frame < 3; ++frame)
				desk.Frame();
			CHECK(panel.Layer == layer);
			desk.Picture((std::string("planet ") + Describe(layer)).c_str());
		}

		// Dragging turns the globe, and it is painted finely again once it rests.
		const auto draw = [&] { PlanetPanelProbe::Draw(desk.Editor); };
		const float before = panel.Orbit;
		const ImVec2 at{600.0f, 300.0f};
		panelpicture::Frame(draw, at);
		panelpicture::Frame(draw, at);
		panelpicture::Frame(draw, at, true);
		panelpicture::Frame(draw, {at.x + 40.0f, at.y}, true);
		panelpicture::Frame(draw, {at.x + 40.0f, at.y}, true);
		CHECK(panel.Orbit == Approx(before - 0.4f).margin(0.02));
		panelpicture::Frame(draw, at);
		for (int frame = 0; frame < 3; ++frame)
			panelpicture::Frame(draw);
		CHECK(panel.PixelsFine);

		// One step back and one forth.
		REQUIRE(desk.Log().Undo());
		CHECK_FALSE(desk.Row().Map.IsValid());
		CHECK(desk.Row().Seed == 3);
		CHECK(desk.Row().Plates == 9);
		CHECK_FALSE(desk.Log().CanUndo());
		REQUIRE(desk.Log().Redo());
		CHECK(desk.Row().Map == Name(content));

		// The planet goes while its next map is baked.
		panel.Draft.Seed = 12;
		REQUIRE(panel.AskBake());
		desk.Editor.Universe->Enter(desk.World, [&](Store &store) { store.Destroy(desk.Planet); });
		REQUIRE(desk.Settle());
		CHECK(panel.Status == "not used: Au relia! is gone");
		CHECK(folder.Files().size() == 1);
		CHECK(panel.Planet == NULL_ENTITY);
	}
	{
		// Another day: the map comes from the disk, for the world that names it.
		TerrainPlanet named = Small();
		named.Map = Name(content);
		Desk desk(folder.Path, named);
		REQUIRE(Until([&] {
			PlanetPanelProbe::Pump(desk.Editor);
			return desk.Map(Name(content)) != nullptr;
		}));
		CHECK(desk.Map(Name(content))->About().Seed == 11);

		// The project closes in the middle of a bake.
		PlanetPanel &panel = desk.Panel();
		REQUIRE(desk.Settle());
		panel.Draft.Seed = 13;
		REQUIRE(panel.AskBake());
		panel.Forget({});
		REQUIRE(desk.Settle());
		CHECK(desk.Row().Map == Name(content));
		CHECK_FALSE(desk.Log().CanUndo());

		// Its world is closed, and one bake is still under way when the editor goes.
		panel.Draft.Seed = 14;
		REQUIRE(panel.AskBake());
		desk.Editor.Universe->Destroy(desk.World);
		REQUIRE(Until([&] {
			PlanetPanelProbe::Pump(desk.Editor);
			return !panel.Work.Running();
		}));
		CHECK(panel.Status == "not used: its world is closed");
		REQUIRE(panel.Work.Bake(Small(), 64, "Last", folder.Path, 0));
	}
	CHECK(folder.Files() == std::set{std::filesystem::path(content).filename().string()});
}

TEST_CASE("a map's name leads to a file of the store and nowhere else", "[studio][planets]") {
	using studio::LocalPlanetMaps;
	const std::filesystem::path baked = "store/baked";
	CHECK(LocalPlanetMaps::PathOf(baked, "planets/a.planet") == baked / "planets/a.planet");
	for (const char *const name :
		 {"../a.planet",
		  "planets/../../a.planet",
		  "/etc/a.planet",
		  "demoassets/Planet/planet/a.planet",
		  "planets/a.png",
		  ""})
		CHECK(LocalPlanetMaps::PathOf(baked, name).empty());

	// What no world names is let go when it is much, the oldest first.
	LocalPlanetMaps maps;
	const size_t each = LocalPlanetMaps::SPARE_BYTES / 2;
	for (const char *const name : {"one", "two", "three", "four"})
		maps.Keep(Name(name), each);
	maps.Named[0] = {Name("one")};
	CHECK(maps.TakeSpare() == std::vector{Name("two")});
	CHECK(maps.TakeSpare().empty());
	CHECK(maps.Asked.contains(Name("one")));
	CHECK_FALSE(maps.Asked.contains(Name("two")));
}
