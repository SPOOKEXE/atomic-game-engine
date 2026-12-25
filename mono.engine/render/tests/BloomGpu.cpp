// The `bloom` node: bright parts keep their light while it spreads, as one round spot
// that stays the same when what it belongs to moves.
//
// `bloom-threshold.glsl` is also C++ over GLM, so what a pixel gives is checked here
// with the file the device runs.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "StageFixture.hpp"
#include "nodes/BloomPlan.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <glm/common.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

TEST_SUITE_ID("engine.render.bloom")

namespace bloom_shader {
	using glm::max;
	using glm::vec3;
#include "../../resources/shaders/bloom-threshold.glsl"
}

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDE = 320, HIGH = 240;

	// Glowing squares on black, whose sides are given in pixels, seen by parallel rays so
	// a pixel is a pixel everywhere.
	struct GlowStage : Stage {
		explicit GlowStage(float radius) : Stage(WIDE, HIGH) {
			Use(Raster() + ExportNode("glow-export", "bloom"));
			View.Camera.Projection = scene::CameraProjection::Orthographic;
			View.Camera.OrthographicSize = float(HIGH);
			View.Lighting.BloomIntensity = 1.0f;
			View.Lighting.BloomThreshold = 1.0f;
			View.Lighting.BloomRadius = radius;
		}

		// The square's own colour, under whatever light the view has.
		core::Color3 Tint{0.0f, 0.0f, 0.0f};
		// The colour of its glow.
		core::Color3 Glowing{1.0f, 1.0f, 1.0f};

		// @param left Where the square begins, in pixels from the left and from the top.
		// @param strength How bright it glows by itself, 16 at most.
		HdrImage Glow(float left, float top, float side, float strength) {
			Rows.clear();
			scene::DrawInstance &lamp =
				Add({left + side * 0.5f - WIDE * 0.5f, HIGH * 0.5f - top - side * 0.5f, -10.0f},
					glm::quat(1, 0, 0, 0),
					{side, side},
					Tint);
			lamp.EmissiveTint = Glowing;
			lamp.EmissiveStrength = strength;
			return Capture("glow-export");
		}
	};

	struct GlowShape {
		double Light = 0.0, X = 0.0, Y = 0.0, Peak = 0.0;
		// Standard deviations.
		double Across = 0.0, Down = 0.0;
	};

	GlowShape ShapeOf(const HdrImage &image) {
		GlowShape shape;
		double xx = 0.0, yy = 0.0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				const double light = image.At(x, y).r, px = x + 0.5, py = y + 0.5;
				shape.Light += light;
				shape.X += light * px;
				shape.Y += light * py;
				xx += light * px * px;
				yy += light * py * py;
				shape.Peak = std::max(shape.Peak, light);
			}
		REQUIRE(shape.Light > 0.0);
		shape.X /= shape.Light;
		shape.Y /= shape.Light;
		shape.Across = std::sqrt(std::max(xx / shape.Light - shape.X * shape.X, 0.0));
		shape.Down = std::sqrt(std::max(yy / shape.Light - shape.Y * shape.Y, 0.0));
		return shape;
	}
}

TEST_CASE("bloom halves a picture as often as its radius asks", "[render][bloom]") {
	for (const float radius : {2.0f, 3.0f, 6.0f, 6.6f, 8.0f, 11.0f, 24.0f, 60.0f, 200.0f}) {
		INFO("radius " << radius);
		const BloomPlan plan = PlanBloom(radius, 2560, 1440);
		const double area = std::pow(4.0, double(plan.Halvings));
		const double spread =
			0.25 * (area - 1.0) + area / 3.0 + area * double(plan.Deviation) * double(plan.Deviation);
		CHECK(spread == Catch::Approx(0.6 * double(radius) * double(radius)).epsilon(0.001));
		CHECK(plan.Deviation < 2.6f);
		if (plan.Halvings > 1) CHECK(plan.Deviation >= 0.99f);
	}
	CHECK(PlanBloom(0.5f, 2560, 1440).Halvings == 1);
	CHECK(PlanBloom(0.5f, 2560, 1440).Deviation == 0.0f);
	// An image is never halved away, however wide the light should spread.
	for (const uint32_t size : {1u, 2u, 3u, 100u, 16384u}) {
		const BloomPlan plan = PlanBloom(1e9f, size, 1);
		CHECK(plan.Halvings >= 1);
		CHECK(plan.Halvings <= 10);
		if (plan.Halvings > 1) CHECK((size >> plan.Halvings) > 0);
		CHECK(plan.Deviation <= 3.5f);
	}
}

