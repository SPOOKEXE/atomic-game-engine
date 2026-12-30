// Doorways and wormhole mouths as traced rays go through them, held against where the
// rasteriser draws them and against the picture `reference-trace` settles on.

#include "../StageFixture.hpp"
#include "GlassBlock.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "Truth.hpp"
#include "raytrace/RayDoors.hpp"
#include "raytrace/RayScene.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/portal/DoorwayPictures.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.doors")
TEST_DEPENDS("engine.render.raytrace.realtime")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 480, HEIGHT = 300;
	constexpr float HALF_TURN = std::numbers::pi_v<float>;
	const glm::vec3 UP(0, 1, 0);
	const glm::quat AHEAD(1, 0, 0, 0);

	std::string FullSize(const char *name) {
		return Preset(name, "set \"scale\" \"1\" \"upscale\"\n");
	}

	// Two rooms far apart, each with a wall of patches, and a pair of mouths between them.
	struct DoorStage : Stage {
		ecs::Store Store{"ray-doors"};
		ecs::Entity Workspace;

		DoorStage() : Stage(WIDTH, HEIGHT) {
			scene::RegisterSceneClasses();
			water::RegisterWaterTypes();
			Workspace = scene::InstallServices(Store);
			View.Lighting.Direct = {1.5f, 1.4f, 1.2f};
			View.Lighting.Direction = {0.3f, -0.7f, -0.6f};
			View.Lighting.Ambient = {0.35f, 0.38f, 0.45f};
			View.Camera.FieldOfViewRadians = 1.0f;
			View.Camera.FarPlane = 500.0f;
			test_support::WormholeSynchronousBake.Arm();
		}
		~DoorStage() {
			test_support::WormholeSynchronousBake.Disarm();
			test_support::RayDoorsOff.Disarm();
		}

		// A floor, and a wall of patches at its far end, turned to `facing` about the vertical.
		void Room(
			glm::vec3 at,
			float facing,
			core::Color3 one,
			core::Color3 other,
			float away = 5.0f,
			float patch = 1.0f
		) {
			const glm::quat turn = glm::angleAxis(facing, UP);
			Add(at + glm::vec3(0, -1.5f, 0),
				glm::angleAxis(-HALF_TURN / 2, glm::vec3(1, 0, 0)),
				{14, 14},
				{0.45f, 0.42f, 0.4f});
			for (int x = -4; x < 4; ++x)
				for (int y = -1; y < 5; ++y)
					Add(at + turn * glm::vec3((float(x) + 0.5f) * patch, float(y) * patch, -away),
						turn,
						glm::vec2(patch),
						((x + y) & 1) != 0 ? one : other);
		}

		scene::WormholeState &
		Pair(scene::WormholeShape shape, glm::vec3 size, core::CFrame a, core::CFrame b) {
			auto &light = View.Lighting;
			scene::WormholeState &pair = light.Wormholes[light.WormholeCount++];
			pair = {};
			pair.FrameA = a;
			pair.FrameB = b;
			pair.EntityA = 900 + 2 * light.WormholeCount;
			pair.EntityB = pair.EntityA + 1;
			pair.Size = {size.x, size.y, size.z};
			pair.Shape = shape;
			pair.Depth = 0.01f;
			pair.Softness = 0.01f;
			if (shape == scene::WormholeShape::Sphere) pair.Depth = 0.25f, pair.Softness = 0.2f;
			return pair;
		}

		void LookFrom(glm::vec3 at, float turned, float down = 0.0f) {
			View.CameraFrame = core::CFrame(
				{at.x, at.y, at.z}, glm::angleAxis(turned, UP) * glm::angleAxis(down, glm::vec3(1, 0, 0))
			);
		}

		// Still water of a strong colour.
		ecs::Entity Fill(glm::vec3 at, glm::vec3 size) {
			const ecs::Entity body = Store.CreateInstance(scene::WaterBodyClass(), "Water");
			auto *water = Store.GetMutable<scene::WaterBody>(body);
			water->Shape = scene::WaterShape::Rectangle;
			water->Size = {size.x, size.y, size.z};
			water->ShoreFade = 0.0f;
			Store.GetMutable<scene::Transform>(body)->Frame.Position = {at.x, at.y, at.z};
			Store.GetMutable<scene::WaterWaves>(body)->Model = scene::WaterWaveModel::Calm;
			auto *look = Store.GetMutable<scene::WaterAppearance>(body);
			look->Foam = look->Ripples = look->Caustics = look->WetShore = 0.0f;
			REQUIRE(Store.SetParent(body, Workspace));
			return body;
		}

		void AddMirror(glm::vec3 at, float turned, glm::vec2 size) {
			scene::DrawInstance &row = Add(at, glm::angleAxis(turned, UP), size, {0.95f, 0.95f, 0.95f});
			row.RoughnessMap = core::Name("stage.black");
			row.MetalnessMap = core::Name("stage.white");
			row.SpecularFactor = 1.0f;
		}

		RayScene &Rays() {
			return RaySceneFor(*RendererAccess::State(Fixture.Render), View, RayUse::Light);
		}
		RayDoors Held() {
			return RayDoorsOf(*RendererAccess::State(Fixture.Render), View);
		}

		HdrImage Settled(const std::string &name, int frames = 40) {
			++View.Slot;
			for (int frame = 0; frame < frames; ++frame) {
				SyncWater(Fixture.Render, Store, View.WorldName);
				Draw();
			}
			const HdrImage image = Capture("image-export");
			image.Save("door-" + name);
			return image;
		}
		HdrImage Truth(const std::string &name, uint32_t samples = 64, uint32_t bounces = 5) {
			SyncWater(Fixture.Render, Store, View.WorldName);
			HdrImage image = TracedTruth(*this, samples, bounces);
			image.Save("door-" + name + "-reference");
			return image;
		}
		HdrImage Drawn(const std::string &name) {
			Use(Raster());
			return Settled(name + "-raster", 12);
		}
	};
	core::CFrame Place(glm::vec3 at, float turned) {
		return core::CFrame({at.x, at.y, at.z}, glm::angleAxis(turned, UP));
	}

	HdrImage Mirrored(HdrImage image) {
		for (uint32_t y = 0; y < image.Height; ++y)
			std::reverse(
				image.Pixels.begin() + size_t(y) * image.Width,
				image.Pixels.begin() + size_t(y + 1) * image.Width
			);
		return image;
	}

	// A part of the picture, in pixels.
	struct Part {
		int Left, Top, Right, Bottom;
	};

	// The places in a part of a picture where a red patch meets a blue one.
	std::vector<glm::vec2> Seams(const HdrImage &image, Part part) {
		const auto redder = [&](int x, int y) {
			const glm::vec3 light =
				glm::clamp(image.At(uint32_t(x), uint32_t(y)), glm::vec3(0), glm::vec3(1));
			return std::pow(light.r, 1 / 2.2f) - std::pow(light.b, 1 / 2.2f);
		};
		std::vector<glm::vec2> seams;
		for (int y = part.Top; y < part.Bottom; ++y)
			for (int x = part.Left; x < part.Right; ++x)
				for (const glm::ivec2 step : {glm::ivec2(1, 0), glm::ivec2(0, 1)}) {
					const float here = redder(x, y), next = redder(x + step.x, y + step.y);
					if ((here > 0.0f) == (next > 0.0f)) continue;
					// A pixel further to both sides it is one colour and the other, so what stands
					// before a sky or a floor has no seam there.
					const float before = redder(x - step.x, y - step.y),
								after = redder(x + 2 * step.x, y + 2 * step.y);
					if (before * after > 0.0f || std::min(std::abs(before), std::abs(after)) < 0.15f)
						continue;
					seams.push_back(glm::vec2(x, y) + glm::vec2(step) * (here / (here - next)));
				}
		return seams;
	}

	// How many pixels the seams of one picture lie from the nearest ones of another. What has
	// no seams is as far off as can be.
	struct Slip {
		float Usual = 99.0f;
		// The part of them that is within a pixel.
		float Near = 0.0f;
		size_t Count = 0;
	};
	Slip SlipOf(const HdrImage &drawn, const HdrImage &seen, Part part) {
		const std::vector<glm::vec2> from = Seams(drawn, part);
		constexpr int ROUND = 8;
		const std::vector<glm::vec2> to =
			Seams(seen, {part.Left - ROUND, part.Top - ROUND, part.Right + ROUND, part.Bottom + ROUND});
		Slip slip;
		slip.Count = from.size();
		if (from.empty() || to.empty()) return slip;
		std::vector<float> away;
		for (const glm::vec2 &seam : from) {
			float nearest = 99.0f;
			for (const glm::vec2 &other : to)
				nearest = std::min(nearest, glm::distance(seam, other));
			away.push_back(nearest);
		}
		std::ranges::sort(away);
		slip.Usual = away[away.size() / 2];
		slip.Near = float(std::ranges::upper_bound(away, 1.0f) - away.begin()) / float(away.size());
		return slip;
	}

	constexpr std::array PRESETS{"Ray Traced Quality", "Path Traced"};
}

