// `SyncSurfaceWetness` on a real device: a splash on a part's SurfaceWetness
// steps its state image and reads back into the instance, both in a view
// scoped to the world (the client's) and in one whose content is shared
// (Studio's), where the state is still found under the world's name.

#include "../RenderFixture.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/weather/SurfaceWetness.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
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
}
