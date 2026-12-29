// What surfaces, clouds and fog volumes scatter, read from a frame of the default pipeline: grains
// flash in light and never in shade, light bleeds past the edge of shade, and a medium glows.

#include "StageFixture.hpp"

#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.lightscatter")
TEST_DEPENDS("engine.render.sunhighlight")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	assets::MeshData Ball() {
		constexpr uint32_t ROUND = 64, UP = 32;
		assets::MeshData ball;
		for (uint32_t row = 0; row <= UP; ++row)
			for (uint32_t column = 0; column <= ROUND; ++column) {
				const float down = std::numbers::pi_v<float> * float(row) / UP;
				const float turn = 2.0f * std::numbers::pi_v<float> * float(column) / ROUND;
				const core::Vector3 out{
					std::sin(down) * std::cos(turn), std::cos(down), -std::sin(down) * std::sin(turn)
				};
				ball.Vertices.push_back(
					{{out.X * 0.5f, out.Y * 0.5f, out.Z * 0.5f},
					 {out.X, out.Y, out.Z},
					 {float(column) / ROUND, float(row) / UP}}
				);
			}
		for (uint32_t row = 0; row < UP; ++row)
			for (uint32_t column = 0; column < ROUND; ++column) {
				const uint32_t at = row * (ROUND + 1) + column, below = at + ROUND + 1;
				ball.Indices.insert(ball.Indices.end(), {at, below, below + 1, at, below + 1, at + 1});
			}
		ball.ComputeBounds();
		return ball;
	}

	// A picture's summed and greatest red, and how many pixels are over `bright`.
	struct Seen {
		double Sum = 0.0;
		float Most = 0.0f;
		size_t Bright = 0;
	};
	Seen Look(const HdrImage &image, float bright, uint32_t left, uint32_t right) {
		Seen seen;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = left; x < right; ++x) {
				const float light = image.At(x, y).r;
				seen.Sum += light;
				seen.Most = std::max(seen.Most, light);
				seen.Bright += light > bright ? 1 : 0;
			}
		return seen;
	}

	bool Same(const HdrImage &left, const HdrImage &right) {
		return left.Pixels == right.Pixels;
	}
}

