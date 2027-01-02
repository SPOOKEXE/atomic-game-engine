// The sun's shadow over a world too large for one map: which things each map draws,
// and that leaving out what its texels cannot show does not show.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "StageFixture.hpp"
#include "foliage/FoliageShapes.hpp"
#include "nodes/SunCasters.hpp"

#include <engine/graph/Cull.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.suncasters")

namespace {
	constexpr float FIELD = 1200.0f;

	// Houses and posts by turns in a wide field, all of one mesh, so they stand mixed
	// in one run of the draw list.
	void BuildField(test::Stage &stage, uint32_t &houses, uint32_t &posts) {
		const auto add = [&](core::Vector3 at, core::Vector3 half, core::Color3 colour) {
			scene::DrawInstance row;
			row.Source = stage.Rows.size() + 1;
			row.Texture = core::Name("stage.white");
			row.Frame.Position = at;
			row.HalfExtent = half;
			row.Tint = colour;
			row.SpecularFactor = 0.0f;
			stage.Rows.push_back(row);
		};
		add({0.0f, -0.5f, 0.0f}, {FIELD, 0.5f, FIELD}, {0.55f, 0.6f, 0.5f});
		for (float z = -FIELD + 60.0f; z < FIELD - 40.0f; z += 60.0f)
			for (float x = -FIELD + 60.0f; x < FIELD - 40.0f; x += 60.0f) {
				add({x, 9.0f, z}, {7.0f, 9.0f, 7.0f}, {0.8f, 0.5f, 0.4f});
				add({x + 30.0f, 0.25f, z + 11.0f}, {0.25f, 0.25f, 0.25f}, {0.3f, 0.4f, 0.8f});
				++houses, ++posts;
			}
	}

	uint32_t RowsOf(const SlotPicks &picks) {
		REQUIRE(picks.End > 0);
		// The draws walk them forward.
		CHECK(std::ranges::is_sorted(picks.Slots));
		return uint32_t(picks.Slots.size());
	}
}

TEST_CASE("the sun's far map draws only what it can show", "[render][shadow][gpu]") {
	test::Stage stage(800, 450);
	stage.Use(test::Raster());
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 130.0f, 500.0f}, {0.0f, 0.0f, 60.0f});
	stage.View.Camera.FarPlane = 6000.0f;
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	stage.View.Lighting.Direction = core::Vector3{0.62f, -0.55f, -0.35f}.Unit();
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.2f, 0.22f, 0.26f};
	uint32_t houses = 0, posts = 0;
	BuildField(stage, houses, posts);

	stage.Draw();
	SunCasters *const casters = RendererAccess::State(stage.Fixture.Render)->SunPicks.get();
	REQUIRE(casters != nullptr);

	// Two shots of each, the second with everything of the frames before it settled.
	const auto shoot = [&](float texels, uint32_t &calls) {
		casters->FarTexels = texels;
		for (int frame = 0; frame < 3; ++frame) {
			// A kept map takes no draws, and these are to be counted.
			RendererAccess::State(stage.Fixture.Render)->ForgetSunMaps();
			calls = stage.Draw().DrawCalls;
		}
		return stage.Capture("image-export");
	};
	uint32_t wholeCalls = 0, calls = 0;
	const test::HdrImage whole = shoot(0.0f, wholeCalls);
	CHECK(RowsOf(casters->Picks(SunMap::Far)) == 1 + houses + posts);
	const uint32_t around = RowsOf(casters->Picks(SunMap::Near));
	CHECK(around > 1);
	CHECK(around < (houses + posts) / 4);
	const test::HdrImage picked = shoot(1.0f, calls);
	CHECK(RowsOf(casters->Picks(SunMap::Far)) == 1 + houses);
	CHECK(RowsOf(casters->Picks(SunMap::Near)) == around);
	// What is left out does not split a run into more draws.
	CHECK(calls <= wholeCalls);

	for (scene::DrawInstance &row : stage.Rows)
		row.CastShadow = false;
	const test::HdrImage bare = shoot(1.0f, calls);
	whole.Save("sun-far-whole");
	picked.Save("sun-far-picked");
	bare.Save("sun-far-bare");
	const float apart = test::DisplayError(picked, whole), shadows = test::DisplayError(bare, whole);
	INFO("left out " << apart << ", all shadows " << shadows);
	CHECK(shadows > 0.02f);
	CHECK(apart < shadows * 0.1f);
}

