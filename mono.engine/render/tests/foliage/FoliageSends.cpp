// How plants reach the device: a field of many small patches arrives in a few copies, and
// each patch ends where it belongs, also when it takes the place of one that left. What stays
// is not sent again, and a field that changes sends and has looked through itself alone.

#include "../PictureScenes.hpp"
#include "../StageFixture.hpp"
#include "FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "foliage/FoliageDevice.hpp"

#include <engine/core/GpuTraffic.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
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
			Bring(Field, "Post");
			Scene.View.Lighting.Ambient = Scene.View.Lighting.OutdoorAmbient = {0.7f, 0.7f, 0.7f};
			Scene.View.CameraFrame = core::CFrame::LookAt({0.0f, 30.0f, 12.0f}, {});
			Scene.Add({0, 0, 0}, UPWARDS, {90, 90}, {0.5f, 0.45f, 0.4f});
			Scene.Use(Raster());
		}

		// Gives a field a species of this name.
		void Bring(ecs::Entity field, const char *name) {
			const ecs::Entity species = Store.CreateInstance(scene::FoliageSpeciesClass(), name);
			Store.SetParent(species, field);
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(species);
			look.Meshes[0] = core::Name("sends.post");
			look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
		}

		void Collect() {
			CollectFoliage(Store, Views);
			Scene.View.Foliage = Views;
		}

		const FoliageCounts &Counts() {
			return RendererAccess::State(Scene.Fixture.Render)->Foliage->Counts();
		}

		// Shows these patches and tells in how many copies plants and their tables came.
		uint32_t Show(std::vector<scene::FoliageBatch> patches) {
			Store.GetMutable<scene::FoliageField>(Field)->Batches = std::move(patches);
			Collect();
			const core::GpuTrafficFrame sent = Sent();
			REQUIRE(sent.Uploads > 0);
			return sent.Uploads;
		}

		// Draws a frame and tells what plants and their tables took to send in it, or what of
		// it went under one label.
		core::GpuTrafficFrame Sent(std::string_view label = "foliage") {
			core::GpuTraffic::Reset();
			core::GpuTraffic::SetEnabled(true);
			Scene.Draw();
			core::GpuTraffic::EndFrame();
			core::GpuTrafficSample sample;
			core::GpuTraffic::Read(sample);
			core::GpuTraffic::SetEnabled(false);
			core::GpuTrafficFrame sent;
			Plants = 0;
			for (const core::GpuTrafficSource &source : sample.Sources) {
				if (source.Name == "foliage plants") Plants = source.Total.UploadBytes;
				if (!source.Name.starts_with(label)) continue;
				sent.Uploads += source.Total.Uploads;
				sent.UploadBytes += source.Total.UploadBytes;
			}
			return sent;
		}

		// Bytes of the plants themselves in the frame `Sent` last drew.
		uint64_t Plants = 0;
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
	// An eye that stands draws what was filed for it, and one that turns has its plants filed anew.
	const auto culls = [&] {
		return engine::testing::CountWork([&] { walked.Scene.Draw(); })["render.foliage.eye.cull"].Hits;
	};
	CHECK(culls() == 0);
	look(walked, 0.0f, 0.1f);
	CHECK(culls() > 0);
	CHECK(culls() == 0);
	const HdrImage filed = walked.Scene.Capture("image-export");
	look(walked, 0.0f, 0.0f);
	walked.Scene.Draw();
	look(walked, 0.0f, 0.1f);
	CHECK(DisplayError(filed, walked.Scene.Capture("image-export")) == 0.0f);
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

