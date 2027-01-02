// The sun beyond a doorway and a round mouth whose far side the camera's near map does not
// reach, in the middle map of the sun and past it. No wide map has texels for a post.

#include "../PictureScenes.hpp"
#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.farsidesun")

namespace {
	// Where the far side is, and three places of the near one. From the last the camera's
	// own near map holds the far side too.
	constexpr float BEYOND = 3000.0f, PAST = 0.0f, MIDDLE = BEYOND - 250.0f, BESIDE = BEYOND - 55.0f;

	enum class Shade : uint8_t { Posts, Plants, Ground };

	scene::DrawInstance Block(uint64_t source, core::Vector3 at, core::Vector3 half, core::Color3 tint) {
		scene::DrawInstance row;
		row.Source = source;
		row.Texture = core::Name("stage.white");
		row.Frame.Position = at;
		row.HalfExtent = half;
		row.Tint = tint;
		row.SpecularFactor = 0.0f;
		return row;
	}
}

// The picture through a mouth does not depend on how far apart the two sides are, so the
// one whose sides lie close together is what the others have to look like.
TEST_CASE(
	"what a far doorway or mouth shows has the shadows it has near by", "[render][shadow][wormhole][gpu]"
) {
	test::Stage stage(320, 180);
	stage.Use(test::Raster());
	stage.View.Camera.FarPlane = 6000.0f;
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	stage.View.Lighting.Direction = core::Vector3{-0.5f, -0.6f, -0.45f}.Unit();
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.2f, 0.22f, 0.26f};
	stage.View.Lighting.WormholeCount = 1;

	const core::Name tree("far-side.tree");
	const test::FoliageShape shape = test::FoliageTreeShape(9);
	REQUIRE(stage.Fixture.Render.AddMesh(tree, shape.Mesh));
	scene::RegisterSceneClasses();
	ecs::Store store("far-side");
	scene::InstallServices(store);
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = tree;
		look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
		look.ImpostorDistance = -1.0f;
	}
	std::vector<scene::FoliageInstance> plants;
	for (const float x : {-2.4f, 0.2f, 2.6f})
		plants.push_back(
			scene::MakeFoliageInstance(
				core::CFrame{core::Vector3{BEYOND + x, 0.0f, -4.5f}}, 0.4f, {0.4f, 0.6f, 0.3f}
			)
		);
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;

	// Smooth ground: a wall beside what the mouths show, so that only its shadow is seen.
	// Its finest level reaches as far as the camera is from it in the middle place.
	auto &smooth = *store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(store));
	smooth.Smooth = true;
	smooth.Detail = 14.0f;
	REQUIRE(
		scene::EditTerrain(
			store,
			{.Shape = scene::TerrainBrushShape::Box,
			 .Centre = {BEYOND + 8.0, 4.0, -4.0},
			 .Extent = {2.0f, 5.0f, 6.0f}}
		)
	);
	std::optional<TerrainView> ground;
	CollectTerrain(store, ground);
	REQUIRE(ground);

	uint64_t maps = 0;
	// The view through the mouth with its near side at `x`, with what casts a shadow beyond
	// it or without the shadow.
	const auto look = [&](float x, scene::WormholeShape mouth, Shade shade, bool cast, bool away = false) {
		const core::Vector2 half =
			mouth == scene::WormholeShape::Box ? core::Vector2{3.0f, 1.9f} : core::Vector2{1.7f, 1.7f};
		stage.View.Lighting.Wormholes[0] =
			test::PassageScene(mouth, {x, 2.0f, 0.0f}, {BEYOND, 2.0f, 0.0f}, half);
		const core::Vector3 eye{x, 2.4f, 5.0f};
		stage.View.CameraFrame =
			core::CFrame::LookAt(eye, eye + core::Vector3{0.0f, -0.6f, away ? 5.0f : -5.0f});
		stage.Rows.clear();
		// All of them, so the world is as wide wherever the near side is.
		for (const float place : {PAST, MIDDLE, BESIDE, BEYOND})
			stage.Rows.push_back(
				Block(stage.Rows.size() + 1, {place, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}, {0.55f, 0.55f, 0.5f})
			);
		for (int post = 0; post < 7 && shade == Shade::Posts; ++post)
			stage.Rows.push_back(Block(
				stage.Rows.size() + 1,
				{BEYOND + 1.1f * float(post - 3), 1.0f, -3.0f - 0.6f * float(post % 3)},
				{0.1f, 1.0f, 0.1f},
				{0.7f, 0.3f, 0.2f}
			));
		for (scene::DrawInstance &row : stage.Rows)
			row.CastShadow = cast;
		store.GetMutable<scene::FoliageSpecies>(species)->CastShadow = cast;
		CollectFoliage(store, fields);
		stage.View.Foliage = {};
		if (shade == Shade::Plants) stage.View.Foliage = fields;
		stage.View.Terrain = shade == Shade::Ground && cast ? &*ground : nullptr;

		// The ground is meshed by tasks, and a cube is drawn at least every fourth frame.
		RenderCounterReader work(stage.Fixture.Render);
		const auto settled = [&] {
			const auto &held = RendererAccess::State(stage.Fixture.Render)->Terrain;
			return stage.View.Terrain == nullptr || (held != nullptr && held->Counts().Settled);
		};
		for (int still = 0, frame = 0; still < 5; ++frame) {
			REQUIRE(frame < 3000);
			stage.Draw();
			if (settled())
				++still;
			else
				SDL_Delay(2);
		}
		test::HdrImage taken = stage.Capture("image-export");
		maps = work[RenderCounter::WormholeSunMaps];
		return taken;
	};
	for (const scene::WormholeShape mouth : {scene::WormholeShape::Box, scene::WormholeShape::Sphere})
		for (const Shade shade : {Shade::Posts, Shade::Plants, Shade::Ground}) {
			// Well inside the opening. At the rim of a ball one ray in a pixel meets the edge of the
			// ground or the sky by less than a float has three kilometres off.
			const uint32_t side = mouth == scene::WormholeShape::Box ? 35 : 20;
			const auto through = [side](uint32_t x, uint32_t y) {
				return x > 160 - side && x < 160 + side && y > 65 && y < 125;
			};
			const std::string what =
				std::string(mouth == scene::WormholeShape::Box ? "doorway " : "mouth ") +
				(shade == Shade::Posts ? "posts" : (shade == Shade::Plants ? "plants" : "ground"));
			INFO(what);
			const test::HdrImage wanted = look(BESIDE, mouth, shade, true);
			CHECK(maps == 0);
			const test::HdrImage bare = look(BESIDE, mouth, shade, false);
			wanted.Save(what + " wanted");
			bare.Save(what + " bare");
			const float shadows = test::DisplayError(bare, wanted, through);
			// Posts and plants are small in a round mouth.
			CHECK(shadows > (mouth == scene::WormholeShape::Box ? 0.03f : 0.005f));
			for (const float place : {MIDDLE, PAST}) {
				// Ground three kilometres off is drawn in a coarser shape.
				if (shade == Shade::Ground && place == PAST) continue;
				INFO("the far side is " << BEYOND - place << " m away");
				const test::HdrImage seen = look(place, mouth, shade, true);
				CHECK(maps > 0);
				seen.Save(what + (place == PAST ? " past" : " middle"));
				const float apart = test::DisplayError(seen, wanted, through);
				INFO("differs by " << apart << ", all its shadows are " << shadows);
				CHECK(apart < shadows * 0.25f);
			}
		}
	// Nothing on the screen shows the far side, so nobody pays for its map.
	(void)look(PAST, scene::WormholeShape::Box, Shade::Posts, true, true);
	CHECK(maps == 0);
}