TEST_CASE("grains flash in light alone and light bleeds past the edge of shade", "[render][gpu][.]") {
	Stage stage(320, 240);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("scatter.ball"), Ball()));
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.Use(Raster());
	const auto picture = [&stage](const std::string &name) {
		stage.Draw();
		HdrImage image = stage.Capture("image-export");
		image.Save("scatter-" + name);
		return image;
	};
	const auto lit = [&stage](float sun, float ambient) {
		stage.View.Lighting.Direct = {sun, sun, sun};
		stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {ambient, ambient, ambient};
	};

	// A slanted wall of dull sand.
	stage.Add({0, 0, -6}, glm::angleAxis(-0.9f, glm::vec3(1, 0, 0)), {5, 5}, core::Color3{0.6f, 0.5f, 0.35f});
	scene::DrawInstance &sand = stage.Rows.front();
	stage.View.Lighting.Direction = core::Vector3{0.2f, -0.6f, 0.5f}.Unit();
	for (const float transparency : {0.0f, 0.02f}) {
		// The deferred light, and then the pass of what is see-through.
		sand.Transparency = transparency;
		const std::string pass = transparency > 0.0f ? "forward" : "deferred";
		INFO(pass);
		sand.Sparkle = 0.0f;
		sand.SparkleGrains = 512.0f;
		lit(1.0f, 0.0f);
		const HdrImage plain = picture("sand-" + pass);
		const Seen dull = Look(plain, 1.0f, 0, plain.Width);
		REQUIRE(dull.Sum > 100.0);
		// Grains that do not sparkle leave the picture alone.
		sand.SparkleGrains = 900.0f;
		CHECK(Same(picture("same-" + pass), plain));

		sand.Sparkle = 1.0f;
		const HdrImage flashing = picture("sparkle-" + pass);
		// Well over the sheen of the dust, which brightens the whole wall here.
		const Seen flashes = Look(flashing, dull.Most * 6.0f, 0, flashing.Width);
		INFO("flashes " << flashes.Bright << ", brightest " << flashes.Most << " over " << dull.Most);
		INFO("light " << flashes.Sum << " over " << dull.Sum);
		CHECK(flashes.Bright > 20);
		CHECK(flashes.Bright < flashing.Pixels.size() / 10);
		CHECK(flashes.Sum < dull.Sum * 3.0);
		// They crowd where the wall would mirror the sun. From the side few are left.
		const core::Vector3 mirrored = stage.View.Lighting.Direction;
		stage.View.Lighting.Direction = core::Vector3{0.9f, -0.3f, -0.3f}.Unit();
		sand.Sparkle = 0.0f;
		const Seen asideDull = Look(picture("aside-plain-" + pass), 0.0f, 0, flashing.Width);
		sand.Sparkle = 1.0f;
		const Seen aside = Look(picture("aside-" + pass), asideDull.Most * 6.0f, 0, flashing.Width);
		INFO("from the side " << aside.Bright << ", light " << aside.Sum << " over " << asideDull.Sum);
		CHECK(aside.Bright * 4 < flashes.Bright);
		// There a strewn surface is no brighter than a plain one.
		CHECK(aside.Sum < asideDull.Sum * 1.3);
		stage.View.Lighting.Direction = mirrored;
		// Without a light to mirror there is no flash.
		lit(0.0f, 0.5f);
		const Seen shade = Look(picture("shade-" + pass), 0.0f, 0, flashing.Width);
		sand.Sparkle = 0.0f;
		const Seen shadePlain = Look(picture("shade-plain-" + pass), 0.0f, 0, flashing.Width);
		CHECK(shade.Most <= shadePlain.Most * 1.01f);
	}

	// A lamp makes them flash as the sun does, under its own shadow too.
	sand.Transparency = 0.0f;
	lit(0.0f, 0.0f);
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Position = {0.5f, 2.0f, -4.0f};
	lamp.Range = 20.0f;
	lamp.Colour = {6.0f, 6.0f, 6.0f};
	const Seen lampPlain = Look(picture("lamp-plain"), 0.0f, 0, 320);
	sand.Sparkle = 1.0f;
	const Seen lampFlash = Look(picture("lamp"), lampPlain.Most * 1.5f, 0, 320);
	INFO(
		"lamp flashes " << lampFlash.Bright << ", brightest " << lampFlash.Most << " over " << lampPlain.Most
	);
	CHECK(lampFlash.Bright > 20);

	// A ball with the light from its left: the right half is past the edge of shade.
	for (const bool sun : {true, false}) {
		stage.Rows.clear();
		scene::DrawInstance &ball =
			stage.Add({0, 0, -6}, glm::quat(1, 0, 0, 0), {3, 3}, core::Color3{1.0f, 0.8f, 0.6f});
		ball.Mesh = core::Name("scatter.ball");
		ball.HalfExtent = {1.5f, 1.5f, 1.5f};
		const std::string light = sun ? "sun" : "lamp";
		INFO(light);
		lit(sun ? 1.0f : 0.0f, 0.0f);
		stage.View.Lighting.Direction = core::Vector3{1.0f, 0.0f, -0.02f}.Unit();
		stage.Lights.clear();
		if (!sun) {
			SceneLight &beside = stage.Lights.emplace_back();
			beside.Position = {-6.0f, 0.0f, -6.0f};
			beside.Range = 30.0f;
			beside.Colour = {40.0f, 40.0f, 40.0f};
		}
		const HdrImage hard = picture("ball-" + light);
		ball.Scattering = 1.0f;
		const HdrImage soft = picture("ball-soft-" + light);
		// Just past the edge, and the far rim, which stays darker than the edge.
		const uint32_t middle = hard.Width / 2;
		const Seen edgeHard = Look(hard, 0.0f, middle + 4, middle + 20);
		const Seen edgeSoft = Look(soft, 0.0f, middle + 4, middle + 20);
		const Seen farSoft = Look(soft, 0.0f, middle + 40, middle + 56);
		INFO("past the edge " << edgeSoft.Sum << " over " << edgeHard.Sum << ", far " << farSoft.Sum);
		CHECK(edgeSoft.Sum > edgeHard.Sum + 20.0);
		CHECK(farSoft.Sum < edgeSoft.Sum);
	}
}