TEST_CASE(
	"rays see through a doorway and a ball what the rasteriser shows there",
	"[render][gpu][raytrace][portal][.]"
) {
	struct Mouth {
		const char *Name;
		scene::WormholeShape Shape;
		glm::vec3 Size;
		// Where its opening is in the picture, from the front and in the mirror.
		Part Front, Mirror;
	};
	// The rasteriser finds what a ball shows in a cube drawn at the far mouth. It is exact for things
	// nearer than three radii of its lens, as this wall is, but for their outline: the wall ends up
	// to four pixels early there. So what is measured is where its patches meet.
	const Mouth mouth = GENERATE(
		Mouth{
			"box", scene::WormholeShape::Box, {1.2f, 1.4f, 0.01f}, {164, 60, 308, 248}, {202, 110, 278, 208}
		},
		Mouth{
			"disc",
			scene::WormholeShape::Disc,
			{1.2f, 1.2f, 0.01f},
			{190, 100, 290, 200},
			{215, 125, 265, 175}
		},
		Mouth{
			"prism",
			scene::WormholeShape::Prism,
			{1.4f, 1.0f, 0.01f},
			{190, 130, 290, 180},
			{215, 140, 265, 170}
		},
		Mouth{
			"ball",
			scene::WormholeShape::Sphere,
			{1.5f, 1.0f, 1.0f},
			{160, 90, 330, 200},
			{190, 115, 290, 180}
		}
	);
	DoorStage stage;
	// A ball shows things small.
	const bool ball = mouth.Shape == scene::WormholeShape::Sphere;
	stage.Room({0, 1, 0}, 0.0f, {0.7f, 0.7f, 0.65f}, {0.5f, 0.55f, 0.6f}, 8.0f);
	stage.Room({100, 1, 0}, 0.9f, {0.85f, 0.25f, 0.1f}, {0.1f, 0.35f, 0.8f}, 3.5f, ball ? 2.0f : 1.0f);
	const std::string name = mouth.Name;
	stage.Pair(mouth.Shape, mouth.Size, Place({0, 1.2f, -4}, 0.2f), Place({100, 1.2f, 0}, 0.9f));

	const auto compare = [&](const std::string &scene, const HdrImage &drawn, Part part, float spared) {
		const HdrImage truth = stage.Truth(name + "-" + scene);
		const auto within = [&](uint32_t x, uint32_t y) {
			return int(x) >= part.Left && int(x) < part.Right && int(y) >= part.Top && int(y) < part.Bottom;
		};
		for (const char *preset : PRESETS) {
			stage.Use(FullSize(preset));
			const HdrImage seen = stage.Settled(name + "-" + scene + "-" + preset);
			CHECK(stage.Rays().Doors == 2);
			test_support::RayDoorsOff.Arm();
			const HdrImage before = stage.Settled(name + "-" + scene + "-before-" + preset);
			CHECK(stage.Rays().Doors == 0);
			test_support::RayDoorsOff.Disarm();
			const Slip slip = SlipOf(drawn, seen, part), old = SlipOf(drawn, before, part);
			const float error = DisplayError(seen, truth, within), was = DisplayError(before, truth, within);
			const Slip settled = SlipOf(truth, seen, part);
			UNSCOPED_INFO(
				name << " " << scene << " " << preset << ": " << slip.Count << " seams, " << slip.Usual
					 << " pixels from the rasteriser's and " << slip.Near << " of them within one, "
					 << settled.Usual << " and " << settled.Near << " from the reference's, " << old.Usual
					 << " without, off its light by " << error << ", was " << was
			);
			CHECK(slip.Count > 150);
			// The rasteriser's own seams run in whole pixels, up to 0.7 off at a corner, so not each
			// one can lie within a pixel in a mirror. Those of a ball that do not are at the wall's
			// outline, and the reference has as many.
			CHECK(slip.Usual < 0.6f);
			CHECK(slip.Near > 0.95f);
			CHECK(settled.Usual < 0.5f);
			CHECK(settled.Near > 0.97f);
			CHECK(old.Usual > 3.0f);
			CHECK(error < spared);
			CHECK(was > 3.0f * error);
		}
	};

	// The eye stands between a mirror and the mouth, and the rasteriser's where the mirror has it.
	stage.LookFrom({0, 1.2f, 4}, 0.0f);
	const HdrImage behind = Mirrored(stage.Drawn(name + "-behind"));
	stage.LookFrom({0, 1.2f, 0}, HALF_TURN);
	const size_t rows = stage.Rows.size();
	stage.AddMirror({0, 1.2f, 2}, HALF_TURN, {5, 3.4f});
	// The reference keeps even a perfect mirror a little rough, so all of its picture is softer.
	compare("mirror", behind, mouth.Mirror, 0.07f);
	stage.Rows.resize(rows);

	// Before the mouth stands a pane that bends and colours nothing. It has to stay before it.
	stage.LookFrom({0, 1.2f, 0}, 0.0f);
	const HdrImage direct = stage.Drawn(name + "-direct");
	AddGlass(stage, {0, 1.2f, -1}, glm::quat(1, 0, 0, 0), {3, 2.4f, 0.02f}, {1, 1, 1}, 1.0f)
		.IndexOfRefraction = 1.0f;
	compare("pane", direct, mouth.Front, 0.02f);
}

