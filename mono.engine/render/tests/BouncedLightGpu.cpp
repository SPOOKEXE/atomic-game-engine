// Bounced light on a real device: what the surfaces in the picture give each other, held against
// rays, and what boxes of probes keep of a room whose light comes from outside the picture.

#include "raytrace/Truth.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/render/raytrace/ProbeBake.hpp>
#include <engine/render/raytrace/ProbePicture.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <numbers>

TEST_SUITE_ID("engine.render.bouncedlightgpu")
TEST_DEPENDS("engine.render.raytrace.reference")
TEST_DEPENDS("engine.render.targetformatsgpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;
	using scene::BouncedLightQuality;
	constexpr uint32_t EXTENT = 160;
	constexpr float RIGHT = std::numbers::pi_v<float> / 2;

	glm::vec3 Mean(const HdrImage &image, uint32_t left, uint32_t top, uint32_t right, uint32_t bottom) {
		glm::vec3 sum(0.0f);
		for (uint32_t y = top; y < bottom; ++y)
			for (uint32_t x = left; x < right; ++x)
				sum += image.At(x, y);
		return sum / float((right - left) * (bottom - top));
	}

	bool Same(const HdrImage &one, const HdrImage &other) {
		return one.Pixels == other.Pixels;
	}

	// A red wall on the left and a green one on the right of a pale floor and back wall, open to
	// the front and above, from where the sun shines on the red one.
	struct Room : Stage {
		Room() : Stage(EXTENT, EXTENT) {
			Use(Raster());
			View.Lighting.Direction = core::Vector3{-0.7f, -0.6f, -0.25f};
			View.Lighting.Direct = {3, 3, 3};
			View.Camera.FieldOfViewRadians = 1.0f;
			View.CameraFrame = core::CFrame({0, 0, 5.5f});
			const auto turned = [](float angle) { return glm::angleAxis(angle, glm::vec3(0, 1, 0)); };
			Add({0, -2, 0}, UPWARDS, {4, 4}, {0.8f, 0.8f, 0.8f});
			Add({0, 0, -2}, glm::quat(1, 0, 0, 0), {4, 4}, {0.8f, 0.8f, 0.8f});
			Add({-2, 0, 0}, turned(RIGHT), {4, 4}, {0.9f, 0.1f, 0.05f});
			Add({2, 0, 0}, turned(-RIGHT), {4, 4}, {0.1f, 0.8f, 0.1f});
		}
		HdrImage With(BouncedLightQuality quality, const char *name) {
			View.Lighting.BouncedLight = quality;
			for (int frame = 0; frame < 3; ++frame)
				Draw();
			HdrImage image = Capture("image-export");
			image.Save(name);
			return image;
		}
	};
}

TEST_CASE("surfaces in the picture light each other as rays say", "[render][gpu][bounced]") {
	Room room;
	const HdrImage off = room.With(BouncedLightQuality::Off, "bounce-off");
	const HdrImage half = room.With(BouncedLightQuality::Half, "bounce-half");
	const HdrImage full = room.With(BouncedLightQuality::Full, "bounce-full");
	const HdrImage truth = TracedTruth(room, 512, 2);
	truth.Save("bounce-truth");
	const float without = DisplayError(off, truth), halved = DisplayError(half, truth),
				with = DisplayError(full, truth);
	INFO("error " << without << " off, " << halved << " half, " << with << " full");
	CHECK(with < without * 0.6f);
	CHECK(halved < without * 0.65f);
	// The back wall by the red wall, in the shade of the sun, takes its colour.
	const auto wall = [](const HdrImage &image) { return Mean(image, 46, 60, 54, 90); };
	const glm::vec3 black = wall(off), lit = wall(full), traced = wall(truth);
	INFO("wall " << black.r << ", " << lit.r << " " << lit.g << ", traced " << traced.r << " " << traced.g);
	CHECK(lit.r - black.r > 0.4f * (traced.r - black.r));
	CHECK(lit.r - black.r < 1.6f * (traced.r - black.r));
	CHECK(lit.r - black.r > 2.0f * (lit.g - black.g));
	// Off again is the picture it was.
	CHECK(Same(room.With(BouncedLightQuality::Off, "bounce-off-again"), off));
}

