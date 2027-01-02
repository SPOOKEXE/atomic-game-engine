// `SyncSurfaceWetness` on a real device: a splash on a part's SurfaceWetness
// steps its state image and reads back into the instance, both in a view
// scoped to the world (the client's) and in one whose content is shared
// (Studio's), where the state is still found under the world's name. What a
// splash, a wipe and an ageing fluid look like on a part with no layers. And,
// with no device, when an entry sleeps and what a readback's cells come to.

#include "../RenderFixture.hpp"
#include "../StageFixture.hpp"
#include "RendererState.hpp"
#include "weather/RainGpu.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/render/weather/SurfaceWetness.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <array>

TEST_SUITE_ID("engine.render.surfacewetness")
TEST_DEPENDS("engine.scene.surfacewetness")

namespace {
	using namespace engine;
	using namespace engine::render;

	constexpr uint32_t WIDTH = 64, HEIGHT = 48;
	const core::Name PLATE("wetness-plate");

	// A unit square facing +Z, its UVs covering the whole state image.
	assets::MeshData Plate() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}

	// Cells of an image of side `side` whose texels all hold `film`.
	std::vector<WetnessCell> FilledCells(uint32_t side, float film) {
		constexpr uint32_t CELLS = scene::WETNESS_READING_SIDE;
		std::vector<WetnessCell> cells(size_t(CELLS) * CELLS);
		for (uint32_t row = 0; row < CELLS; ++row)
			for (uint32_t column = 0; column < CELLS; ++column) {
				const uint32_t texels =
					(WetnessCellStart(column + 1, side, CELLS) - WetnessCellStart(column, side, CELLS)) *
					(WetnessCellStart(row + 1, side, CELLS) - WetnessCellStart(row, side, CELLS));
				cells[size_t(row) * CELLS + column] = {film * float(texels), 0.0f, 0.0f, float(texels), film};
			}
		return cells;
	}
}

TEST_CASE("a surface sleeps while it is dry, and only then", "[render][rain]") {
	constexpr uint64_t MESH = 7;
	WetnessEntry entry;
	// A new image is not cleared yet.
	CHECK_FALSE(WetnessSleeps(entry, 0.0f, MESH));
	NoteWetnessStep(entry, 0.0f, MESH, 0);
	CHECK(entry.Unread);
	CHECK(WetnessSleeps(entry, 0.0f, MESH));
	CHECK_FALSE(WetnessSleeps(entry, 0.1f, MESH));
	CHECK_FALSE(WetnessSleeps(entry, 0.0f, MESH + 1));

	// Drops a script set are drawn first.
	entry.Layers = 3;
	entry.DropsRevision = 2;
	CHECK_FALSE(WetnessSleeps(entry, 0.0f, MESH));
	entry.Uploaded = 2;
	CHECK(WetnessSleeps(entry, 0.0f, MESH));

	// A wipe does nothing to a dry surface, a splash wakes it.
	entry.Pending.push_back({.Point = {}, .Radius = 1.0f, .Kind = scene::WetnessStrokeKind::Wipe});
	CHECK(WetnessSleeps(entry, 0.0f, MESH));
	entry.Pending.push_back({.Point = {}, .Radius = 1.0f, .Amount = 0.5f});
	CHECK_FALSE(WetnessSleeps(entry, 0.0f, MESH));
	NoteWetnessStep(entry, 0.0f, MESH, 2);
	CHECK(entry.Pending.empty());
	CHECK_FALSE(entry.Dry);

	// It dries: a readback from before the splash does not count, nor one that
	// still finds water, nor any while it rains.
	NoteWetnessCells(entry, 0.0f, FilledCells(64, 0.0f));
	CHECK_FALSE(entry.Reset);
	entry.Watered = false;
	NoteWetnessCells(entry, 0.0f, FilledCells(64, 0.5f));
	CHECK_FALSE(entry.Reset);
	NoteWetnessCells(entry, 1.0f, FilledCells(64, 0.0f));
	CHECK_FALSE(entry.Reset);
	NoteWetnessCells(entry, 0.0f, FilledCells(64, WETNESS_DRY * 0.5f));
	CHECK(entry.Reset);
	// One more step clears what is left.
	CHECK_FALSE(WetnessSleeps(entry, 0.0f, MESH));
	NoteWetnessStep(entry, 0.0f, MESH, 0);
	CHECK(WetnessSleeps(entry, 0.0f, MESH));

	// Rain in the very step that clears it leaves it wet.
	entry.Reset = true;
	NoteWetnessStep(entry, 1.0f, MESH, 0);
	CHECK_FALSE(entry.Dry);
}