TEST_CASE(
	"the pictures of mouths and doorways send nothing while all stands still", "[render][foliage][gpu]"
) {
	std::vector<scene::FoliageBatch> patches;
	for (int place = 0; place < SIDE * SIDE; ++place)
		patches.push_back(Patch(place, 1 + place % 3, 0.1f * float(place)));
	Planted walked;
	walked.Scene.View.CameraFrame = core::CFrame::LookAt({0.0f, 4.0f, 12.0f}, {0.0f, 2.0f, 0.0f});
	// One is drawn as a cube of six faces each time, the other a face at a time and from the eye.
	auto &light = walked.Scene.View.Lighting;
	light.WormholeCount = 2;
	light.Wormholes[0] =
		PassageScene(scene::WormholeShape::Sphere, {-3.0f, 2.0f, 0.0f}, {-20.0f, 2.0f, -9.0f}, {1.7f, 1.7f});
	light.Wormholes[1] =
		PassageScene(scene::WormholeShape::Box, {3.0f, 2.0f, 0.0f}, {20.0f, 2.0f, -9.0f}, {1.5f, 1.9f});
	light.Wormholes[1].EntityA = light.Wormholes[0].EntityA + 10;
	light.Wormholes[1].EntityB = light.Wormholes[0].EntityB + 10;
	(void)walked.Show(patches);
	// Every face of a cube has had its turn twice.
	for (int frame = 0; frame < 26; ++frame)
		walked.Scene.Draw();
	CHECK(walked.Counts().PictureCandidates > 0);
	for (int frame = 0; frame < 14; ++frame) {
		const core::GpuTrafficFrame sent = walked.Sent();
		INFO("frame " << frame << ": " << sent.UploadBytes << " bytes in " << sent.Uploads << " copies");
		CHECK(sent.Uploads == 0);
	}
	const HdrImage kept = walked.Scene.Capture("image-export");
	// What is kept for each is what a frame of its own makes.
	patches[0] = Patch(0, 2, 1.0f);
	CHECK(walked.Show(patches) > 0);
	patches[0] = Patch(0, 1, 0.0f);
	CHECK(walked.Show(patches) > 0);
	for (int frame = 0; frame < 26; ++frame)
		walked.Scene.Draw();
	CHECK(DisplayError(kept, walked.Scene.Capture("image-export")) < 0.002f);
}

TEST_CASE("a table of runs keeps them in place and fills its gaps", "[render][foliage]") {
	RunSpace space;
	std::array<uint32_t, 4> at{};
	for (uint32_t &first : at)
		REQUIRE(space.Take(10, 100, first));
	CHECK(at == std::array<uint32_t, 4>{0, 10, 20, 30});
	CHECK(space.End() == 40);

	// Two gaps side by side are one, and the first that is long enough is taken.
	space.Give(at[1], 10);
	space.Give(at[2], 10);
	CHECK(space.Used() == 20);
	uint32_t first = 0;
	REQUIRE(space.Take(15, 100, first));
	CHECK(first == 10);
	REQUIRE(space.Take(6, 100, first));
	CHECK(first == 40);
	REQUIRE(space.Take(5, 100, first));
	CHECK(first == 25);
	CHECK(space.End() == 46);
	CHECK_FALSE(space.Take(55, 100, first));
	CHECK(space.Used() == 46);

	// The table ends where its last run does.
	space.Give(40, 6);
	CHECK(space.End() == 40);
	space.Give(0, 10);
	space.Give(30, 10);
	CHECK(space.End() == 30);
	REQUIRE(space.Take(0, 0, first));
	CHECK(space.Used() == 20);
	space.Clear();
	CHECK(space.End() == 0);
	REQUIRE(space.Take(100, 100, first));
	CHECK(first == 0);
}