TEST_CASE("bounced light keeps corners dark and open places lit", "[render][gpu][bounced]") {
	Room room;
	room.View.Lighting.Direct = {0, 0, 0};
	room.View.Lighting.Ambient = {0.5f, 0.5f, 0.5f};
	for (scene::DrawInstance &row : room.Rows)
		row.Tint = {0.8f, 0.8f, 0.8f};
	const HdrImage off = room.With(BouncedLightQuality::Off, "even-off");
	const HdrImage full = room.With(BouncedLightQuality::Full, "even-full");
	const HdrImage truth = TracedTruth(room, 512, 2);
	truth.Save("even-truth");
	INFO("error " << DisplayError(off, truth) << " off, " << DisplayError(full, truth) << " full");
	CHECK(DisplayError(full, truth) < DisplayError(off, truth));
}

namespace {
	glm::vec4 Texel(const assets::TextureData &picture, uint32_t x, uint32_t y) {
		uint64_t packed;
		std::memcpy(&packed, picture.Pixels.data() + (size_t(y) * picture.Width + x) * 8, 8);
		return glm::unpackHalf4x16(packed);
	}

	// A chamber with walls of two faces a hand apart, open behind the eye. The sun comes in through
	// there and falls on a red floor the eye does not see. By day it is bright all round.
	struct Chamber : Stage {
		core::CFrame Middle{core::Vector3{0, 0, 0}};
		scene::LightProbes Probes;

		Chamber() : Stage(EXTENT, EXTENT) {
			Use(Raster());
			View.Lighting.Direction = core::Vector3{0, -0.55f, -0.83f};
			View.Lighting.Direct = {4, 4, 4};
			View.Lighting.Ambient = {0.4f, 0.45f, 0.5f};
			View.Camera.FieldOfViewRadians = 1.1f;
			View.CameraFrame = core::CFrame({0, 0, 1.5f});
			const core::Color3 pale{0.8f, 0.8f, 0.8f}, red{0.9f, 0.1f, 0.05f};
			const auto wall = [&](glm::vec3 at, glm::vec3 out, glm::quat inwards, glm::vec2 size) {
				Add(at, inwards, size, pale);
				const glm::vec3 across = std::fabs(out.y) > 0.5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
				Add(at + out * 0.3f, glm::angleAxis(2 * RIGHT, across) * inwards, size + 0.6f, pale);
			};
			const auto turned = [](float angle) { return glm::angleAxis(angle, glm::vec3(0, 1, 0)); };
			wall({0, 0, -3}, {0, 0, -1}, glm::quat(1, 0, 0, 0), {4, 3});
			wall({-2, 0, 0}, {-1, 0, 0}, turned(RIGHT), {6, 3});
			wall({2, 0, 0}, {1, 0, 0}, turned(-RIGHT), {6, 3});
			wall({0, 1.5f, 0}, {0, 1, 0}, glm::angleAxis(RIGHT, glm::vec3(1, 0, 0)), {4, 6});
			wall({0, -1.5f, 0}, {0, -1, 0}, UPWARDS, {4, 6});
			Add({0, -1.49f, 2}, UPWARDS, {4, 2}, red);
			Probes.Size = {4, 3, 8};
			Probes.Spacing = 0.7f;
			Middle.Position = core::Vector3{0, 0, 1};
		}

		assets::TextureData Bake(const char *name) {
			View.Instances = Rows;
			View.Lights = Lights;
			ProbeBake bake(Middle, Probes);
			int calls = 0;
			while (bake.Advance(Fixture.Render, View) == ProbeBakePhase::Working && calls < 5000)
				++calls;
			INFO(calls << " calls for " << bake.Probes() << " probes, " << bake.Buried() << " buried");
			REQUIRE(bake.Phase() == ProbeBakePhase::Done);
			REQUIRE(Fixture.Render.AddTexture(core::Name(name), bake.Picture()));
			return bake.Picture();
		}

		void Place(const char *name) {
			scene::LightProbeState &state = View.Lighting.LightProbes[0];
			state.Frame = Middle;
			state.Size = Probes.Size;
			state.Counts = scene::ProbeGridOf(Probes.Size, Probes.Spacing).Counts;
			state.Intensity = Probes.Intensity;
			state.Fade = Probes.Fade;
			state.Baked = core::Name(name);
			View.Lighting.LightProbeCount = 1;
		}

