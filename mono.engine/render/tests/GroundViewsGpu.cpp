// Ground made by `engine/ground` in every way a frame can show it: straight, in a mirror, through a
// doorway and a round mouth, without perspective, and as traced light finds it.

#include "GroundFixture.hpp"
#include "StageFixture.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <cmath>
#include <string>

TEST_SUITE_ID("engine.render.groundviews")
TEST_DEPENDS("engine.render.raytrace.realtime")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t GROUND_WIDTH = 240, GROUND_HEIGHT = 160;

	// A part of a picture, in pixels.
	struct Part {
		uint32_t Left, Top, Right, Bottom;
	};

	struct Look {
		glm::vec3 Mean{0.0f};
		// How far its pixels are from that, as the root of the mean square.
		float Spread = 0;
	};

	Look LookOf(const HdrImage &image, const Part &part) {
		Look look;
		double squares = 0;
		const float count = float(part.Right - part.Left) * float(part.Bottom - part.Top);
		for (uint32_t y = part.Top; y < part.Bottom; ++y)
			for (uint32_t x = part.Left; x < part.Right; ++x)
				look.Mean += image.At(x, y) / count;
		for (uint32_t y = part.Top; y < part.Bottom; ++y)
			for (uint32_t x = part.Left; x < part.Right; ++x) {
				const glm::vec3 apart = image.At(x, y) - look.Mean;
				squares += glm::dot(apart, apart);
			}
		look.Spread = float(std::sqrt(squares / double(count)));
		return look;
	}

	float ErrorIn(const HdrImage &image, const HdrImage &truth, const Part &part) {
		return DisplayError(image, truth, [&part](uint32_t x, uint32_t y) {
			return x >= part.Left && x < part.Right && y >= part.Top && y < part.Bottom;
		});
	}

	struct GroundStage : Stage {
		ShaderCompiler Compiler;

		GroundStage() : Stage(GROUND_WIDTH, GROUND_HEIGHT) {
			AddGroundMaps(Fixture.Render);
			AddGroundShader(Fixture.Render, Compiler, "ground");
			View.Lighting.RenderFeatures.Disable |= scene::FeatureBit(scene::RenderFeature::AmbientOcclusion);
		}
		// Level ground, half of each material unless `share` says otherwise.
		scene::DrawInstance &Ground(glm::vec3 at, glm::vec2 size, float share = 0.5f) {
			scene::DrawInstance &row = Add(at, UPWARDS, size, {1, 1, 1});
			WearGround(row);
			row.Shader = core::Name("ground");
			row.MaterialParameters[size_t(GroundInput::Share)] = share;
			row.MaterialParameters[size_t(GroundInput::Lit)] = 1;
			return row;
		}
		HdrImage Picture(int frames = 4) {
			for (int frame = 0; frame < frames; ++frame)
				Draw();
			return Capture("image-export");
		}
	};
}

