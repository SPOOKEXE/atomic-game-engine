// What an upscaled frame does to water that moves by itself: the ripples it keeps, how
// still it holds water that does not move, and the motion `water-motion` gives it.

#include "../StageFixture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.water-upscale")
TEST_DEPENDS("engine.render.water")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// As fine as a picture of 1280 by 720, of which this is the middle.
	constexpr uint32_t WIDTH = 360, HEIGHT = 720;
	// The frame of the sea every look ends at. Its waves count for more than the mark does, so
	// two looks are only to be compared at one moment of it.
	constexpr int END = 40;

	// The luma a screen shows less that of the pixels round it: only what is finer than
	// about four pixels is left. Rows under the horizon alone.
	std::vector<float> FineDetail(const HdrImage &image) {
		std::vector<float> luma(size_t(image.Width) * image.Height);
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				luma[size_t(y) * image.Width + x] = std::pow(
					std::clamp(glm::dot(image.At(x, y), glm::vec3(0.2126f, 0.7152f, 0.0722f)), 0.0f, 1.0f),
					1.0f / 2.2f
				);
		std::vector<float> fine;
		for (uint32_t y = image.Height * 6 / 10; y + 2 < image.Height; ++y)
			for (uint32_t x = 2; x + 2 < image.Width; ++x) {
				float round = 0.0f;
				for (int down = -2; down <= 2; ++down)
					for (int right = -2; right <= 2; ++right)
						round += luma[size_t(int(y) + down) * image.Width + size_t(int(x) + right)];
				fine.push_back(luma[size_t(y) * image.Width + x] - round / 25.0f);
			}
		return fine;
	}

	double Product(const std::vector<float> &a, const std::vector<float> &b) {
		double sum = 0.0;
		for (size_t index = 0; index < a.size(); ++index)
			sum += double(a[index]) * double(b[index]);
		return sum;
	}

	struct Lake {
		// Past those of the small pictures.
		static constexpr size_t LARGE_SLOT = 20;

		Stage Shown{WIDTH, HEIGHT};
		ecs::Store Store{"water-upscale"};
		ecs::Entity Body;
		uint32_t Ticks = 0;
		double Seconds = 0.0;

		// @param side  Metres of the lake each way. One of 16 has a quarter of the triangles.
		Lake(float wind, float swell, float side = 800.0f) {
			scene::RegisterSceneClasses();
			water::RegisterWaterTypes();
			Body = Store.CreateInstance(scene::WaterBodyClass(), "Lake");
			auto *body = Store.GetMutable<scene::WaterBody>(Body);
			body->Shape = scene::WaterShape::Rectangle;
			body->Size = {side, 20, side};
			Blow(wind, swell);
			REQUIRE(Store.SetParent(Body, scene::InstallServices(Store)));
			View &view = Shown.View;
			view.CameraFrame = core::CFrame::LookAt({0, 2.5f, 0}, {0, 0.6f, -10});
			view.Camera.FieldOfViewRadians = 1.2f;
			view.Camera.FarPlane = 1000;
			view.Lighting.Direct = {1.6f, 1.5f, 1.3f};
			view.Lighting.Direction = core::Vector3{0.4f, -0.6f, 0.7f}.Unit();
			view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};
		}

		// @param wind  Metres a second.
		// @param swell Kilometres of open water it blew over, or 0 for ripples alone.
		void Blow(float wind, float swell) {
			scene::WaterWaves waves;
			waves.Model = scene::WaterWaveModel::WindSea;
			waves.WindSpeed = wind;
			waves.Fetch = swell > 0.0f ? swell : 0.01f;
			waves.Length = swell > 0.0f ? 12.0f : 2000.0f;
			if (swell > 0.0f) waves.Count = 16;
			Store.Set(Body, waves);
		}

		// Turns the clock to `frame`, so that the next step is the one after it.
		void Turn(int frame) {
			auto &time = *Store.ResourceMutable<ecs::WorldTime>();
			time.Tick = uint64_t(frame);
			time.Elapsed = frame / 60.0;
			Ticks = 0;
		}

		// Moves the water on by one frame of 60 in a second, or leaves it as it is.
		void Step(bool moves) {
			if (moves || Ticks == 0) {
				Store.AdvanceTick(1.0f / 60.0f);
				Store.SetFrame(0, 1);
				++Ticks;
			}
			SyncWater(Shown.Fixture.Render, Store, Shown.View.WorldName);
		}

		// The same moment drawn at the full size.
		HdrImage Large() {
			const auto slot = std::exchange(Shown.View.Slot, LARGE_SLOT);
			Shown.View.Pipeline = core::Name("large");
			Shown.Use(Raster());
			const HdrImage large = Shown.Capture("image-export");
			Shown.View.Slot = slot;
			Shown.View.Pipeline = core::Name("stage");
			return large;
		}
	};

	// `Raster Upscaled` at half size, or the same without its water mark.
	std::string Small(const char *method, bool mark) {
		std::string text = Preset(
			"Raster Upscaled",
			std::string("set \"method\" \"") + method +
				"\" \"upscale\"\nset \"scale\" \"0.5\" \"upscale\"\nset \"sharpness\" \"0\" \"upscale\"\n"
		);
		if (mark) return text;
		const std::string_view line = "reads \"water-mark\" \"mark\"\n";
		const size_t at = text.find(line, text.find("node \"upscale\""));
		REQUIRE(at != std::string::npos);
		return text.erase(at, line.size());
	}
}