// The width comes from the map the frame drew and the texture it drew into, so a pick
// made for a map of another width fails here.
TEST_CASE("the sun's far map keeps what is just over one of its texels", "[render][shadow][gpu]") {
	test::Stage stage(320, 180);
	stage.Use(test::Raster());
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 130.0f, 500.0f}, {0.0f, 0.0f, 60.0f});
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	stage.View.Lighting.Direction = core::Vector3{0.62f, -0.55f, -0.35f}.Unit();
	uint32_t houses = 0, posts = 0;
	BuildField(stage, houses, posts);
	stage.Draw();
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	REQUIRE(state->SunPicks != nullptr);
	REQUIRE(state->Beams.SunCascade.x == 1.0f);
	// Its far map is as fine as a middle one would be, so there is none and no room for it.
	CHECK(state->Beams.SunCascade.z == 0.0f);
	CHECK(state->BeamMaps == 1);
	const uint32_t before = RowsOf(state->SunPicks->Picks(SunMap::Far));

	const glm::mat4 light = state->Beams.SunFar;
	// How much of the map, which is two wide, a cube with a half extent of one metre spans
	// on its wider axis.
	const auto span = [&](int row) {
		return 2.0f * (std::abs(light[0][row]) + std::abs(light[1][row]) + std::abs(light[2][row]));
	};
	const float texel = 2.0f / float(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION);
	const float half = texel / std::max(span(0), span(1));
	const auto rowsWith = [&](float texels) {
		scene::DrawInstance row = stage.Rows.back();
		row.Source = stage.Rows.size() + 1;
		row.Frame.Position = {15.0f, 10.0f, 15.0f};
		row.HalfExtent = core::Vector3{1.0f, 1.0f, 1.0f} * (half * texels);
		stage.Rows.push_back(row);
		stage.Draw();
		stage.Rows.pop_back();
		// The world is as wide as before, and so is its map.
		REQUIRE(state->Beams.SunFar == light);
		return RowsOf(state->SunPicks->Picks(SunMap::Far));
	};
	INFO("one texel is " << half * 2.0f << " m of a cube");
	CHECK(rowsWith(1.05f) == before + 1);
	CHECK(rowsWith(0.95f) == before);
}