TEST_CASE("what glows keeps its colour", "[render][bloom]") {
	using bloom_shader::LightOver;
	for (const glm::vec3 colour :
		 {glm::vec3(1.15f, 1.4f, 1.0f), glm::vec3(2.0f, 1.5f, 1.05f), glm::vec3(0.2f, 0.9f, 12.0f)})
		for (const float threshold : {0.0f, 0.7f, 1.0f, 1.3f}) {
			INFO("colour " << colour.r << " " << colour.g << " " << colour.b << " over " << threshold);
			const glm::vec3 light = LightOver(colour, threshold);
			const float most = std::max({colour.r, colour.g, colour.b});
			CHECK(std::max({light.r, light.g, light.b}) == Catch::Approx(most - threshold));
			for (int channel = 0; channel < 3; ++channel)
				CHECK(light[channel] * most == Catch::Approx(colour[channel] * (most - threshold)));
		}
	for (const glm::vec3 dim : {glm::vec3(0.0f), glm::vec3(0.9f, 1.0f, 0.4f), glm::vec3(1.0f)})
		CHECK(LightOver(dim, 1.0f) == glm::vec3(0.0f));
	CHECK(LightOver(glm::vec3(0.0f), 0.0f) == glm::vec3(0.0f));
	// Grey glows as it did, and nothing begins to glow with a step.
	for (int channel = 0; channel < 3; ++channel)
		CHECK(LightOver(glm::vec3(3.0f), 1.0f)[channel] == Catch::Approx(2.0));
	CHECK(LightOver(glm::vec3(1.001f, 0.8f, 0.5f), 1.0f).r < 0.002f);
}

TEST_CASE("a pale lamp spreads pale light", "[render][gpu][bloom][.]") {
	GlowStage stage(8.0f);
	stage.Glowing = {0.8f, 1.0f, 0.7f};
	// One of the 256 strengths an instance can hold.
	constexpr float STRENGTH = 22.0f * 16.0f / 255.0f;
	const HdrImage glow = stage.Glow(100.0f, 60.0f, 120.0f, STRENGTH);
	glow.Save("bloom-pale");
	// In its middle, at its edge and beside it.
	for (const uint32_t x : {160u, 101u, 95u}) {
		INFO("at " << x);
		const glm::vec3 light = glow.At(x, 120);
		REQUIRE(light.g > 0.01f);
		CHECK(light.r / light.g == Catch::Approx(0.8).epsilon(0.02));
		CHECK(light.b / light.g == Catch::Approx(0.7).epsilon(0.02));
	}
	CHECK(glow.At(160, 120).g == Catch::Approx(STRENGTH - 1.0f).epsilon(0.02));
}

TEST_CASE("a bright point glows as one round spot", "[render][gpu][bloom][.]") {
	for (const float radius : {3.0f, 6.0f, 8.0f, 20.0f}) {
		INFO("radius " << radius);
		GlowStage stage(radius);
		const HdrImage glow = stage.Glow(160.0f, 120.0f, 1.0f, 16.0f);
		glow.Save("bloom-point-" + std::to_string(int(radius)));
		const GlowShape spot = ShapeOf(glow);
		// Every bit of light over the threshold, no more and no less.
		CHECK(spot.Light == Catch::Approx(15.0).epsilon(0.02));
		CHECK(spot.X == Catch::Approx(160.5).margin(0.05));
		CHECK(spot.Y == Catch::Approx(120.5).margin(0.05));
		const double wanted = std::sqrt(0.6) * double(radius);
		CHECK(spot.Across == Catch::Approx(wanted).epsilon(0.05));
		CHECK(spot.Down == Catch::Approx(wanted).epsilon(0.05));
		// It only falls from its middle, and as much along a diagonal as along a row.
		const auto along = [&glow](double x, double y) {
			const double px = 160.0 + x, py = 120.0 + y;
			const auto left = uint32_t(std::floor(px)), top = uint32_t(std::floor(py));
			const double fx = px - left, fy = py - top;
			return (glow.At(left, top).r * (1 - fx) + glow.At(left + 1, top).r * fx) * (1 - fy) +
				   (glow.At(left, top + 1).r * (1 - fx) + glow.At(left + 1, top + 1).r * fx) * fy;
		};
		double before = spot.Peak;
		for (double away = 1.0; away <= 2.0 * wanted; away += 1.0) {
			INFO("at " << away);
			const double straight = along(away, 0.0);
			CHECK(straight <= before * 1.002);
			before = straight;
			const double slant = along(away * std::numbers::sqrt2 / 2, away * std::numbers::sqrt2 / 2);
			CHECK(std::abs(slant - straight) < 0.05 * spot.Peak);
		}
	}
}