TEST_CASE("a wetness readback's cells become means and covered shares", "[render][rain]") {
	constexpr uint32_t CELLS = scene::WETNESS_READING_SIDE;
	// A side no multiple of the cells: each texel is in the one its index rounds down to.
	for (const uint32_t side : {64u, 100u, 256u, 511u})
		for (uint32_t texel = 0; texel < side; ++texel) {
			const uint32_t cell = texel * CELLS / side;
			REQUIRE(WetnessCellStart(cell, side, CELLS) <= texel);
			REQUIRE(texel < WetnessCellStart(cell + 1, side, CELLS));
		}
	std::vector<WetnessCell> cells = FilledCells(100, 0.25f);
	scene::SurfaceWetnessReading reading = WetnessReadingOf(cells, 100, 100, 1);
	CHECK(reading.Columns == CELLS);
	REQUIRE(reading.Cells.size() == size_t(CELLS) * CELLS);
	CHECK(reading.MeanFilm == 0.25f);
	CHECK(reading.Cells.back() == std::array{0.25f, 0.0f, 0.0f, 1.0f});
	// A cell the mesh does not reach says nothing, and one reached in part how much.
	cells = FilledCells(64, 0.5f);
	cells[0] = {};
	cells[1] = {1.0f, 0.0f, 0.0f, 1.0f, 1.0f};
	reading = WetnessReadingOf(cells, 64, 64, 1);
	CHECK(reading.Cells[0] == std::array{0.0f, 0.0f, 0.0f, 0.0f});
	CHECK(reading.Cells[1] == std::array{1.0f, 0.0f, 0.0f, 0.25f});
	CHECK(WetnessReadingOf(std::span(cells).first(8), 64, 64, 1).Cells.empty());
}