TEST_CASE(
	"an upscaler keeps the ripples of moving water and is still over still water",
	"[render][gpu][water][upscale][.]"
) {
	struct Seen {
		// How much of the fine detail of the picture drawn large is there and in its place.
		double Share = 0.0;
		// How far it is from that picture, and from itself a frame later.
		float Error = 0.0f, Flicker = 0.0f;
	};
	// The rows looked at see the water up to eight metres off.
	Lake lake(6.0f, 0.0f, 16.0f);
	const auto look = [&](const char *method, bool mark, bool moves) {
		// A slot of its own remembers nothing of the look before.
		++lake.Shown.View.Slot;
		lake.Shown.Use(Small(method, mark));
		// FSR 1 has no history, water at rest soon has all of it, and marked water lets go of
		// it. Without the mark it takes 40 frames to go bad.
		const int frames = std::string_view(method) == "fsr1" ? 2 : !moves ? 12 : mark ? 16 : END;
		lake.Turn(END - frames);
		for (int frame = 0; frame < frames; ++frame) {
			lake.Step(moves);
			REQUIRE(lake.Shown.Draw().Submitted);
		}
		lake.Step(moves);
		const HdrImage image = lake.Shown.Capture("image-export"), truth = lake.Large();
		image.Save(
			std::string("ripples-") + method + (mark ? "-marked" : "") + (moves ? "-moving" : "-still")
		);
		truth.Save(std::string("ripples-large") + (moves ? "-moving" : "-still"));
		const std::vector<float> kept = FineDetail(image), fine = FineDetail(truth);
		Seen seen{Product(kept, fine) / Product(fine, fine), DisplayError(image, truth)};
		if (!moves) {
			lake.Step(false);
			seen.Flicker = DisplayError(lake.Shown.Capture("image-export"), image);
		}
		return seen;
	};
	// Ripples alone, and then ripples on a swell. Water at rest is the same to an upscaler
	// whatever its waves are, so it is looked at once.
	for (const bool swell : {false, true}) {
		INFO((swell ? "a swell" : "ripples alone"));
		if (swell) lake.Blow(8.0f, 5.0f);
		const Seen spatial = look("fsr1", true, true);
		Seen marked[2];
		for (const char *const method : {"fsr2", "temporal"}) {
			INFO(method);
			const Seen plain = look(method, false, true), moving = look(method, true, true);
			INFO("in place " << spatial.Share << " by fsr1, " << plain.Share << ", marked " << moving.Share);
			INFO("error " << plain.Error << ", marked " << moving.Error);
			// A history of water that has moved on is noise: next to none of it is in place.
			CHECK(moving.Share > 0.7 * spatial.Share);
			CHECK(moving.Share > 4.0 * plain.Share);
			CHECK(moving.Error < 0.8f * plain.Error);
			marked[method[0] == 't'] = moving;
			if (!swell) continue;
			const Seen still = look(method, true, false), unmarked = look(method, false, false);
			INFO("flicker " << unmarked.Flicker << ", marked " << still.Flicker);
			CHECK(still.Flicker <= unmarked.Flicker);
			CHECK(still.Flicker < 0.001f);
			CHECK(still.Share == unmarked.Share);
		}
		// So from a picture 540 lines high. At 360 it keeps 3 to 7 percent less than FSR 2.
		CHECK(marked[1].Share > marked[0].Share);
	}
}