// The near map goes with the eye, and what may be in it is looked for only once in some way.
TEST_CASE("the sun's near map holds what is round an eye that flies on", "[render][shadow][gpu]") {
	test::Stage stage(160, 90);
	stage.Use(test::Raster());
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 30.0f, 200.0f}, {0.0f, 0.0f, 60.0f});
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	stage.View.Lighting.Direction = core::Vector3{0.62f, -0.55f, -0.35f}.Unit();
	uint32_t houses = 0, posts = 0;
	BuildField(stage, houses, posts);
	stage.Draw();
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	REQUIRE(state->SunPicks != nullptr);

	// Asks every slot there is.
	const auto check = [&] {
		const SunCasters::Map &map = state->SunPicks->Of(SunMap::Near);
		const SlotPicks &picks = state->SunPicks->Picks(SunMap::Near);
		CHECK(RowsOf(picks) > 1);
		const graph::ShadowCasterTest test(map.Light, map.Texels, map.Least);
		size_t missing = 0, strangers = 0;
		for (uint32_t slot = 0; slot < picks.End; ++slot) {
			const auto &box = state->SlotBox[slot];
			const bool picked = std::ranges::binary_search(picks.Slots, slot);
			const bool casts = test.Casts(box.Frame, box.HalfExtent, box.Radius);
			const bool reaches = test.Reaches(graph::BoundsOf(stage.Rows[state->SceneOrder[slot]]));
			missing += casts && reaches && !picked;
			strangers += picked && !casts;
		}
		CHECK(missing == 0);
		CHECK(strangers == 0);
	};
	for (int frame = 0; frame < 3; ++frame)
		stage.Draw();
	const uint32_t before = state->SunPicks->Searches();
	constexpr uint32_t STEPS = 60;
	for (uint32_t step = 0; step < STEPS; ++step) {
		INFO("step " << step);
		stage.View.CameraFrame.Position = stage.View.CameraFrame.Position + core::Vector3{1.9f, 0.1f, -1.4f};
		stage.Draw();
		check();
	}
	const uint32_t searches = state->SunPicks->Searches() - before;
	CHECK(searches > 2);
	CHECK(searches < STEPS / 3);

	// One far off comes to the eye, which stands, and one that was there goes.
	core::Vector3 here = stage.View.CameraFrame.Position;
	here.Y = 1.0f;
	const auto near = [&] { return RowsOf(state->SunPicks->Picks(SunMap::Near)); };
	const uint32_t about = near();
	const core::Vector3 home = std::exchange(stage.Rows.back().Frame.Position, here);
	stage.Draw();
	check();
	CHECK(near() == about + 1);
	stage.Rows.back().Frame.Position = home;
	stage.Draw();
	check();
	CHECK(near() == about);
	// What moves in every frame is followed, and nothing else is looked at for it.
	const uint32_t followed = state->SunPicks->Searches();
	for (int step = 0; step < 8; ++step) {
		stage.Rows.back().Frame.Position = here + core::Vector3{0.3f * float(step), 0.0f, 0.0f};
		stage.Rows[size_t(step)].Frame.Position.Y += 0.25f;
		stage.Draw();
		check();
		CHECK(near() == about + 1);
	}
	stage.Rows.back().Frame.Position = home;
	stage.Draw();
	check();
	CHECK(near() == about);
	CHECK(state->SunPicks->Searches() == followed);
	// The sun turns, and what casts to here is something else.
	stage.View.Lighting.Direction = core::Vector3{-0.62f, -0.45f, 0.35f}.Unit();
	stage.Draw();
	check();
}