namespace {
	glm::vec3 Mean(const HdrImage &image, Part part) {
		glm::dvec3 sum(0.0);
		size_t count = 0;
		for (int y = part.Top; y < part.Bottom; ++y)
			for (int x = part.Left; x < part.Right; ++x, ++count)
				sum += glm::dvec3(image.At(uint32_t(x), uint32_t(y)));
		return glm::vec3(sum / double(count));
	}
	bool Sound(const HdrImage &image) {
		return std::ranges::all_of(image.Pixels, [](const glm::vec4 &light) {
			return std::isfinite(light.r + light.g + light.b) &&
				   glm::min(light.r, glm::min(light.g, light.b)) >= 0.0f;
		});
	}
	constexpr Part MIDDLE{200, 110, 280, 190};
}

TEST_CASE(
	"a ray through mouths ends, keeps its light and is in the water it comes out in",
	"[render][gpu][raytrace][portal][.]"
) {
	DoorStage stage;
	const auto apart = [&](const HdrImage &one, const HdrImage &other) { return DisplayError(one, other); };
	constexpr glm::vec3 DOOR(3, 2, 0.01f);

	SECTION("two doors that face each other") {
		// Whoever goes into the one comes out of the other and goes into the one again.
		stage.Pair(
			scene::WormholeShape::Box, {1.2f, 1.4f, 0.01f}, Place({0, 1.2f, -3}, 0), Place({0, 1.2f, 3}, 0)
		);
		stage.Add({0, -0.3f, 0}, UPWARDS, {8, 6}, {0.5f, 0.5f, 0.5f});
		stage.Add({-0.7f, 1.2f, -1.5f}, AHEAD, {0.2f, 3.0f}, {0.9f, 0.05f, 0.05f});
		stage.LookFrom({0, 1.2f, 0}, 0);
		const auto posts = [](const HdrImage &image) {
			const auto red = [&](uint32_t x) {
				const glm::vec3 light = image.At(x, HEIGHT / 2);
				return light.r > 3.0f * light.g && light.r > 0.01f;
			};
			int found = 0;
			for (uint32_t x = 1; x < WIDTH; ++x)
				found += red(x) && !red(x - 1);
			return found;
		};
		const HdrImage truth = stage.Truth("loop");
		CHECK(Sound(truth));
		CHECK(posts(truth) >= 3);
		AddGlass(stage, {0, 1.2f, -0.6f}, AHEAD, {2, 1.4f, 0.02f}, {1, 1, 1}, 1.0f).IndexOfRefraction = 1.0f;
		for (const char *preset : PRESETS) {
			stage.Use(FullSize(preset));
			const HdrImage seen = stage.Settled(std::string("loop-") + preset);
			INFO(preset << " shows " << posts(seen) << " posts");
			CHECK(Sound(seen));
			CHECK(posts(seen) >= 3);
		}
	}

	SECTION("an exit under water") {
		// An eye a hair before a door sees what one at the exit sees, the water round that one
		// included, and one further off sees no more water than from the exit on.
		stage.Room({0, 1, 0}, 0.0f, {0.7f, 0.7f, 0.65f}, {0.5f, 0.55f, 0.6f});
		stage.Room({100, 1, 0}, 0.0f, {0.8f, 0.5f, 0.3f}, {0.5f, 0.7f, 0.8f});
		stage.Pair(scene::WormholeShape::Box, DOOR, Place({0, 1.2f, -2}, 0), Place({100, 1.2f, 0}, 0));
		const auto look = [&](const std::string &name) {
			stage.LookFrom({100, 1.2f, 0}, 0);
			const HdrImage there = stage.Truth(name + "-there", 128);
			stage.LookFrom({0, 1.2f, -1.999f}, 0);
			const HdrImage near = stage.Truth(name + "-near", 128);
			stage.LookFrom({0, 1.2f, 0}, 0);
			const HdrImage far = stage.Truth(name + "-far", 128);
			const float error = apart(there, near);
			const glm::vec3 one = Mean(there, {230, 145, 250, 155}), other = Mean(far, {230, 145, 250, 155});
			UNSCOPED_INFO(
				name << ": " << error << " apart, " << one.r << " " << one.g << " " << one.b << " and "
					 << other.r << " " << other.g << " " << other.b
			);
			CHECK(error < 0.02f);
			CHECK(glm::distance(one, other) < 0.05f * glm::length(one));
			return there;
		};
		const HdrImage dry = look("dry");
		stage.Fill({100, 5, 0}, {30, 10, 30});
		const HdrImage wet = look("wet");
		CHECK(apart(dry, wet) > 0.1f);
		const HdrImage truth = stage.Truth("wet");
		AddGlass(stage, {0, 1.2f, -0.8f}, AHEAD, {2, 1.4f, 0.02f}, {1, 1, 1}, 1.0f).IndexOfRefraction = 1.0f;
		for (const char *preset : PRESETS) {
			stage.Use(FullSize(preset));
			const HdrImage seen = stage.Settled(std::string("wet-") + preset);
			const glm::vec3 one = Mean(truth, MIDDLE), other = Mean(seen, MIDDLE);
			UNSCOPED_INFO(
				preset << ": " << one.r << " " << one.g << " " << one.b << " and " << other.r << " "
					   << other.g << " " << other.b
			);
			CHECK(glm::distance(one, other) < 0.1f * glm::length(one));
		}
	}

	SECTION("an eye on the plane, a pane in it, and a pair that changes") {
		stage.Room({0, 1, 0}, 0.0f, {0.7f, 0.7f, 0.65f}, {0.5f, 0.55f, 0.6f});
		stage.Room({100, 1, 0}, 0.0f, {0.8f, 0.2f, 0.1f}, {0.2f, 0.3f, 0.8f});
		stage.Room({200, 1, 0}, 0.0f, {0.1f, 0.7f, 0.2f}, {0.8f, 0.7f, 0.1f});
		scene::WormholeState &pair =
			stage.Pair(scene::WormholeShape::Box, DOOR, Place({0, 1.2f, -2}, 0), Place({100, 1.2f, 0}, 0));
		stage.LookFrom({0, 1.2f, -2}, 0);
		CHECK(Sound(stage.Truth("on-the-plane", 16)));
		stage.LookFrom({0, 1.2f, 0}, 0);
		const HdrImage open = stage.Truth("open");
		// The one side of this pane is before the door, and the other nobody comes to.
		AddGlass(stage, {0, 1.2f, -2}, AHEAD, {4, 4, 0.02f}, {1, 1, 1}, 1.0f).IndexOfRefraction = 1.0f;
		CHECK(apart(stage.Truth("pane-in-it"), open) < 0.02f);
		stage.Rows.pop_back();

		AddGlass(stage, {0, 1.2f, -1}, AHEAD, {2, 1.6f, 0.02f}, {1, 1, 1}, 1.0f).IndexOfRefraction = 1.0f;
		stage.Use(FullSize("Path Traced"));
		const auto follows = [&](const std::string &name) {
			// The same slot, so that what it had gathered before the change has to go.
			for (int frame = 0; frame < 30; ++frame)
				stage.Draw();
			const HdrImage seen = stage.Capture("image-export");
			seen.Save("door-" + name);
			const float error = glm::distance(Mean(seen, MIDDLE), Mean(stage.Truth(name), MIDDLE));
			UNSCOPED_INFO(name << " is " << error << " off the reference");
			CHECK(error < 0.03f);
			return seen;
		};
		const HdrImage there = follows("stands");
		pair.FrameB = Place({200, 1.2f, 0}, 0);
		const HdrImage moved = follows("moved");
		CHECK(apart(there, moved) > 0.1f);
		pair.Size = {0.4f, 0.4f, 0.01f};
		CHECK(apart(moved, follows("smaller")) > 0.05f);
		// No snapshot has such a pair. Rays go by it all the same.
		pair.Size = {DOOR.x, std::numeric_limits<float>::quiet_NaN(), 0.01f};
		const HdrImage broken = stage.Truth("broken");
		stage.View.Lighting.WormholeCount = 0;
		CHECK(apart(broken, stage.Truth("gone")) < 0.01f);
		(void)follows("gone");
		CHECK(stage.Rays().Doors == 0);
	}

	for (const bool ball : {false, true})
		DYNAMIC_SECTION("a room that has its light through a " << (ball ? "ball" : "door")) {
			// Two rooms closed all round, one of them lit, with a door from the dark one into it.
			const auto box = [&](glm::vec3 at, core::Color3 colour) {
				constexpr float HALF = 2.5f, SIDE = 2 * HALF;
				for (int side = 0; side < 4; ++side) {
					const glm::quat turn = glm::angleAxis(HALF_TURN / 2 * float(side), UP);
					stage.Add(at + turn * glm::vec3(0, 0, -HALF), turn, {SIDE, SIDE}, colour);
				}
				stage.Add(at + glm::vec3(0, -HALF, 0), UPWARDS, {SIDE, SIDE}, colour);
				stage.Add(at + glm::vec3(0, HALF, 0), glm::inverse(UPWARDS), {SIDE, SIDE}, colour);
			};
			box({0, 0, 0}, {0.5f, 0.5f, 0.5f});
			box({100, 0, 0}, {0.5f, 0.35f, 0.2f});
			stage.View.Lighting.Direct = stage.View.Lighting.Ambient =
				stage.View.Lighting.OutdoorAmbient = {0, 0, 0};
			SceneLight lamp;
			lamp.Position = {100, 1.8f, -1};
			lamp.Range = 20.0f;
			lamp.Colour = {12, 12, 12};
			// The rasteriser's way of having a mouth light a room brightens what is lit already, so by
			// this one it shows if both ways were at work.
			SceneLight dim = lamp;
			dim.Position = {0, 2, 1.5f};
			dim.Colour = {0.15f, 0.15f, 0.15f};
			stage.Lights = {lamp, dim};
			if (ball)
				stage.Pair(
					scene::WormholeShape::Sphere, {1, 1, 1}, Place({0, 0, -1}, 0), Place({100, 0, 0.5f}, 0)
				);
			else
				stage.Pair(
					scene::WormholeShape::Box,
					{1.2f, 1.4f, 0.01f},
					Place({0, 0, -2.4f}, 0),
					Place({100, 0, 2.4f}, 0)
				);
			stage.LookFrom({0, 0, 2.3f}, 0, -0.35f);
			constexpr Part FLOOR{120, 220, 360, 290};
			const std::string name = ball ? "lit-ball-" : "lit-";
			const glm::vec3 truth = Mean(stage.Truth(name, 512, 12), FLOOR);
			for (const char *preset : PRESETS) {
				stage.Use(FullSize(preset));
				const glm::vec3 seen = Mean(stage.Settled(name + preset), FLOOR);
				test_support::RayDoorsOff.Arm();
				const glm::vec3 before = Mean(stage.Settled(name + "before-" + preset), FLOOR);
				test_support::RayDoorsOff.Disarm();
				UNSCOPED_INFO(
					preset << ": " << seen.r << " " << seen.g << " " << seen.b << " of " << truth.r << " "
						   << truth.g << " " << truth.b << ", was " << before.r << " " << before.g << " "
						   << before.b
				);
				CHECK(glm::distance(seen, truth) < 0.06f * glm::length(truth));
			}
		}

	SECTION("a door to another world") {
		const core::Name one("world:stage"), two("world:beyond");
		stage.View.WorldName = one;
		stage.Room({0, 1, 0}, 0.0f, {0.7f, 0.7f, 0.65f}, {0.5f, 0.55f, 0.6f});
		std::vector<scene::DrawInstance> near = std::move(stage.Rows);
		stage.Rows.clear();
		stage.Room({100, 1, 0}, 0.0f, {0.8f, 0.2f, 0.1f}, {0.2f, 0.3f, 0.8f}, 3.5f);
		const std::vector<scene::DrawInstance> far = std::move(stage.Rows);
		stage.Rows = std::move(near);
		scene::WormholeState &pair = stage.Pair(
			scene::WormholeShape::Box, {1.2f, 1.4f, 0.01f}, Place({0, 1.2f, -2}, 0), Place({100, 1.2f, 0}, 0)
		);
		pair.RemoteSide = 1;
		pair.RemoteWorld = two;
		stage.LookFrom({0, 1.2f, 0}, 0);
		scene::WormholeState back = pair;
		std::swap(back.FrameA, back.FrameB);
		std::swap(back.EntityA, back.EntityB);
		back.RemoteWorld = one;

		DoorwayPictures pictures;
		const std::array there{pair};
		const std::array here{back};
		const std::array worlds{DoorwayWorld{one, there}, DoorwayWorld{two, here}};
		DoorwayFrame frame;
		frame.Worlds = worlds;
		frame.Camera = stage.View.CameraFrame;
		frame.Lens = stage.View.Camera;
		frame.Width = WIDTH;
		frame.Height = HEIGHT;
		frame.Projection =
			scene::ResolveCamera(core::CFrame{}, stage.View.Camera, float(WIDTH) / float(HEIGHT)).Projection;
		const auto settle = [&](const std::string &name) {
			for (int drawn = 0; drawn < 24; ++drawn) {
				REQUIRE(pictures.Draw(stage.Fixture.Render, frame, [&](size_t, View &view) {
					view.World = 74;
					view.WorldName = two;
					view.Instances = far;
					view.OverrideLighting = true;
					view.Lighting = stage.View.Lighting;
					view.Lighting.Wormholes[0] = back;
					return DoorwayPictures::Bound{true, nullptr, 0.0};
				}) <= 1);
				stage.View.DoorwayPictures = pictures.In(one);
				stage.Draw();
			}
			HdrImage image = stage.Capture("image-export");
			image.Save("door-" + name);
			return image;
		};
		stage.Use(Raster());
		const HdrImage drawn = settle("beyond-raster");
		AddGlass(stage, {0, 1.2f, -1}, AHEAD, {2, 1.6f, 0.02f}, {1, 1, 1}, 1.0f).IndexOfRefraction = 1.0f;
		for (const char *preset : PRESETS) {
			++stage.View.Slot;
			stage.Use(FullSize(preset));
			const HdrImage seen = settle(std::string("beyond-") + preset);
			const Slip slip = SlipOf(drawn, seen, {170, 80, 310, 200});
			UNSCOPED_INFO(
				preset << " shows the other world " << slip.Usual << " pixels off, "
					   << glm::distance(Mean(seen, MIDDLE), Mean(drawn, MIDDLE)) << " apart"
			);
			CHECK(slip.Usual < 0.6f);
			CHECK(slip.Near > 0.95f);
			CHECK(glm::distance(Mean(seen, MIDDLE), Mean(drawn, MIDDLE)) < 0.05f);
		}
		stage.View.DoorwayPictures = {};
		pictures.Clear(stage.Fixture.Render);
	}
}