		HdrImage Shot(const char *name) {
			for (int frame = 0; frame < 3; ++frame)
				Draw();
			HdrImage image = Capture("image-export");
			image.Save(name);
			return image;
		}
	};
}

TEST_CASE("probes in even light keep that light", "[render][gpu][bounced][probes]") {
	Stage stage(32, 32);
	stage.Use(Raster());
	stage.View.Lighting.Ambient = {0.25f, 0.5f, 0.75f};
	stage.Add({0, -50, 0}, UPWARDS, {1, 1}, {1, 1, 1});
	stage.View.Instances = stage.Rows;
	scene::LightProbes probes;
	// One probe alone, and a few.
	const uint32_t wide = GENERATE(1u, 3u);
	probes.Size = {2.0f * float(wide), 2, 2};
	ProbeBake bake(core::CFrame(core::Vector3{0, 0, 0}), probes, {.Samples = 16});
	for (int calls = 0; calls < 5000 && bake.Phase() == ProbeBakePhase::Working; ++calls)
		(void)bake.Advance(stage.Fixture.Render, stage.View);
	REQUIRE(bake.Phase() == ProbeBakePhase::Done);
	CHECK(bake.Probes() == wide);
	CHECK(bake.Buried() == 0);
	CHECK(bake.Progress() == 1.0f);
	const ProbePicture layout = ProbePictureOf(bake.Probes());
	const assets::TextureData &picture = bake.Picture();
	REQUIRE(picture.IsValid());
	float apart = 0.0f;
	for (uint32_t probe = 0; probe < bake.Probes(); ++probe)
		for (uint32_t texel = 0; texel < ProbePicture::TILE * ProbePicture::TILE; ++texel) {
			const glm::vec4 kept = Texel(
				picture,
				probe % layout.Across * ProbePicture::TILE + texel % ProbePicture::TILE,
				probe / layout.Across * ProbePicture::TILE + texel / ProbePicture::TILE
			);
			apart = std::max({apart, std::fabs(kept.r - 0.25f), std::fabs(kept.b - 0.75f), 1.0f - kept.a});
		}
	CHECK(apart < 0.002f);
}

