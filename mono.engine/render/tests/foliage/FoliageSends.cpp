// How plants reach the device: a field of many small patches arrives in a few copies, and
// each patch ends where it belongs, also when it takes the place of one that left.

#include "../StageFixture.hpp"
#include "FoliageShapes.hpp"

#include <engine/core/GpuTraffic.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.foliagesends")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// A floor seen from above, and a field of small posts on it that stand still.
	struct Planted {
		Stage Scene{320, 200};
		ecs::Store Store{"foliage-sends"};
		ecs::Entity Field;
		std::vector<FoliageFieldView> Views;

		Planted() {
			FoliageShape post;
			post.Box({-0.2f, 0.0f, -0.3f}, {0.2f, 1.0f, 0.3f}, {0.2f, 0.6f, 0.1f});
			post.Mesh.ComputeBounds();
			REQUIRE(Scene.Fixture.Render.AddMesh(core::Name("sends.post"), post.Mesh));
			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			const ecs::Entity species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Post");
			Store.SetParent(species, Field);
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(species);
			look.Meshes[0] = core::Name("sends.post");
			look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
			Scene.View.Lighting.Ambient = Scene.View.Lighting.OutdoorAmbient = {0.7f, 0.7f, 0.7f};
			Scene.View.CameraFrame = core::CFrame::LookAt({0.0f, 30.0f, 12.0f}, {});
			Scene.Add({0, 0, 0}, UPWARDS, {90, 90}, {0.5f, 0.45f, 0.4f});
			Scene.Use(Raster());
		}

		// Shows these patches and tells in how many copies plants and their tables came.
		uint32_t Show(std::vector<scene::FoliageBatch> patches) {
			Store.GetMutable<scene::FoliageField>(Field)->Batches = std::move(patches);
			CollectFoliage(Store, Views);
			Scene.View.Foliage = Views;
			const core::GpuTrafficFrame sent = Sent();
			REQUIRE(sent.Uploads > 0);
			return sent.Uploads;
		}

		// Draws a frame and tells what plants and their tables took to send in it.
		core::GpuTrafficFrame Sent() {
			core::GpuTraffic::Reset();
			core::GpuTraffic::SetEnabled(true);
			Scene.Draw();
			core::GpuTraffic::EndFrame();
			core::GpuTrafficSample sample;
			core::GpuTraffic::Read(sample);
			core::GpuTraffic::SetEnabled(false);
			const auto plants = std::ranges::find(sample.Sources, "foliage", &core::GpuTrafficSource::Name);
			return plants != sample.Sources.end() ? plants->Total : core::GpuTrafficFrame{};
		}
	};

	// Some posts round one place of a square of `SIDE` by `SIDE`.
	constexpr int SIDE = 40;
	scene::FoliageBatch Patch(int place, int posts, float turn) {
		std::vector<scene::FoliageInstance> plants;
		for (int post = 0; post < posts; ++post) {
			core::CFrame frame = core::CFrame::Angles(0.0f, turn + float(post), 0.0f);
			frame.Position = {
				float(place % SIDE - SIDE / 2) * 1.4f + 0.45f * float(post),
				0.0f,
				float(place / SIDE - SIDE / 2)
			};
			plants.push_back(scene::MakeFoliageInstance(frame, 0.8f));
		}
		return scene::MakeFoliageBatch(core::Name("Post"), std::move(plants));
	}
}

TEST_CASE("a field of small patches comes in a few copies and each to its place", "[render][foliage][gpu]") {
	// The tables of the camera's plants and of each sun map's come with them.
	constexpr uint32_t FEW = 40;
	std::vector<scene::FoliageBatch> patches;
	for (int place = 0; place < SIDE * SIDE; ++place)
		patches.push_back(Patch(place, 1 + place % 3, 0.1f * float(place)));
	Planted walked;
	const uint32_t whole = walked.Show(patches);
	INFO(patches.size() << " patches came in " << whole << " copies");
	CHECK(whole < FEW);
	const HdrImage begun = walked.Scene.Capture("image-export");

	// Every third patch leaves twice, and others of other sizes come. What comes is taken in
	// before what leaves is let go, so the second time it finds the holes of the first.
	uint32_t changed = 0;
	for (int round = 0; round < 2; ++round) {
		for (int place = round; place < SIDE * SIDE; place += 3)
			patches[size_t(place)] = Patch(place, 1 + place % 2, 0.7f + 0.1f * float(place));
		changed = walked.Show(patches);
	}
	INFO("those in the holes came in " << changed << " copies");
	CHECK(changed > FEW);
	const HdrImage holes = walked.Scene.Capture("image-export");
	holes.Save("foliage-sends");
	Planted fresh;
	CHECK(fresh.Show(patches) < FEW);
	const HdrImage straight = fresh.Scene.Capture("image-export");
	CHECK(DisplayError(holes, straight) < 0.002f);
	CHECK(DisplayError(holes, begun) > 0.02f);
}

TEST_CASE("plants that stay send nothing, wherever the camera looks", "[render][foliage][gpu]") {
	std::vector<scene::FoliageBatch> patches;
	for (int place = 0; place < SIDE * SIDE; ++place)
		patches.push_back(Patch(place, 1 + place % 3, 0.1f * float(place)));
	Planted walked;
	const auto look = [](Planted &planted, float x, float turn) {
		planted.Scene.View.CameraFrame =
			core::CFrame::LookAt({x, 3.0f, 0.0f}, {x + 10.0f * std::sin(turn), 0.0f, 10.0f * std::cos(turn)});
	};
	look(walked, 0.0f, 0.0f);
	(void)walked.Show(patches);
	// The maps the sun keeps and a crown's own light settle in the first frames.
	for (int frame = 0; frame < 4; ++frame)
		walked.Scene.Draw();

	const auto quiet = [&](const char *when) {
		const core::GpuTrafficFrame sent = walked.Sent();
		INFO(when << ": " << sent.UploadBytes << " bytes in " << sent.Uploads << " copies");
		CHECK(sent.Uploads == 0);
	};
	quiet("standing still");
	// Turning all the way round, with a step at a time.
	for (int step = 1; step <= 8; ++step) {
		look(walked, 0.2f * float(step), 0.8f * float(step));
		quiet("turning");
	}
	// Tables that are kept show what tables made for the place do.
	look(walked, 3.0f, 2.3f);
	const HdrImage kept = walked.Scene.Capture("image-export");
	Planted fresh;
	look(fresh, 3.0f, 2.3f);
	(void)fresh.Show(patches);
	CHECK(DisplayError(kept, fresh.Scene.Capture("image-export")) < 0.002f);

	// Far enough off, other levels may be wanted, and the plants themselves stay.
	look(walked, 12.0f, 2.3f);
	CHECK(walked.Sent().Uploads < 12);
	quiet("having walked on");
	// Another plant is sent with the tables it is in.
	patches[0] = Patch(0, 2, 1.0f);
	CHECK(walked.Show(patches) > 0);
	walked.Scene.Draw();
	quiet("after a change");
}