TEST_CASE("only what changed of a table is listed to be sent", "[render][foliage]") {
	std::vector<std::byte> sent, now(64 * 1024, std::byte{1});
	std::vector<std::pair<uint32_t, uint32_t>> changes;
	using Changes = std::vector<std::pair<uint32_t, uint32_t>>;
	// A device that puts what is listed where it says has the table afterwards.
	std::vector<std::byte> device;
	const auto list = [&] {
		ListChanges(sent, now, changes);
		device.resize(now.size());
		for (const auto &[at, count] : changes)
			std::ranges::copy(std::span(now).subspan(at, count), device.begin() + std::ptrdiff_t(at));
		CHECK(device == now);
		CHECK(sent == now);
	};
	list();
	CHECK(changes == Changes{{0, 65536}});
	list();
	CHECK(changes.empty());

	now[100] = now[40000] = std::byte{2};
	list();
	REQUIRE(changes.size() == 2);
	CHECK(changes[0].second + changes[1].second <= 256);
	// Two that lie close are one copy.
	now[100] = now[900] = std::byte{3};
	list();
	CHECK(changes.size() == 1);

	// More rows send themselves alone, and fewer send nothing.
	now.resize(now.size() + 640, std::byte{4});
	list();
	CHECK(changes == Changes{{65536, 640}});
	now.resize(1000);
	list();
	CHECK(changes.empty());

	// Past half of it all of it goes.
	std::ranges::fill(std::span(now).first(700), std::byte{5});
	list();
	CHECK(changes == Changes{{0, 1000}});
}

TEST_CASE("a field that changes sends itself and none of its neighbours", "[render][foliage][gpu]") {
	constexpr int FIELDS = 81, MIDDLE = FIELDS / 2, PATCHES = 10;
	// A turn that no field starts with. Plants that are equal are on the device once, whoever
	// has them, and would not be sent.
	constexpr float OTHERS = 7.75f;
	// Ten patches of one post round a field's own place.
	const auto patchesOf = [](const char *species, float turn) {
		std::vector<scene::FoliageBatch> patches;
		for (int patch = 0; patch < PATCHES; ++patch) {
			core::CFrame frame = core::CFrame::Angles(0.0f, turn + float(patch), 0.0f);
			frame.Position = {0.6f * float(patch % 5) - 1.2f, 0.0f, 0.9f * float(patch / 5) - 0.45f};
			patches.push_back(
				scene::MakeFoliageBatch(core::Name(species), {scene::MakeFoliageInstance(frame, 0.8f)})
			);
		}
		return patches;
	};
	struct Meadow : Planted {
		std::vector<ecs::Entity> Fields;
	};
	// Every field stands for itself, as the plants of each have another turn. The one in the
	// middle is only made when it is asked for.
	const auto grow = [&](Meadow &meadow, int place, const char *species, float turn) {
		const ecs::Entity field = meadow.Store.CreateInstance(scene::FoliageFieldClass(), "Piece");
		meadow.Store.Set(
			field,
			scene::Transform{
				.Frame = core::CFrame({float(place % 9 - 4) * 4.0f, 0.0f, float(place / 9 - 4) * 3.0f})
			}
		);
		meadow.Bring(field, species);
		meadow.Store.GetMutable<scene::FoliageField>(field)->Batches = patchesOf(species, turn);
		meadow.Fields.push_back(field);
		return field;
	};
	const auto fill = [&](Meadow &meadow) {
		for (int place = 0; place < FIELDS; ++place)
			if (place != MIDDLE) grow(meadow, place, "Post", 0.1f * float(place));
	};
	Meadow meadow;
	fill(meadow);
	meadow.Collect();
	for (int frame = 0; frame < 6; ++frame)
		meadow.Scene.Draw();

	const auto quiet = [&](const char *when) {
		const core::GpuTrafficFrame sent = meadow.Sent();
		INFO(when << ": " << sent.UploadBytes << " bytes in " << sent.Uploads << " copies");
		CHECK(sent.Uploads == 0);
		CHECK(meadow.Counts().Walked == 0);
	};
	quiet("standing still");
	const uint32_t batches = meadow.Counts().Batches;
	CHECK(batches == (FIELDS - 1) * PATCHES);
	const uint64_t ALL = uint64_t(batches) * sizeof(FoliageBatchRow);
	// @param plants How many are new to the device.
	const auto alone = [&](const char *when, uint32_t plants, uint32_t eyes) {
		meadow.Collect();
		const core::GpuTrafficFrame sent = meadow.Sent();
		INFO(when << ": " << sent.UploadBytes << " bytes, " << meadow.Plants << " of them plants");
		CHECK(meadow.Plants == plants * scene::FOLIAGE_INSTANCE_BYTES);
		CHECK(sent.UploadBytes - meadow.Plants < ALL / 8);
		CHECK(meadow.Counts().Walked <= eyes);
		quiet("after it");
	};
	const auto patches = [&](size_t field) -> std::vector<scene::FoliageBatch> & {
		return meadow.Store.GetMutable<scene::FoliageField>(meadow.Fields[field])->Batches;
	};
	constexpr uint32_t EYES = uint32_t(FoliageEye::Count);
	patches(30) = patchesOf("Post", OTHERS);
	alone("a field has others", PATCHES, EYES);
	patches(31)[4] = patchesOf("Post", 9.1f)[4];
	alone("one of its patches is another", 1, EYES);
	// A new species, which moves neither the rows nor the levels of the others.
	const ecs::Entity guest = grow(meadow, MIDDLE, "Guest", 5.5f);
	alone("a field comes", PATCHES, EYES);
	CHECK(meadow.Counts().Batches == batches + PATCHES);
	// The device still has plants a field has held a moment ago.
	meadow.Store.DestroyInstance(guest);
	meadow.Fields.pop_back();
	alone("it goes", 0, 0);
	CHECK(meadow.Counts().Batches == batches);
	grow(meadow, MIDDLE, "Guest", 6.6f);
	alone("another takes its place", PATCHES, EYES);

	// What was changed bit by bit shows what is made at once.
	Meadow fresh;
	fill(fresh);
	fresh.Store.GetMutable<scene::FoliageField>(fresh.Fields[30])->Batches = patchesOf("Post", OTHERS);
	fresh.Store.GetMutable<scene::FoliageField>(fresh.Fields[31])->Batches[4] = patchesOf("Post", 9.1f)[4];
	grow(fresh, MIDDLE, "Guest", 6.6f);
	fresh.Collect();
	for (int frame = 0; frame < 6; ++frame)
		fresh.Scene.Draw();
	CHECK(DisplayError(meadow.Scene.Capture("image-export"), fresh.Scene.Capture("image-export")) < 0.002f);
}