TEST_CASE("probes light a room by what is behind the eye", "[render][gpu][bounced][probes]") {
	Chamber room;
	const HdrImage flat = room.Shot("room-flat");
	const assets::TextureData light = room.Bake("room-light");
	room.Place("room-light");
	const HdrImage baked = room.Shot("room-probes");
	room.View.Lighting.BouncedLight = BouncedLightQuality::Full;
	const HdrImage both = room.Shot("room-probes-and-trace");
	room.View.Lighting.BouncedLight = BouncedLightQuality::Off;
	const HdrImage truth = TracedTruth(room, 512, 6);
	truth.Save("room-truth");
	const float without = DisplayError(flat, truth), with = DisplayError(baked, truth),
				traced = DisplayError(both, truth);
	INFO("error " << without << " flat, " << with << " probes, " << traced << " with the trace too");
	CHECK(with < without * 0.4f);
	CHECK(traced < without * 0.4f);

	// The same box and the same probes said a quarter turn round keep the same light.
	const core::CFrame straight = room.Middle;
	const core::Vector3 size = room.Probes.Size;
	room.Middle = core::CFrame(straight.Position, glm::angleAxis(RIGHT, glm::vec3(0, 1, 0)));
	room.Probes.Size = {size.Z, size.Y, size.X};
	(void)room.Bake("room-light-turned");
	room.Place("room-light-turned");
	const float turned = DisplayError(room.Shot("room-probes-turned"), baked);
	INFO("apart by " << turned << " from the turned box");
	CHECK(turned < without * 0.05f);
	room.Middle = straight;
	room.Probes.Size = size;
	room.Place("room-light");

	// A pale post goes from the open into the room, and is as bright all the way as rays say.
	scene::DrawInstance &post = room.Add({0, 0, 0}, glm::quat(1, 0, 0, 0), {0.6f, 1.2f}, {0.8f, 0.8f, 0.8f});
	room.View.Lighting.Direct = {0, 0, 0};
	for (const float along : {-2.4f, -1.0f, 0.2f}) {
		INFO("post at " << along);
		post.Frame.Position = {0.4f, -0.2f, along};
		room.View.CameraFrame = core::CFrame({0.4f, -0.2f, along + 2.0f});
		const auto middle = [](const HdrImage &image) {
			return Mean(image, EXTENT / 2 - 8, EXTENT / 2 - 8, EXTENT / 2 + 8, EXTENT / 2 + 8);
		};
		// Baked by day: what the sun gave is in the probes, so the picture to match has it.
		room.View.Lighting.Direct = {4, 4, 4};
		const glm::vec3 seen = middle(room.Shot("post")), wanted = middle(TracedTruth(room, 256, 6));
		CAPTURE(seen.r, seen.g, seen.b, wanted.r, wanted.g, wanted.b);
		CHECK(seen.g > wanted.g * 0.6f);
		CHECK(seen.g < wanted.g * 1.5f);
	}
	// A client keeps what it was sent by the world it came for, and finds it there.
	room.Rows.clear();
	scene::DrawInstance &block = room.Add({0, 0, -1}, glm::quat(1, 0, 0, 0), {1, 1}, {0.8f, 0.8f, 0.8f});
	block.Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
	block.Texture = {};
	room.View.CameraFrame = core::CFrame({0, 0, 1});
	room.View.Lighting.Direct = {0, 0, 0};
	room.View.ContentOwner = core::Name("chamber");
	const auto face = [&](const char *name) {
		return Mean(room.Shot(name), EXTENT / 2 - 8, EXTENT / 2 - 8, EXTENT / 2 + 8, EXTENT / 2 + 8);
	};
	const glm::vec3 before = face("sent-before");
	REQUIRE(room.Fixture.Render.AddTexture(core::Name("room-light"), light, room.View.ContentOwner));
	const glm::vec3 after = face("sent-after");
	CAPTURE(before.r, before.b, after.r, after.b);
	CHECK(before.b > before.r * 1.1f);
	CHECK(after.r > after.b * 1.1f);
}

TEST_CASE("the day outside does not shine through a wall of a dark room", "[render][gpu][bounced][probes]") {
	Chamber room;
	// Shut, and probes on both sides of every wall.
	room.Add({0, 0, 3}, glm::angleAxis(2 * RIGHT, glm::vec3(0, 1, 0)), {4, 3}, {0.8f, 0.8f, 0.8f});
	room.Add({0, 0, 3.3f}, glm::quat(1, 0, 0, 0), {4.6f, 3.6f}, {0.8f, 0.8f, 0.8f});
	room.View.Lighting.Direct = {0, 0, 0};
	room.View.Lighting.Ambient = {1, 1, 1};
	room.Middle.Position = {0.1f, 0.1f, 0.1f};
	room.Probes.Size = {7, 6, 9};
	room.Probes.Spacing = 1.0f;
	(void)room.Bake("dark-light");
	const HdrImage flat = room.Shot("dark-flat");
	room.Place("dark-light");
	const HdrImage baked = room.Shot("dark-probes");
	const glm::vec3 before = Mean(flat, 0, 0, EXTENT, EXTENT), after = Mean(baked, 0, 0, EXTENT, EXTENT);
	INFO("mean " << before.g << " flat and " << after.g << " with probes");
	CHECK(before.g > 0.4f);
	CHECK(after.g < before.g * 0.04f);
	float brightest = 0.0f;
	for (const glm::vec4 &pixel : baked.Pixels)
		brightest = std::max(brightest, pixel.g);
	CHECK(brightest < before.g * 0.25f);
	// From outside the same box is as it was.
	room.View.CameraFrame = core::CFrame::LookAt({6, 3, 7}, {0, 0, 0});
	const HdrImage lit = room.Shot("dark-outside-probes");
	room.View.Lighting.LightProbeCount = 0;
	const HdrImage plain = room.Shot("dark-outside-flat");
	INFO("outside apart by " << DisplayError(lit, plain));
	CHECK(DisplayError(lit, plain) < 0.05f);
}