TEST_CASE(
	"what a surface scatters follows its colour, normal, roughness and scatter maps", "[render][gpu][.]"
) {
	Stage stage(320, 240);
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.Use(Raster());
	// Numbers, the left half of the picture and the right one.
	const auto map = [&stage](const char *name, glm::u8vec4 left, glm::u8vec4 right) {
		assets::TextureData made;
		made.Width = made.Height = 64;
		made.Format = assets::TextureFormat::RGBA8_LINEAR;
		for (uint32_t texel = 0; texel < 64 * 64; ++texel)
			for (int channel = 0; channel < 4; ++channel)
				made.Pixels.push_back(std::byte{(texel % 64 < 32 ? left : right)[channel]});
		REQUIRE(stage.Fixture.Render.AddTexture(core::Name(name), made));
		return core::Name(name);
	};
	const glm::u8vec4 none{0, 0, 0, 255}, full{255, 255, 255, 255};
	const core::Name zero = map("scatter.zero", none, none), one = map("scatter.one", full, full);
	const core::Name leans = map("scatter.leans", {128, 128, 255, 255}, {128, 20, 194, 255});
	const core::Name half = map("scatter.half", none, full);

	stage.Add({0, 0, -6}, glm::angleAxis(-0.9f, glm::vec3(1, 0, 0)), {5, 5}, core::Color3{0.9f, 0.55f, 0.1f});
	scene::DrawInstance &wall = stage.Rows.front();
	wall.SparkleGrains = 512.0f;
	const core::Vector3 mirrored = core::Vector3{0.2f, -0.6f, 0.5f}.Unit();
	stage.View.Lighting.Direction = mirrored;
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {};
	// What the grains add to the picture between two columns.
	const auto added = [&](const std::string &name, uint32_t left, uint32_t right, float sparkle = 1.0f) {
		wall.Sparkle = 0.0f;
		stage.Draw();
		const HdrImage plain = stage.Capture("image-export");
		wall.Sparkle = sparkle;
		stage.Draw();
		const HdrImage strewn = stage.Capture("image-export");
		strewn.Save("follows-" + name);
		glm::dvec3 sum{0.0};
		for (uint32_t y = 0; y < plain.Height; ++y)
			for (uint32_t x = left; x < right; ++x)
				sum += glm::dvec3(strewn.At(x, y) - plain.At(x, y));
		return sum;
	};
	for (const float transparency : {0.0f, 0.02f}) {
		wall.Transparency = transparency;
		const std::string pass = transparency > 0.0f ? "-forward" : "-deferred";
		INFO(pass);
		wall.MetalnessMap = wall.NormalMap = wall.RoughnessMap = wall.ScatterMap = {};
		const glm::dvec3 paint = added("paint" + pass, 0, 320);
		REQUIRE(paint.r > 100.0);

		// Flakes of a metal shine in its own colour, as paint of that colour does.
		wall.MetalnessMap = one;
		wall.MetalnessChannel = 0;
		const glm::dvec3 metal = added("metal" + pass, 0, 320);
		INFO(
			"metal " << metal.r << " red and " << metal.b << " blue, paint " << paint.r << " and " << paint.b
		);
		CHECK(metal.r > paint.r * 0.8);
		CHECK(metal.r > metal.b * 2.0);
		wall.MetalnessMap = {};

		// The right half leans away from the sun's mirror.
		wall.NormalMap = leans;
		const glm::dvec3 flat = added("normal" + pass, 0, 150), leaning = added("normal" + pass, 170, 320);
		INFO("flat " << flat.r << ", leaning " << leaning.r);
		CHECK(flat.r > leaning.r * 2.0);
		wall.NormalMap = {};

		wall.ScatterMap = half;
		const glm::dvec3 masked = added("map" + pass, 0, 150), shown = added("map" + pass, 170, 320);
		INFO("masked " << masked.r << ", shown " << shown.r);
		CHECK(std::abs(masked.r) < 0.02 * shown.r);
		CHECK(shown.r > 50.0);
		wall.ScatterMap = {};

		// Aside of the mirror smooth ground has less of them than rough ground. Flakes of glitter,
		// which more sparkle brings, lie any way on both.
		stage.View.Lighting.Direction = core::Vector3{0.75f, -0.5f, 0.3f}.Unit();
		wall.RoughnessChannel = 0;
		wall.RoughnessMap = one;
		const glm::dvec3 rough = added("rough" + pass, 0, 320, 0.5f);
		wall.RoughnessMap = zero;
		const glm::dvec3 smooth = added("smooth" + pass, 0, 320, 0.5f);
		INFO("rough " << rough.r << ", smooth " << smooth.r);
		CHECK(rough.r > smooth.r * 2.0);
		stage.View.Lighting.Direction = mirrored;
	}
}

