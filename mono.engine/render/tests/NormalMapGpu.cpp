// A normal map leans a surface by what its texels say, however much of them a pixel covers.

#include "StageFixture.hpp"

#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("engine.render.normalmapgpu")
TEST_DEPENDS("engine.render.passes")

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_CASE("a normal map leans a surface as far close by as far off", "[render][gpu][.]") {
	Stage stage(320, 240);
	// Every texel leans half a right angle along u.
	assets::TextureData leans;
	leans.Width = leans.Height = 1;
	leans.Format = assets::TextureFormat::RGBA8_LINEAR;
	leans.Pixels = {std::byte{218}, std::byte{128}, std::byte{218}, std::byte{255}};
	const core::Name leaning("normals.leaning");
	REQUIRE(stage.Fixture.Render.AddTexture(leaning, leans));
	stage.View.Lighting.Direct = {0.5f, 0.5f, 0.5f};
	stage.Use(Raster());
	stage.Add({0, 0, -5}, glm::quat(1, 0, 0, 0), {4, 4}, core::Color3{1, 1, 1});

	const auto light = [&](core::Vector3 sun, bool mapped) {
		stage.View.Lighting.Direction = sun.Unit();
		stage.Rows.front().NormalMap = mapped ? leaning : core::Name{};
		return stage.Capture("image-export").At(160, 120).g;
	};
	// The sun stands half a right angle to the side: straight on to the leaning surface or along it.
	for (const float away : {0.3f, 1.0f, 4.0f, 16.0f, 60.0f}) {
		INFO(away << " m");
		stage.Rows.front().Frame.Position.Z = -away;
		const float flat = light({-1, 0, -1}, false);
		REQUIRE(flat > 0.05f);
		CHECK(light({-1, 0, -1}, true) / flat > 1.3f);
		CHECK(light({1, 0, -1}, true) / flat < 0.1f);
	}
}