TEST_CASE("ground looks the same in every kind of view", "[render][gpu][material][ground][.]") {
	GroundStage stage;
	stage.Use(Raster());
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.5f, 0.5f, 0.5f};
	stage.View.Lighting.Direct = {0.6f, 0.6f, 0.6f};
	stage.View.Lighting.Direction = core::Vector3{0.5f, -0.7f, 0.3f}.Unit();
	stage.Ground({0, 0, 0}, {60, 60});
	stage.Ground({200, 0, 0}, {60, 60});
	// The lower half of the picture, as far out as the pattern is still wide enough to compare.
	const Part near{20, 102, 220, 126};

	SECTION("without perspective") {
		// Straight down on level ground, the two projections are one.
		stage.View.CameraFrame = core::CFrame({0, 4, 0}, UPWARDS);
		const HdrImage truth = stage.Picture();
		truth.Save("ground-perspective");
		stage.View.Camera.Projection = scene::CameraProjection::Orthographic;
		stage.View.Camera.OrthographicSize = 8;
		const HdrImage seen = stage.Picture();
		seen.Save("ground-orthographic");
		const Part all{0, 0, GROUND_WIDTH, GROUND_HEIGHT};
		CHECK(LookOf(truth, all).Spread > 0.1f);
		CHECK(ErrorIn(seen, truth, all) < 0.01f);
	}
	SECTION("in a mirror") {
		// What stands where the glass shows the camera, looking back at it.
		stage.View.CameraFrame = core::CFrame({0, 2, -6}, glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0)));
		HdrImage truth = stage.Picture();
		for (uint32_t y = 0; y < truth.Height; ++y)
			std::reverse(
				truth.Pixels.begin() + ptrdiff_t(y * truth.Width),
				truth.Pixels.begin() + ptrdiff_t((y + 1) * truth.Width)
			);
		truth.Save("ground-mirror-truth");
		stage.View.CameraFrame = core::CFrame({0, 2, 0});
		scene::SurfacePane pane;
		pane.Centre = {0, 2, -3};
		pane.Normal = {0, 0, 1};
		pane.First = {5, 0, 0};
		pane.Second = {0, 2, 0};
		const auto eye = scene::ReflectCamera(pane, stage.View.CameraFrame, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.Width = 640;
		surface.Height = 256;
		stage.View.Surfaces = {&surface, 1};
		scene::DrawInstance &mirror = stage.Add({0, 2, -3}, glm::quat(1, 0, 0, 0), {10, 4}, {1, 1, 1});
		mirror.Surface = 0;
		mirror.CastShadow = false;
		const HdrImage seen = stage.Picture();
		seen.Save("ground-mirror");
		// Down to the foot of the glass, below which is the floor in front of it.
		const Part low{20, 112, 220, 130};
		const Look right = LookOf(truth, low), shown = LookOf(seen, low);
		const float error = ErrorIn(seen, truth, low);
		INFO("error " << error << ", spread " << shown.Spread << " for " << right.Spread);
		CHECK(right.Spread > 0.05f);
		// The glass is a picture read a second time, so it is a little softer.
		CHECK(error < 0.15f * right.Spread);
	}
	SECTION("through a doorway and a round mouth") {
		stage.View.CameraFrame = core::CFrame({200, 2, 3});
		const HdrImage truth = stage.Picture();
		truth.Save("ground-doorway-truth");
		stage.View.CameraFrame = core::CFrame({0, 2, 3});
		scene::WormholeState pair;
		pair.FrameA = core::CFrame{core::Vector3{0, 2, 0}};
		pair.FrameB = core::CFrame{core::Vector3{200, 2, 0}};
		pair.EntityA = 71;
		pair.EntityB = 72;
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3, 1.9f, 0.01f};
		pair.Depth = pair.Softness = 0.01f;
		stage.View.Lighting.WormholeCount = 1;
		stage.View.Lighting.Wormholes[0] = pair;
		const HdrImage seen = stage.Picture();
		seen.Save("ground-doorway");
		const Part door{50, 102, 190, 124};
		const float error = ErrorIn(seen, truth, door);
		INFO("doorway error " << error << ", spread " << LookOf(truth, door).Spread);
		CHECK(LookOf(truth, door).Spread > 0.05f);
		CHECK(error < 0.05f);

		pair.Shape = scene::WormholeShape::Sphere;
		pair.Size = {1.7f, 1.7f, 1.7f};
		pair.Depth = 0.3f;
		pair.Softness = 0.1f;
		stage.View.Lighting.Wormholes[0] = pair;
		const HdrImage round = stage.Picture();
		round.Save("ground-mouth");
		// The mouth bends what it shows, so only what it is made of can be compared.
		const Part mouth{105, 90, 135, 110};
		const Look right = LookOf(truth, near), shown = LookOf(round, mouth);
		INFO(
			"mouth " << shown.Mean.r << "," << shown.Mean.g << "," << shown.Mean.b << " spread "
					 << shown.Spread << " for " << right.Mean.r << "," << right.Mean.g << "," << right.Mean.b
					 << " spread " << right.Spread
		);
		CHECK(glm::distance(shown.Mean, right.Mean) < 0.3f * glm::length(right.Mean));
		CHECK(shown.Spread > 0.3f * right.Spread);
	}
}
// Rays hit triangles and read the material a row names. They cannot run a shader, so what an authored
// surface sends on has to come from somewhere else.
TEST_CASE("traced light takes on the colour of the ground", "[render][gpu][raytrace][ground][.]") {
	GroundStage stage;
	// The sun reaches the ground and not the wall behind it, so the wall shows what the ground sends up.
	stage.View.Lighting.Direct = {3, 3, 3};
	stage.View.Lighting.Direction = core::Vector3{0.1f, -0.9f, 0.3f}.Unit();
	const float quarter = std::numbers::pi_v<float> / 2;
	stage.Ground({0, -2, -4}, {16, 14}, 1.0f);
	stage.Add({0, 1, -9}, glm::quat(1, 0, 0, 0), {16, 6}, {0.9f, 0.9f, 0.9f});
	scene::DrawInstance &mirror = stage.Add(
		{-4, 0, -6}, glm::angleAxis(quarter * 0.7f, glm::vec3(0, 1, 0)), {4, 4}, {0.95f, 0.95f, 0.95f}
	);
	mirror.RoughnessMap = core::Name("stage.black");
	mirror.MetalnessMap = core::Name("stage.white");
	mirror.SpecularFactor = 1.0f;
	const scene::DrawInstance ground = stage.Rows[0];
	const Part wall{130, 60, 230, 88}, all{0, 0, GROUND_WIDTH, GROUND_HEIGHT};

	// Ground of the blue material alone looks like a plain floor with that material's picture.
	scene::DrawInstance plain = ground;
	plain.Shader = {};
	plain.Texture = core::Name("ground.blue");
	plain.MaterialTexture0 = plain.MaterialTexture1 = {};
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		stage.Use(Preset(name));
		stage.Rows[0] = plain;
		const HdrImage truth = stage.Picture(80);
		truth.Save(std::string("ground-traced-truth-") + name);
		stage.Rows[0] = ground;
		const HdrImage seen = stage.Picture(80);
		seen.Save(std::string("ground-traced-") + name);
		const glm::vec3 right = LookOf(truth, wall).Mean, shown = LookOf(seen, wall).Mean;
		UNSCOPED_INFO(
			name << ": the wall is " << shown.r << "," << shown.g << "," << shown.b << " for " << right.r
				 << "," << right.g << "," << right.b << ", picture off by " << ErrorIn(seen, truth, all)
		);
		CHECK(right.b > 0.05f);
		CHECK(right.b > 5.0f * right.r);
		CHECK(glm::distance(shown, right) < 0.1f * glm::length(right));
		CHECK(ErrorIn(seen, truth, all) < 0.03f);
	}
}