TEST_CASE("a fog volume that spreads light glows toward the sun and around a lamp", "[render][gpu][.]") {
	Stage stage(160, 120);
	stage.View.Camera.FieldOfViewRadians = 0.9f;
	stage.Use(Raster());
	stage.Add({0, 0, -30}, glm::quat(1, 0, 0, 0), {80, 80}, core::Color3{0, 0, 0});
	scene::VolumeState &puff = stage.View.Lighting.Volumes[0];
	puff.Frame.Position = {0.0f, 0.0f, -10.0f};
	puff.HalfExtent = {3.0f, 3.0f, 3.0f};
	puff.Shape = scene::VolumeShape::Ellipsoid;
	puff.Density = 1.0f;
	puff.Extinction = 1.2f;
	puff.Colour = {1.0f, 1.0f, 1.0f};
	puff.Falloff = 0.4f;
	puff.NoiseStrength = 0.0f;
	puff.Steps = 48;
	puff.ShadowSteps = 12;
	puff.Enabled = true;
	stage.View.Lighting.VolumeCount = 1;
	const auto picture = [&stage](const std::string &name) {
		stage.Draw();
		HdrImage image = stage.Capture("image-export");
		image.Save("volume-" + name);
		return image;
	};

	// The sun behind the puff: a rim that glows round a dark middle.
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Direction = core::Vector3{0.0f, -0.15f, 1.0f}.Unit();
	const HdrImage plain = picture("sun");
	puff.Scattering = 1.0f;
	const HdrImage glowing = picture("sun-spread");
	const auto row = [](const HdrImage &image) {
		float rim = 0.0f;
		for (uint32_t x = 0; x < image.Width / 2; ++x)
			rim = std::max(rim, image.At(x, image.Height / 2).r);
		return std::pair{rim, image.At(image.Width / 2, image.Height / 2).r};
	};
	const auto [rim, middle] = row(plain);
	const auto [glowRim, glowMiddle] = row(glowing);
	INFO("rim " << glowRim << " over " << rim << ", middle " << glowMiddle << " over " << middle);
	CHECK(glowRim > rim * 1.5f);
	CHECK(glowRim > glowMiddle * 1.3f);

	// A lamp inside lights the whole body and not only a spot.
	stage.View.Lighting.Direct = {0.0f, 0.0f, 0.0f};
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Position = {0.0f, 0.0f, -10.0f};
	lamp.Range = 12.0f;
	lamp.Colour = {4.0f, 1.0f, 0.5f};
	puff.Scattering = 0.0f;
	const Seen spot = Look(picture("lamp"), 0.05f, 0, 160);
	puff.Scattering = 1.0f;
	const Seen body = Look(picture("lamp-spread"), 0.05f, 0, 160);
	INFO(
		"lamp light " << body.Sum << " over " << spot.Sum << ", lit pixels " << body.Bright << " over "
					  << spot.Bright
	);
	CHECK(body.Sum > spot.Sum * 1.5);
	CHECK(body.Bright > spot.Bright);
}
