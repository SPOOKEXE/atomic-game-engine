// The balls that show what baked probes hold, on a real device: each side of a ball by what its probe
// keeps of that side, one inside of something red, one without a picture grey, and all of them behind
// what stands before them.

#include "RenderFixture.hpp"
#include "StageFixture.hpp"

#include <engine/render/raytrace/ProbeBake.hpp>
#include <engine/render/raytrace/ProbePicture.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/packing.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.probeorbs")
TEST_DEPENDS("engine.render.reflectionprobegpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;
	constexpr uint32_t EXTENT = 160;

	struct Rgb {
		int R = 0, G = 0, B = 0;
		bool operator==(const Rgb &) const = default;
	};

	struct Shown : Stage {
		Shown() : Stage(EXTENT, EXTENT) {
			Use(graph::Write(graph::DefaultPbrDocument()));
			// 32 pixels a metre at the middle of the world.
			View.CameraFrame = core::CFrame({0, 0, 2.5f});
			Add({0, 0, -20}, glm::quat(1, 0, 0, 0), {100, 100}, {0, 0, 0});
		}

		CapturedImage Shot(const char *name) {
			for (int frame = 0; frame < 3; ++frame)
				Draw();
			CapturedImage image = CaptureResource(
				Fixture.Render, core::Name("scene-image"), View.Slot, EXTENT, EXTENT, ImageFormat::Bgra8Unorm
			);
			HdrImage kept{EXTENT, EXTENT, {}};
			for (uint32_t y = 0; y < EXTENT; ++y)
				for (uint32_t x = 0; x < EXTENT; ++x) {
					const Rgb seen = At(image, float(x) - 80.0f, float(y) - 80.0f);
					// `Save` puts the curve of a display on.
					const auto flat = [](int value) { return std::pow(float(value) / 255.0f, 2.2f); };
					kept.Pixels.emplace_back(flat(seen.R), flat(seen.G), flat(seen.B), 1.0f);
				}
			kept.Save(name);
			return image;
		}

		// By pixels from the middle, right and down.
		static Rgb At(const CapturedImage &image, float right, float down) {
			const size_t at = size_t(80.0f + down) * image.RowStrideBytes + size_t(80.0f + right) * 4;
			return {int(image.Bytes[at + 2]), int(image.Bytes[at + 1]), int(image.Bytes[at])};
		}
	};

	// Two probes: the first knows green light from above and none from below, the second is buried.
	assets::TextureData Pair() {
		const ProbePicture layout = ProbePictureOf(2);
		assets::TextureData picture;
		picture.Format = assets::TextureFormat::RGBA16_FLOAT;
		picture.Width = layout.Width;
		picture.Height = layout.Height;
		picture.Pixels.assign(size_t(picture.Width) * picture.Height * 8, std::byte{0});
		for (uint32_t y = 0; y < ProbePicture::TILE; ++y)
			for (uint32_t x = 0; x < ProbePicture::TILE; ++x) {
				const glm::vec2 at = (glm::vec2(float(x), float(y)) - 0.5f) / 4.0f - 1.0f;
				const bool above = std::fabs(at.x) + std::fabs(at.y) < 1.0f;
				const uint64_t packed = glm::packHalf4x16(glm::vec4(0.0f, above ? 0.8f : 0.0f, 0.0f, 1.0f));
				std::memcpy(picture.Pixels.data() + (size_t(y) * picture.Width + x) * 8, &packed, 8);
			}
		return picture;
	}

	// All blue on one side of the world and all open on the other.
	assets::TextureData Ball() {
		constexpr uint32_t SIDE = 64;
		std::vector<float> light(SIDE * SIDE * 4), met(SIDE * SIDE);
		for (uint32_t way = 0; way < SIDE * SIDE; ++way) {
			// The right half of the square is +X.
			met[way] = way % SIDE < SIDE / 2 ? 1.0f : 0.0f;
			light[way * 4 + 2] = met[way];
		}
		return ReflectionPictureFrom(SIDE, light, met);
	}
}