TEST_CASE("an upscaler hears of foam that floats on over a lake", "[render][gpu][water][upscale][.]") {
	Lake lake(0.0f, 0.0f);
	Stage &stage = lake.Shown;
	stage.View.CameraFrame = core::CFrame::LookAt({0, 5, 0}, {0, 0, -10});
	stage.Use(Preset("Raster Upscaled", "") + ExportNode("mark-export", "water-mark"));
	// The mean mark of the water about ten metres off.
	const auto marked = [&](const char *name) {
		for (int frame = 0; frame < 4; ++frame) {
			lake.Step(true);
			REQUIRE(stage.Draw().Submitted);
		}
		lake.Step(true);
		const HdrImage image = stage.Capture("mark-export");
		image.Save(name);
		double sum = 0.0;
		size_t count = 0;
		for (uint32_t y = image.Height * 45 / 100; y < image.Height * 55 / 100; ++y)
			for (uint32_t x = image.Width * 45 / 100; x < image.Width * 55 / 100; ++x, ++count)
				sum += double(image.At(x, y).r);
		return sum / double(count);
	};
	const double calm = marked("mark-calm");
	// A fall whose foot is five metres further off, and whose water runs on over the lake to the eye.
	const ecs::Entity river = lake.Store.CreateInstance(scene::WaterBodyClass(), "River");
	lake.Store.GetMutable<scene::WaterBody>(river)->Shape = scene::WaterShape::River;
	REQUIRE(lake.Store.SetParent(river, lake.Store.ParentOf(lake.Body)));
	for (const core::Vector3 &place :
		 {core::Vector3{0, 6.01f, -30},
		  core::Vector3{0, 6, -16},
		  core::Vector3{0, 0.1f, -15},
		  core::Vector3{0, 0.09f, -11},
		  core::Vector3{0, 0.08f, -4}}) {
		const ecs::Entity point = lake.Store.CreateInstance(scene::WaterPointClass(), "Point");
		lake.Store.GetMutable<scene::Transform>(point)->Frame.Position = place;
		auto *shape = lake.Store.GetMutable<scene::WaterPoint>(point);
		shape->Width = 6;
		shape->Depth = 0.5f;
		REQUIRE(lake.Store.SetParent(point, river));
	}
	const double foam = marked("mark-foam");
	CAPTURE(calm, foam);
	CHECK(calm < 0.02);
	CHECK(foam > 0.1);
}