TEST_CASE(
	"a room past a doorway has the light that comes off its walls", "[render][gpu][raytrace][portal][.]"
) {
	// A closed room far off, which one bright panel on its ceiling lights. No more than a part of
	// what is seen of it has that light straight.
	DoorStage stage;
	stage.View.Lighting.Direct = stage.View.Lighting.Ambient = {0, 0, 0};
	stage.Room({0, 1, 0}, 0.0f, {0.7f, 0.7f, 0.65f}, {0.5f, 0.55f, 0.6f}, 8.0f);
	stage.Room({100, 1, 0}, 0.0f, {0.85f, 0.25f, 0.1f}, {0.1f, 0.35f, 0.8f}, 5.0f);
	const float turned = HALF_TURN / 2;
	for (const float side : {-1.0f, 1.0f})
		stage.Add(
			{100 + 3 * side, 1.5f, -2}, glm::angleAxis(-turned * side, UP), {10, 4}, {0.7f, 0.68f, 0.6f}
		);
	stage.Add({100, 3.2f, -2}, glm::angleAxis(turned, glm::vec3(1, 0, 0)), {8, 10}, {0.7f, 0.7f, 0.7f});
	stage.Add({100, 1.5f, 3}, glm::angleAxis(HALF_TURN, UP), {8, 5}, {0.7f, 0.7f, 0.7f});
	scene::DrawInstance &panel =
		stage.Add({100, 3.1f, -3}, glm::angleAxis(turned, glm::vec3(1, 0, 0)), {2, 1}, {0.1f, 0.1f, 0.1f});
	panel.EmissiveTint = {1.0f, 0.9f, 0.75f};
	panel.EmissiveStrength = 12.0f;
	stage.Pair(
		scene::WormholeShape::Box, {1.6f, 1.4f, 0.01f}, Place({0, 1.2f, -3}, 0), Place({100, 1.2f, 0}, 0)
	);
	stage.LookFrom({0.3f, 1.3f, 0}, 0);
	const auto within = [](uint32_t x, uint32_t y) { return x >= 175 && x < 285 && y >= 90 && y < 225; };
	const HdrImage truth = stage.Truth("room", 256, 6);

	const auto look = [&](const std::string &name, float most) {
		for (const char *preset : PRESETS) {
			stage.Use(FullSize(preset));
			const HdrImage seen = stage.Settled(name + "-" + preset);
			test_support::RayDoorsOff.Arm();
			const HdrImage before = stage.Settled(name + "-before-" + preset);
			test_support::RayDoorsOff.Disarm();
			const float error = DisplayError(seen, truth, within), was = DisplayError(before, truth, within);
			UNSCOPED_INFO(name << " " << preset << ": off its light by " << error << ", was " << was);
			CHECK(Sound(seen));
			CHECK(error < most);
			CHECK(was > 3.0f * error);
		}
	};
	look("room", 0.04f);
	// A pane that is not there to see takes nothing from it, nor does one beside the doorway.
	AddGlass(stage, {0.4f, 1.2f, -2}, AHEAD, {1, 3, 0.02f}, {1, 1, 1}, 1.0f).IndexOfRefraction = 1.0f;
	look("room-pane", 0.04f);
}