TEST_CASE("a field is shown as it was until its new plants are there", "[render][foliage][gpu]") {
	std::vector<scene::FoliageBatch> patches;
	for (int place = 0; place < SIDE * SIDE; place += 7)
		patches.push_back(Patch(place, 1, 0.1f * float(place)));
	Planted planted;
	(void)planted.Show(patches);
	for (int frame = 0; frame < 4; ++frame)
		planted.Scene.Draw();
	constexpr size_t CAMERA = size_t(FoliageEye::Camera);
	const uint32_t before = planted.Counts().Candidates[CAMERA];
	REQUIRE(before == patches.size());

	// Plants of no species right at the eye take all that one frame may send.
	const ecs::Entity crowd = planted.Store.CreateInstance(scene::FoliageFieldClass(), "Crowd");
	planted.Store.Set(
		crowd, scene::Transform{.Frame = core::CFrame(planted.Scene.View.CameraFrame.Position)}
	);
	constexpr uint32_t EACH = 8192;
	auto &many = planted.Store.GetMutable<scene::FoliageField>(crowd)->Batches;
	for (uint32_t first = 0; first < MAXIMUM_PLANTS_UPLOADED; first += EACH)
		many.push_back(
			scene::MakeFoliageBatch(
				core::Name("Nobody"),
				std::vector<scene::FoliageInstance>(
					EACH, scene::MakeFoliageInstance(core::CFrame({float(first), 0.0f, 0.0f}), 1.0f)
				)
			)
		);
	for (int place = 3; place < SIDE * SIDE; place += 7)
		patches.push_back(Patch(place, 1, 0.3f * float(place)));
	(void)planted.Show(patches);
	CHECK(planted.Plants == uint64_t(MAXIMUM_PLANTS_UPLOADED) * scene::FOLIAGE_INSTANCE_BYTES);
	CHECK(planted.Counts().Candidates[CAMERA] == before);
	planted.Scene.Draw();
	CHECK(planted.Counts().Candidates[CAMERA] == patches.size());
}