TEST_CASE(
	"a splashed SurfaceWetness reads back wet in a world-scoped view and a shared-content one",
	"[render][gpu][rain][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	scene::RegisterSceneClasses();

	// Studio's view first, then the client's; each its own world, so neither
	// can find the state the other wetted.
	const std::array<std::pair<core::Name, core::Name>, 2> worlds{
		{{core::Name("wetness-studio"), core::Name{}},
		 {core::Name("wetness-client"), core::Name("wetness-client")}}
	};
	for (const auto &[world, contentOwner] : worlds) {
		INFO("world " << world.Text() << ", content owner '" << contentOwner.Text() << "'");
		REQUIRE(fixture.Render.AddMesh(PLATE, Plate(), contentOwner));
		ecs::Store store{"wetness-readback"};
		const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Plate");
		const ecs::Entity wetness = store.CreateInstance(scene::SurfaceWetnessClass(), "Wetness");
		REQUIRE(store.SetParent(wetness, part));
		store.GetMutable<scene::SurfaceWetness>(wetness)->Resolution = scene::MIN_WETNESS_RESOLUTION;
		REQUIRE(scene::AddWetnessStroke(store, wetness, {.Point = {0, 0, -3}, .Radius = 0.3f, .Amount = 1}));

		std::array<scene::DrawInstance, 1> rows;
		rows[0].Source = part.Id;
		rows[0].Mesh = PLATE;
		rows[0].Frame.Position = {0.0f, 0.0f, -3.0f};
		rows[0].HalfExtent = {0.5f, 0.5f, 0.01f};
		SceneTarget target{WIDTH, HEIGHT};
		View view;
		view.World = 91;
		view.WorldName = world;
		view.ContentOwner = contentOwner;
		view.Target = &target;
		view.Instances = rows;
		view.Camera.FieldOfViewRadians = 1.0f;

		// The host's order each frame: sync, then draw. A reading lands a few
		// frames after the readback that follows the splash's step.
		const scene::SurfaceWetnessReading *reading = nullptr;
		OverlayImage overlay;
		for (int frame = 0; frame < 300; ++frame) {
			REQUIRE(SyncSurfaceWetness(fixture.Render, store, world) == 1);
			reading = store.Get<scene::SurfaceWetnessReading>(wetness);
			REQUIRE(reading != nullptr);
			if (reading->Readings > 0 && reading->MeanFilm > 0.0f) break;
			fixture.Render.SetAnimationTime(frame / 60.0);
			REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
			SDL_Delay(1);
		}
		CHECK(reading->Readings > 0);
		// The splash reaches about a quarter of the plate, a film of 1 at its centre.
		CHECK(reading->MeanFilm > 0.01f);
		CHECK(SurfaceWetnessUsageOf(fixture.Render).States >= 1);
	}

	// Wiped dry, it is read until it is known to be, and then never again.
	const core::Name world("wetness-dry");
	REQUIRE(fixture.Render.AddMesh(PLATE, Plate(), world));
	ecs::Store store{"wetness-dry"};
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Plate");
	const ecs::Entity wetness = store.CreateInstance(scene::SurfaceWetnessClass(), "Wetness");
	REQUIRE(store.SetParent(wetness, part));
	store.GetMutable<scene::SurfaceWetness>(wetness)->Resolution = scene::MIN_WETNESS_RESOLUTION;
	REQUIRE(scene::AddWetnessStroke(store, wetness, {.Point = {0, 0, -3}, .Radius = 0.3f, .Amount = 1}));
	REQUIRE(
		scene::AddWetnessStroke(
			store, wetness, {.Point = {0, 0, -3}, .Radius = 9.0f, .Kind = scene::WetnessStrokeKind::Wipe}
		)
	);
	std::array<scene::DrawInstance, 1> rows;
	rows[0].Source = part.Id;
	rows[0].Mesh = PLATE;
	rows[0].Frame.Position = {0.0f, 0.0f, -3.0f};
	rows[0].HalfExtent = {0.5f, 0.5f, 0.01f};
	SceneTarget target{WIDTH, HEIGHT};
	View view;
	view.World = 92;
	view.WorldName = world;
	view.ContentOwner = world;
	view.Target = &target;
	view.Instances = rows;
	view.Camera.FieldOfViewRadians = 1.0f;
	OverlayImage overlay;
	const RainResources *rain = nullptr;
	const auto frames = [&](int count, int from) {
		for (int frame = from; frame < from + count; ++frame) {
			REQUIRE(SyncSurfaceWetness(fixture.Render, store, world) == 1);
			fixture.Render.SetAnimationTime(10.0 + frame / 30.0);
			REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
			SDL_Delay(1);
		}
		rain = RendererAccess::State(fixture.Render)->Rain.get();
	};
	frames(120, 0);
	REQUIRE(rain != nullptr);
	const WetnessEntry *const entry = rain->Find(world, part.Id);
	REQUIRE(entry != nullptr);
	CHECK(entry->Dry);
	CHECK_FALSE(entry->Unread);
	const uint64_t readings = store.Get<scene::SurfaceWetnessReading>(wetness)->Readings;
	CHECK(readings >= 1);
	frames(60, 120);
	CHECK(store.Get<scene::SurfaceWetnessReading>(wetness)->Readings == readings);
	CHECK(store.Get<scene::SurfaceWetnessReading>(wetness)->MeanFilm == 0.0f);
}

