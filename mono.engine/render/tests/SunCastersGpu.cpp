// The sun's shadow over a world too large for one map: which things each map draws,
// and that leaving out what its texels cannot show does not show.

#include "RendererAccess.hpp"
#include "StageFixture.hpp"
#include "nodes/SunCasters.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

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
				add({x + 30.0f, 0.6f, z + 11.0f}, {0.6f, 0.6f, 0.6f}, {0.3f, 0.4f, 0.8f});
				++houses, ++posts;
			}
	}

	uint32_t RowsOf(const SlotPicks &picks) {
		REQUIRE(!picks.Before.empty());
		return picks.Before.back() - picks.Before.front();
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
		for (int frame = 0; frame < 3; ++frame)
			calls = stage.Draw().DrawCalls;
		return stage.Capture("image-export");
	};
	uint32_t wholeCalls = 0, calls = 0;
	const test::HdrImage whole = shoot(0.0f, wholeCalls);
	CHECK(RowsOf(casters->Far()) == 1 + houses + posts);
	const uint32_t around = RowsOf(casters->Near());
	CHECK(around > 1);
	CHECK(around < (houses + posts) / 4);
	const test::HdrImage picked = shoot(1.0f, calls);
	CHECK(RowsOf(casters->Far()) == 1 + houses);
	CHECK(RowsOf(casters->Near()) == around);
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