// Shapes a box or a ball would get wrong: a tree, a ring with a hole, a tower of bars.
TEST_CASE("a heavy thing far off casts a coarse copy of its own shape", "[render][shadow][gpu]") {
	test::Stage stage(960, 540);
	stage.Use(test::Raster());
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 170.0f, 420.0f}, {0.0f, 0.0f, 130.0f});
	stage.View.Camera.FieldOfViewRadians = 0.7f;
	stage.View.Camera.FarPlane = 6000.0f;
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	const core::Vector3 sun = core::Vector3{0.62f, -0.55f, -0.35f}.Unit();
	stage.View.Lighting.Direction = sun;
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.2f, 0.22f, 0.26f};
	const std::array shapes{
		std::pair{"sun.tree", test::FoliageTreeShape(9)},
		std::pair{"sun.ring", test::FoliageRingShape()},
		std::pair{"sun.tower", test::FoliageTowerShape()},
	};
	for (const auto &[name, shape] : shapes) {
		REQUIRE(shape.Mesh.Indices.size() / 3 >= CasterShapes::HEAVY);
		REQUIRE(stage.Fixture.Render.AddMesh(core::Name(name), shape.Mesh));
	}
	stage.Add({0, 0, 0}, test::UPWARDS, {2400, 2400}, {0.55f, 0.6f, 0.5f});
	uint32_t things = 0;
	for (float z = -400.0f; z < 260.0f; z += 34.0f)
		for (float x = -200.0f; x < 210.0f; x += 34.0f) {
			scene::DrawInstance row;
			const auto &[name, shape] = shapes[things++ % shapes.size()];
			row.Source = stage.Rows.size() + 1;
			row.Mesh = core::Name(name);
			row.Texture = core::Name("stage.white");
			// Some 13 texels from corner to corner, close to the most a copy stands for.
			row.HalfExtent = (shape.Mesh.Maximum - shape.Mesh.Minimum) *
							 (11.0f / (shape.Mesh.Maximum - shape.Mesh.Minimum).Magnitude());
			// Rings face the sun, which shines through the hole.
			row.Frame = core::CFrame::Angles(0.0f, std::atan2(sun.X, sun.Z), 0.0f);
			row.Frame.Position = {x, row.HalfExtent.Y, z};
			row.Tint = {0.7f, 0.6f, 0.4f};
			row.SpecularFactor = 0.0f;
			stage.Rows.push_back(row);
		}
	stage.Draw();
	SunCasters &casters = *RendererAccess::State(stage.Fixture.Render)->SunPicks;
	for (int frame = 0; frame < 2000 && (frame < 3 || casters.Shapes().Waiting() > 0); ++frame) {
		stage.Draw();
		SDL_Delay(1);
	}
	// A mesh that moves in every frame, as cloth does, casts itself until it has rested.
	{
		const uint64_t begun = casters.Shapes().Begun();
		const uint32_t coarse = casters.CoarseRows(SunMap::Far);
		std::vector<float> places;
		for (const assets::MeshVertex &vertex : shapes[0].second.Mesh.Vertices)
			places.insert(places.end(), std::begin(vertex.Position), std::end(vertex.Position));
		MeshVertexPatch patch;
		patch.Count = uint32_t(places.size() / 3);
		patch.Positions = places;
		const auto touch = [&] {
			REQUIRE(stage.Fixture.Render.PatchMesh(core::Name(shapes[0].first), patch));
			stage.Draw();
		};
		for (int frame = 0; frame < 8; ++frame) {
			touch();
			SDL_Delay(1);
		}
		CHECK(casters.Shapes().Begun() == begun);
		CHECK(casters.CoarseRows(SunMap::Far) < coarse);
		for (int frame = 0; frame < 2000 && casters.Shapes().Waiting() > 0; ++frame) {
			stage.Draw();
			SDL_Delay(1);
		}
		stage.Draw();
		CHECK(casters.Shapes().Begun() > begun);
		CHECK(casters.CoarseRows(SunMap::Far) == coarse);
	}
	const auto shoot = [&](const char *name) {
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		const test::HdrImage image = stage.Capture("image-export");
		image.Save(name);
		return image;
	};
	const test::HdrImage copies = shoot("sun-copies");
	// The trees and the rings at least. Bars no cheap copy is true to cast themselves.
	CHECK(casters.CoarseRows(SunMap::Far) >= things * 2 / 3);
	CHECK(casters.CoarseRows(SunMap::Far) + RowsOf(casters.Picks(SunMap::Far)) == 1 + things);
	casters.FarTexels = 0.0f;
	const test::HdrImage meshes = shoot("sun-copies-mesh");
	CHECK(casters.CoarseRows(SunMap::Far) == 0);
	CHECK(RowsOf(casters.Picks(SunMap::Far)) == 1 + things);
	for (scene::DrawInstance &row : stage.Rows)
		row.CastShadow = false;
	const test::HdrImage bare = shoot("sun-copies-none");

	const float apart = test::DisplayError(copies, meshes), shadows = test::DisplayError(bare, meshes);
	INFO("copies " << apart << ", all shadows " << shadows);
	CHECK(shadows > 0.02f);
	// Texels of a metre and a half fall differently on every shape, so this only says that
	// the shadows lie in the same places. How dark they are is the check below.
	CHECK(apart < shadows * 0.75f);
	// As dark on the whole, so none is a block or a wisp. A mesh casts only the faces
	// turned away from the sun, which leaves its own shadow some light a copy does not.
	const auto light = [](const test::HdrImage &image) {
		double sum = 0.0;
		for (const glm::vec4 &pixel : image.Pixels)
			sum += double(pixel.r) + double(pixel.g) + double(pixel.b);
		return sum / double(image.Pixels.size());
	};
	const double darkened = (light(bare) - light(copies)) / (light(bare) - light(meshes));
	INFO("the copies take " << darkened << " of the light the meshes do");
	CHECK(darkened > 0.8);
	CHECK(darkened < 1.4);
}