TEST_CASE("an upscaler hears how water moves", "[render][gpu][water][upscale][.]") {
	const char *const name = GENERATE("Raster Upscaled", "Ray Traced Performance", "Path Traced");
	INFO(name);
	Lake lake(8.0f, 5.0f);
	Stage &stage = lake.Shown;
	// A bed under the lake that goes by itself, whose motion the water hides.
	stage.Add({0, -3, -12}, UPWARDS, {60, 30}, {0.4f, 0.35f, 0.3f});
	stage.View.CameraFrame = core::CFrame::LookAt({0, 5, 0}, {0, 0, -10});
	stage.Use(
		Preset(name, "set \"scale\" \"0.5\" \"upscale\"\n") + ExportNode("mark-export", "water-mark") +
		ExportNode("velocity-export", "velocity")
	);
	const auto draw = [&](bool moves, const char *node) {
		stage.Rows[0].Frame.Position.X += 0.05f;
		lake.Step(moves);
		return stage.Capture(node);
	};
	for (int frame = 0; frame < 4; ++frame)
		draw(true, "velocity-export");

	// How far off the vectors are together, as a share of the motion.
	float off = 0.0f;
	// How far the water in a pixel went, by the waves bodies float on and the two cameras.
	const auto farthest = [&](const HdrImage &found, const core::CFrame &before, float seconds, float &most) {
		double wrong = 0.0, all = 0.0;
		const double clock = water::WaterSeconds(lake.Store);
		const water::WaterField field = water::CompileWater(lake.Store, clock);
		const water::WaterField last = water::CompileWater(lake.Store, clock - double(seconds));
		const float tangent = std::tan(stage.View.Camera.FieldOfViewRadians / 2);
		const float aspect = float(found.Width) / float(found.Height);
		const auto shown = [&](const core::CFrame &camera, const core::Vector3 &place) {
			const core::Vector3 at = camera.PointToObjectSpace(place);
			return glm::vec2(at.X / (tangent * aspect), -at.Y / tangent) / (-at.Z) * 0.5f + 0.5f;
		};
		const core::CFrame &camera = stage.View.CameraFrame;
		float worst = 0.0f;
		most = 0.0f;
		size_t asked = 0;
		for (uint32_t y = found.Height / 2; y < found.Height; y += 9)
			for (uint32_t x = 4; x < found.Width; x += 23) {
				const float right = ((float(x) + 0.5f) / float(found.Width) * 2 - 1) * tangent * aspect;
				const float up = (1 - (float(y) + 0.5f) / float(found.Height) * 2) * tangent;
				const core::Vector3 ray = camera.VectorToWorldSpace({right, up, -1});
				// Down the ray to the first wave.
				float near = 0.0f, far = 0.0f;
				std::optional<water::WaterSample> water;
				for (;; far += 0.05f) {
					REQUIRE(far < 200.0f);
					const core::Vector3 place = camera.Position + ray * far;
					water = field.At(place);
					if (water && place.Y <= water->Height) break;
					near = far;
				}
				for (int turn = 0; turn < 16; ++turn) {
					const float middle = (near + far) / 2;
					const core::Vector3 place = camera.Position + ray * middle;
					(place.Y <= field.At(place)->Height ? far : near) = middle;
				}
				core::Vector3 place = camera.Position + ray * far;
				place.Y = field.At(place)->Height;
				// Ripples stay where they are on the map and go up and down with the waves.
				const core::Vector3 was{place.X, last.At(place)->Height, place.Z};
				const glm::vec2 size(found.Width, found.Height);
				const glm::vec2 expected = (shown(camera, place) - shown(before, was)) * size;
				most = std::max(most, glm::length(expected));
				const glm::vec2 apart = glm::vec2(found.At(x, y)) * size - expected;
				worst = std::max(worst, glm::length(apart));
				wrong += double(glm::dot(apart, apart));
				all += double(glm::dot(expected, expected));
				++asked;
			}
		REQUIRE(asked > 100);
		off = float(std::sqrt(wrong / all));
		return worst;
	};

	// Under a still camera a crest reads the motion of its wave.
	const core::CFrame still = stage.View.CameraFrame;
	float most = 0.0f;
	float worst = farthest(draw(true, "velocity-export"), still, 1.0f / 60, most);
	INFO("still camera: off by " << worst << " of " << most << " pixels, " << off << " in all");
	// A drawn pixel sits up to half of itself off its middle, where the wave is a little on.
	CHECK(most > 0.1f);
	CHECK(worst < 0.3f * most);
	CHECK(off < 0.15f);
	// With the clock stopped it reads the camera alone, and its history is all worth keeping.
	stage.View.CameraFrame.Position.X += 0.1f;
	worst = farthest(draw(false, "velocity-export"), still, 0.0f, most);
	INFO(
		"clock stopped, camera moving: off by " << worst << " of " << most << " pixels, " << off << " in all"
	);
	CHECK(most > 1.0f);
	CHECK(worst < 0.05f * most);
	const auto marked = [&](bool moves) {
		const HdrImage mark = draw(moves, "mark-export");
		double sum = 0.0;
		for (uint32_t y = mark.Height / 2; y < mark.Height; ++y)
			for (uint32_t x = 0; x < mark.Width; ++x)
				sum += double(mark.At(x, y).x);
		return sum / double(mark.Width) / double(mark.Height - mark.Height / 2);
	};
	CHECK(marked(false) == 0.0);
	const double windy = marked(true);
	INFO("marked in wind " << windy);
	CHECK(windy > 0.5);

	// A mirror has nothing to mark, and a world whose water has gone keeps no old mark.
	auto *waves = lake.Store.GetMutable<scene::WaterWaves>(lake.Body);
	waves->Model = scene::WaterWaveModel::Calm;
	CHECK(marked(true) == 0.0);
	waves->Model = scene::WaterWaveModel::WindSea;
	CHECK(marked(true) > 0.5);
	lake.Store.DestroyInstance(lake.Body);
	CHECK(marked(true) == 0.0);
}