TEST_CASE("a room lit through a mouth has no blotches", "[render][gpu][raytrace][portal][.]") {
	// A closed room without a lamp. All of its light comes in at one mouth, from a bright room far off.
	const scene::WormholeShape shape = GENERATE(
		scene::WormholeShape::Box,
		scene::WormholeShape::Disc,
		scene::WormholeShape::Prism,
		scene::WormholeShape::Sphere
	);
	const bool ball = shape == scene::WormholeShape::Sphere;
	DoorStage stage;
	stage.View.Lighting.Direct = stage.View.Lighting.Ambient = {0, 0, 0};
	const float turned = HALF_TURN / 2;
	const auto closed = [&](glm::vec3 at, core::Color3 colour) {
		const auto side = [&](glm::vec3 off, glm::quat turn) { stage.Add(at + off, turn, {8, 8}, colour); };
		side({0, 0, -4}, AHEAD);
		side({0, 0, 4}, glm::angleAxis(HALF_TURN, UP));
		side({-4, 0, 0}, glm::angleAxis(turned, UP));
		side({4, 0, 0}, glm::angleAxis(-turned, UP));
		side({0, -4, 0}, glm::angleAxis(-turned, glm::vec3(1, 0, 0)));
		side({0, 4, 0}, glm::angleAxis(turned, glm::vec3(1, 0, 0)));
	};
	closed({0, 0, 0}, {0.7f, 0.7f, 0.7f});
	closed({100, 0, 0}, {0.8f, 0.6f, 0.5f});
	scene::DrawInstance &panel =
		stage.Add({100, 3.9f, 0}, glm::angleAxis(turned, glm::vec3(1, 0, 0)), {4, 4}, {0.1f, 0.1f, 0.1f});
	panel.EmissiveTint = {1.0f, 0.9f, 0.75f};
	panel.EmissiveStrength = 14.0f;
	// Beside the picture, so that all that is seen is what it lights.
	stage.Pair(
		shape,
		{1.2f, 1.2f, 0.01f},
		ball ? Place({2.7f, -2.2f, 2.7f}, 0.0f) : Place({3.9f, 0, 1}, -turned),
		Place({ball ? 100.0f : 103.9f, 0, 0}, turned)
	);
	stage.LookFrom({2, 0.5f, 2.5f}, 0.6f);
	const std::string name = "blotches-" + std::to_string(int(shape));
	// Between what it is and what it was with every ray sent by chance.
	const double most = shape == scene::WormholeShape::Disc	   ? 0.051
						: shape == scene::WormholeShape::Prism ? 0.067
						: ball								   ? 0.0375
															   : 0.0455;
	const HdrImage truth = stage.Truth(name, 256, 24);
	constexpr int FRAMES = 40;
	for (const char *preset : PRESETS) {
		stage.Use(FullSize(preset));
		const HdrImage seen = stage.Settled(name + "-" + preset, FRAMES);
		// How far patches of 8 pixels are off by more than the ones around them. Finer noise is
		// not a blotch, and what a whole corner is off by is none either.
		constexpr int PATCH = 8, ACROSS = int(WIDTH) / PATCH, DOWN = int(HEIGHT) / PATCH, ROUND = 2;
		std::vector<glm::vec3> off;
		double light = 0.0;
		for (int y = 0; y < DOWN; ++y)
			for (int x = 0; x < ACROSS; ++x) {
				const Part patch{x * PATCH, y * PATCH, (x + 1) * PATCH, (y + 1) * PATCH};
				const glm::vec3 there = Mean(truth, patch);
				off.push_back(Mean(seen, patch) - there);
				light += double(glm::length(there));
			}
		double spots = 0.0;
		for (int y = 0; y < DOWN; ++y)
			for (int x = 0; x < ACROSS; ++x) {
				glm::vec3 around{0.0f};
				int count = 0;
				for (int row = std::max(y - ROUND, 0); row <= std::min(y + ROUND, DOWN - 1); ++row)
					for (int at = std::max(x - ROUND, 0); at <= std::min(x + ROUND, ACROSS - 1);
						 ++at, ++count)
						around += off[size_t(row * ACROSS + at)];
				spots += double(glm::distance(off[size_t(y * ACROSS + x)], around / float(count)));
			}
		const double share = spots / light;
		// Light that has gone round the room many times takes longer to come.
		for (int frame = 0; frame < 200; ++frame)
			stage.Draw();
		const Part all{0, 0, int(WIDTH), int(HEIGHT)};
		const double whole = double(glm::length(Mean(stage.Capture("image-export"), all))) /
							 double(glm::length(Mean(truth, all)));
		UNSCOPED_INFO(
			name << " " << preset << " after " << FRAMES << " frames: blotches are " << share
				 << " of the light, all of it is later " << whole << " of the true light"
		);
		CHECK(share < most);
		CHECK(std::abs(whole - 1.0) < 0.1);
	}
}