TEST_CASE("the glow of a thing does not crawl as it moves", "[render][gpu][bloom][.]") {
	for (const float radius : {6.0f, 8.0f, 20.0f}) {
		INFO("radius " << radius);
		GlowStage stage(radius);
		std::array<GlowShape, 8> spots;
		for (size_t at = 0; at < spots.size(); ++at) {
			spots[at] = ShapeOf(stage.Glow(150.0f + float(at), 110.0f + float(at), 1.0f, 16.0f));
			INFO("moved by " << at);
			CHECK(spots[at].Light == Catch::Approx(spots[0].Light).epsilon(0.005));
			CHECK(spots[at].Peak == Catch::Approx(spots[0].Peak).epsilon(0.05));
			CHECK(spots[at].X - spots[0].X == Catch::Approx(double(at)).margin(0.05));
			CHECK(spots[at].Y - spots[0].Y == Catch::Approx(double(at)).margin(0.05));
		}
	}
}

TEST_CASE("bloom takes what is over the threshold and holds at a picture's edge", "[render][gpu][bloom][.]") {
	GlowStage stage(8.0f);
	// Much of it over the edge, under a sun that makes it brighter than half floats go.
	stage.Tint = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Direct = {1e6f, 1e6f, 1e6f};
	stage.View.Lighting.Direction = {0.0f, 0.0f, -1.0f};
	const HdrImage bright = stage.Glow(-20.0f, -20.0f, 40.0f, 0.0f);
	stage.Tint = {0.0f, 0.0f, 0.0f};
	stage.View.Lighting.Direct = {0.0f, 0.0f, 0.0f};
	CHECK(bright.At(2, 2).r > 10'000.0f);
	for (const glm::vec4 &pixel : bright.Pixels) {
		REQUIRE(std::isfinite(pixel.r));
		REQUIRE(pixel.r >= 0.0f);
	}
	const HdrImage dim = stage.Glow(100.0f, 100.0f, 40.0f, 0.9f);
	for (const glm::vec4 &pixel : dim.Pixels)
		REQUIRE(pixel.r == 0.0f);
	// Its middle is lit by itself alone and keeps what is over the threshold.
	const HdrImage lamp = stage.Glow(80.0f, 60.0f, 120.0f, 3.0f);
	CHECK(lamp.At(140, 120).r == Catch::Approx(2.0).epsilon(0.01));
	CHECK(ShapeOf(lamp).Light == Catch::Approx(2.0 * 120 * 120).epsilon(0.01));
}

TEST_CASE("bloom does not see what its images held beside the picture", "[render][gpu][bloom][.]") {
	// Its steps work in a corner of two images and never clear them. What a maker's memory
	// holds may be no number, which even a filter's weight of zero carries on. Whether a
	// place lands on that filter is a matter of rounding, so many sizes are tried.
	GlowStage stage(8.0f);
	RendererAccess::Impl &state = *RendererAccess::State(stage.Fixture.Render);
	constexpr float NOTHING = std::numeric_limits<float>::quiet_NaN();
	for (const uint32_t size : {320u, 426u, 512u, 640u})
		for (const float radius : {4.0f, 8.0f, 16.0f, 32.0f}) {
			INFO(size << " wide with a radius of " << radius);
			stage.Target.Width = size;
			stage.View.Lighting.BloomRadius = radius;
			stage.Glow(100.0f, 100.0f, 40.0f, 3.0f);
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
			REQUIRE(command != nullptr);
			for (const auto &image : state.PbrAt(stage.View.Slot).BloomImages) {
				REQUIRE(image.Texture != nullptr);
				SDL_GPUColorTargetInfo colour{};
				colour.texture = image.Texture;
				colour.clear_color = {NOTHING, NOTHING, NOTHING, NOTHING};
				colour.load_op = SDL_GPU_LOADOP_CLEAR;
				colour.store_op = SDL_GPU_STOREOP_STORE;
				SDL_EndGPURenderPass(SDL_BeginGPURenderPass(command, &colour, 1, nullptr));
			}
			REQUIRE(SDL_SubmitGPUCommandBuffer(command));
			const HdrImage glow = stage.Glow(100.0f, 100.0f, 200.0f, 3.0f);
			size_t broken = 0, lit = 0;
			for (const glm::vec4 &pixel : glow.Pixels) {
				lit += pixel.r > 0.1f ? 1 : 0;
				broken += std::isfinite(pixel.r) && std::isfinite(pixel.g) && std::isfinite(pixel.b) ? 0 : 1;
			}
			CHECK(lit > 100);
			CHECK(broken == 0);
		}
}