TEST_CASE("balls show what probes hold", "[render][gpu][probe-orbs]") {
	Shown stage;
	REQUIRE(stage.Fixture.Render.AddTexture(core::Name("orbs.pair"), Pair()));
	REQUIRE(stage.Fixture.Render.AddTexture(core::Name("orbs.ball"), Ball()));
	stage.View.Lighting.Ambient = {0, 0.5f, 0};
	const CapturedImage none = stage.Shot("orbs-none");

	// At X -1 and 1, with a radius of 7 pixels.
	std::array<scene::LightProbeState, 2> lights{};
	lights[0].Size = {4, 2, 2};
	lights[0].Counts = {2, 1, 1};
	lights[0].Baked = core::Name("orbs.pair");
	// Above, without a picture.
	lights[1].Frame.Position = {0, 1, 0};
	lights[1].Size = {2, 2, 2};
	lights[1].Counts = {1, 1, 1};
	// Below, a mirror.
	std::array<scene::ReflectionProbeState, 1> mirrors{};
	mirrors[0].Frame.Position = {0, -2, 0};
	mirrors[0].Size = {4, 4, 4};
	mirrors[0].Offset = {0, 1, 0};
	mirrors[0].Baked = core::Name("orbs.ball");
	stage.View.LightProbeOrbs = lights;
	stage.View.ReflectionProbeOrbs = mirrors;
	const CapturedImage shown = stage.Shot("orbs");
	const Rgb above = Shown::At(shown, -32, -4), below = Shown::At(shown, -32, 4),
			  buried = Shown::At(shown, 32, 0), grey = Shown::At(shown, 0, -32),
			  blue = Shown::At(shown, -6, 32), sky = Shown::At(shown, 6, 32);
	CAPTURE(above.G, below.G, buried.R, buried.G, grey.R, grey.B, blue.B, blue.G, sky.B, sky.G);
	CHECK(above.G > 150);
	CHECK(above.R < 40);
	CHECK(below.G < 40);
	CHECK(buried.R > 150);
	CHECK(buried.G < 40);
	CHECK(grey.R > 90);
	CHECK(grey.R == grey.B);
	CHECK(blue.B > 150);
	CHECK(blue.G < 40);
	CHECK(sky.G > 100);
	CHECK(sky.B < 40);
	// Beside them the picture is what it was.
	for (const float right : {-60.0f, -16.0f, 16.0f, 60.0f})
		CHECK(Shown::At(shown, right, 0) == Shown::At(none, right, 0));

	// A wall before the one on the left hides it, and one behind it does not.
	stage.Add({-0.6f, 0, 1}, glm::quat(1, 0, 0, 0), {0.6f, 0.6f}, {0.2f, 0.2f, 0.9f});
	const CapturedImage hidden = stage.Shot("orbs-hidden");
	CHECK(Shown::At(hidden, -32, -4) == Shown::At(hidden, -32, 4));
	CHECK(Shown::At(hidden, 32, 0) == buried);
	stage.Rows.back().Frame.Position.Z = -1;
	CHECK(Shown::At(stage.Shot("orbs-before"), -32, -4) == above);

	// Nearer balls lie over farther ones, from both ends of a row.
	stage.Rows.pop_back();
	stage.View.ReflectionProbeOrbs = {};
	lights[0].Size = {2, 2, 4};
	lights[0].Counts = {1, 1, 2};
	stage.View.LightProbeOrbs = std::span(lights).first(1);
	// The first stands at Z -1 and is green above, the second at Z 1 and red.
	CHECK(Shown::At(stage.Shot("orbs-row"), 0, -4).R > 150);
	stage.View.CameraFrame =
		core::CFrame({0, 0, -2.5f}, glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0)));
	CHECK(Shown::At(stage.Shot("orbs-row-behind"), 0, -4).G > 150);

	stage.View.LightProbeOrbs = {};
	stage.View.CameraFrame = core::CFrame({0, 0, 2.5f});
	CHECK(stage.Shot("orbs-gone").Bytes == none.Bytes);
}