TEST_CASE("glass in the world leaves a ball's far side whole", "[render][gpu][wormhole][portal][.]") {
	DoorStage stage;
	stage.Room({0, 1, 0}, 0.0f, {0.7f, 0.7f, 0.65f}, {0.5f, 0.55f, 0.6f}, 8.0f);
	stage.Room({100, 1, 0}, 0.0f, {0.85f, 0.25f, 0.1f}, {0.1f, 0.35f, 0.8f}, 3.5f);
	stage.Pair(scene::WormholeShape::Sphere, {1.5f, 1, 1}, Place({0, 1.2f, -4}, 0), Place({100, 1.2f, 0}, 0));
	stage.LookFrom({0, 1.2f, 0}, 0);
	const HdrImage clear = stage.Drawn("ball-clear");
	// Beside the far mouth, where the picture does not show it.
	AddGlass(stage, {104, 1.2f, 0}, AHEAD, {1, 1, 0.5f}, {0.3f, 0.9f, 0.4f}, 0.5f);
	const HdrImage beside = stage.Drawn("ball-glass-beside");
	const auto inside = [](uint32_t x, uint32_t y) { return x >= 200 && x < 280 && y >= 110 && y < 200; };
	CHECK(DisplayError(clear, beside, inside) < 0.02f);
}