TEST_CASE("a splashed part shines until it is wiped and oil on it dulls with age", "[render][gpu][rain][.]") {
	scene::RegisterSceneClasses();
	test::Stage stage(160, 120);
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(test::Raster());
	// The sun stands behind the eye, which a smooth wall mirrors in the middle of the picture.
	stage.View.Lighting.Direction = core::Vector3{0.0f, -0.05f, -1.0f}.Unit();
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	const glm::vec3 at{0, 0, -3};

	ecs::Store store("wet-parts");
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Wall");
	const ecs::Entity wetness = store.CreateInstance(scene::SurfaceWetnessClass(), "Wetness");
	REQUIRE(store.SetParent(wetness, part));
	(void)scene::SyncMaterials(store);
	const core::Name shader = store.Get<scene::SurfaceAppearance>(part)->Shader;
	REQUIRE(shader.IsValid());
	ShaderLibrary library;
	REQUIRE(library.Refresh(store) > 0);
	REQUIRE(stage.Fixture.Render.PrepareShaders(library, std::span(&shader, 1), {}, {}));

	scene::DrawInstance &wall = stage.Add(at, {1, 0, 0, 0}, {4, 4}, core::Color3{0.5f, 0.4f, 0.3f});
	wall.Source = part.Id;
	wall.Shader = shader;
	wall.SpecularFactor = 1.0f;

	int frame = 0;
	// Lets `seconds` go by. A step of the state is a quarter of one at the most.
	const auto pass = [&](float seconds) {
		for (float gone = 0.0f; gone < seconds; gone += 0.2f) {
			REQUIRE(SyncSurfaceWetness(stage.Fixture.Render, store, stage.View.WorldName) == 1);
			stage.Fixture.Render.SetAnimationTime(++frame * 0.2);
			stage.Draw();
		}
	};
	struct Look {
		// The mirrored sun, and the wall far from it.
		float Sun = 0.0f, Wall = 0.0f;
	};
	const auto look = [&](const char *name) {
		const test::HdrImage image = stage.Capture("image-export");
		image.Save(std::string("wetness-") + name);
		Look seen;
		float count = 0.0f;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				seen.Sun = std::max(seen.Sun, image.At(x, y).r);
				if (x > 44 && x < 56 && y > 24 && y < 40) seen.Wall += image.At(x, y).r, ++count;
			}
		seen.Wall /= count;
		return seen;
	};
	const auto stroke = [&](scene::WetnessStrokeKind kind) {
		REQUIRE(
			scene::AddWetnessStroke(
				store, wetness, {.Point = {at.x, at.y, at.z}, .Radius = 9.0f, .Amount = 1.0f, .Kind = kind}
			)
		);
		pass(0.6f);
	};

	pass(0.6f);
	const Look dry = look("dry");
	stroke(scene::WetnessStrokeKind::Splash);
	const Look splashed = look("splashed");
	INFO("sun " << dry.Sun << " dry, " << splashed.Sun << " wet");
	INFO("wall " << dry.Wall << " dry, " << splashed.Wall << " wet");
	REQUIRE(dry.Wall > 0.02f);
	CHECK(splashed.Sun > 2.0f * dry.Sun);
	CHECK(splashed.Wall < 0.8f * dry.Wall);

	stroke(scene::WetnessStrokeKind::Wipe);
	const Look wiped = look("wiped");
	INFO("sun " << wiped.Sun << " wiped, wall " << wiped.Wall);
	CHECK(wiped.Sun < 1.05f * dry.Sun);
	CHECK(wiped.Wall > 0.95f * dry.Wall);

	{
		auto *const oil = store.GetMutable<scene::SurfaceWetness>(wetness);
		oil->DryTime = oil->SoakTime = 3600.0f;
		oil->Porosity = 0.0f;
		oil->Color = {0.6f, 0.5f, 0.35f};
		oil->AgedColor = {0.12f, 0.1f, 0.08f};
		oil->AgedGloss = 0.2f;
		oil->AgeTime = 8.0f;
	}
	stroke(scene::WetnessStrokeKind::Splash);
	const Look fresh = look("oil-fresh");
	pass(9.0f);
	const Look aged = look("oil-aged");
	INFO("sun " << fresh.Sun << " in fresh oil, " << aged.Sun << " in old");
	INFO("wall " << fresh.Wall << " under fresh oil, " << aged.Wall << " under old");
	CHECK(fresh.Sun > 2.0f * dry.Sun);
	CHECK(fresh.Wall < 0.8f * dry.Wall);
	CHECK(aged.Sun < 0.5f * fresh.Sun);
	CHECK(aged.Wall < 0.6f * fresh.Wall);
}