TEST_CASE("rays go through the largest few sound pairs", "[render][raytrace][portal]") {
	std::vector<scene::WormholeState> pairs;
	const auto add = [&](scene::WormholeShape shape, glm::vec3 size, float away) -> scene::WormholeState & {
		scene::WormholeState &pair = pairs.emplace_back();
		pair.Shape = shape;
		pair.Size = {size.x, size.y, size.z};
		pair.Depth = pair.Softness = 0.01f;
		pair.FrameA = Place({0, 0, -away}, 0);
		pair.FrameB = Place({500, 0, 0}, 0);
		return pair;
	};
	RayBends bends;
	const auto held = [&] { return PackRayDoors(pairs, glm::vec3(0), bends); };
	CHECK(held().Counts == glm::uvec4(0));

	// Shapes that only a march knows, and numbers nothing can be made of.
	add(scene::WormholeShape::Torus, {2, 0.5f, 1}, 3);
	add(scene::WormholeShape::Cylinder, {1, 2, 1}, 3);
	add(scene::WormholeShape::Box, {1, 1, 1}, 3);
	constexpr float NOTHING = std::numeric_limits<float>::quiet_NaN(),
					ENDLESS = std::numeric_limits<float>::infinity();
	add(scene::WormholeShape::Box, {NOTHING, 1, 0.01f}, 3);
	add(scene::WormholeShape::Disc, {ENDLESS, 1, 0.01f}, 3);
	add(scene::WormholeShape::Disc, {1, 1, 0.01f}, NOTHING);
	add(scene::WormholeShape::Disc, {1, 1, 0.01f}, ENDLESS);
	add(scene::WormholeShape::Sphere, {1, 1, 1}, 3).Softness = NOTHING;
	add(scene::WormholeShape::Sphere, {1, 1, 1}, 3).LensRadius = ENDLESS;
	CHECK(held().Counts == glm::uvec4(0));

	// Six that are sound, further off each. The last is so large that it goes before all.
	pairs.clear();
	add(scene::WormholeShape::Disc, {1, 1, 0.01f}, 10);
	add(scene::WormholeShape::Box, {1, 1, 0.01f}, 12);
	add(scene::WormholeShape::Sphere, {1, 1, 1}, 14);
	add(scene::WormholeShape::Prism, {1, 1, 0.01f}, 30);
	add(scene::WormholeShape::Disc, {1, 1, 0.01f}, 90);
	add(scene::WormholeShape::Disc, {30, 1, 0.01f}, 40);
	RayDoors doors = held();
	CHECK(doors.Counts.x == 2 * MOST_RAY_PAIRS);
	CHECK(doors.Counts.y == 0b100111u);
	CHECK((doors.Counts.w & 255u) == 5);
	const uint64_t before = RayDoorKey(doors);
	CHECK(RayDoorKey(held()) == before);
	pairs[1].FrameB = Place({500, 0, 1}, 0);
	CHECK(RayDoorKey(held()) != before);

	// A size of nothing is read as the least there is, and packs sound rows.
	pairs.clear();
	add(scene::WormholeShape::Disc, {0, 0, 0}, 3);
	add(scene::WormholeShape::Sphere, {0, 0, 0}, 3);
	add(scene::WormholeShape::Sphere, {-1, 0, 0}, 3);
	doors = held();
	for (uint32_t index = 0; index < doors.Counts.x; ++index)
		CHECK(std::isfinite(glm::dot(doors.Mouths[index].Shape, glm::vec4(1))));

	// The way through one with a far world is marked on the side it is on.
	pairs.clear();
	add(scene::WormholeShape::Disc, {1, 1, 0.01f}, 3).RemoteSide = 1;
	doors = held();
	REQUIRE(doors.Counts.x == 2);
	CHECK(doors.Mouths[0].Shape.x < 0.0f);
	CHECK(doors.Mouths[1].Shape.x > 0.0f);
}
