#include "../PictureScenes.hpp"
#include "../RenderFixture.hpp"
#include "FoliageShapes.hpp"
#include "GrownSpecies.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/foliage/FoliageSpray.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <numeric>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.foliagepicture");

namespace {
	struct FoliagePictures {
		test::FixtureDevice Device;
		core::Name Pipeline{"foliage-picture"};
		SceneTarget Target{320, 240};
		OverlayImage Overlay;

		FoliagePictures() {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(Pipeline, graph));
		}

		View Look() {
			View view;
			view.World = 31;
			view.WorldName = core::Name("foliage-picture-world");
			view.Pipeline = Pipeline;
			view.Target = &Target;
			view.CameraFrame = core::CFrame::LookAt({0.0f, 5.0f, 9.0f}, {0.0f, 0.5f, 0.0f});
			return view;
		}

		// The picture after `frames` frames, and in `FOLIAGE_PICTURES` when set.
		std::vector<uint8_t> Take(View view, uint32_t frames, const char *name) {
			for (uint32_t frame = 0; frame + 1 < frames; ++frame)
				REQUIRE(Device.Render.Render({&view, 1}, Overlay, nullptr, false).Submitted);
			if (const char *folder = std::getenv("FOLIAGE_PICTURES"))
				RequestSceneCapture(Device.Render, std::filesystem::path(folder) / name, 0);
			const uint64_t token = RequestSceneCapture(Device.Render, SceneCaptureRequest{.ViewSlot = 0});
			REQUIRE(Device.Render.Render({&view, 1}, Overlay, nullptr, true).Submitted);
			auto taken = TakeSceneCapture(Device.Render, token);
			REQUIRE(taken);
			return std::move(taken->Pixels);
		}
	};

	// Pixels whose channels differ by more than `least`.
	size_t FoliageDiffering(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int least) {
		REQUIRE(a.size() == b.size());
		size_t count = 0;
		for (size_t pixel = 0; pixel + 3 < a.size(); pixel += 4) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(int(a[pixel + channel]) - int(b[pixel + channel])));
			count += most > least ? 1 : 0;
		}
		return count;
	}

	// Flat leaves with the normals of their own triangles, with one winding, or with both over
	// the same corners. One of them is a square that stands at the origin and faces along z.
	// More fill a cube with `side` along each edge, half as wide again as their places and
	// turned out of z, so that the cube has an outline from every side.
	assets::MeshData FlatLeaves(bool both, int side = 1) {
		assets::MeshData leaves;
		const float place = 1.0f / float(side), half = side == 1 ? 0.5f : 0.75f * place;
		const float turn = side == 1 ? 0.0f : 0.7f;
		for (int leaf = 0; leaf < side * side * side; ++leaf) {
			const int x = leaf % side, y = leaf / side % side, z = leaf / side / side;
			const core::CFrame at =
				core::CFrame(
					core::Vector3{
						(float(x) + 0.5f) * place - 0.5f,
						(float(y) + 0.5f) * place,
						(float(z) + 0.5f) * place - 0.5f
					}
				) *
				core::CFrame::Angles((x + y) % 2 == 0 ? turn : -turn, (y + z) % 2 == 0 ? turn : -turn, 0.0f);
			const core::Vector3 normal = at.VectorToWorldSpace({0.0f, 0.0f, 1.0f});
			const auto base = uint32_t(leaves.Vertices.size());
			for (const auto &[right, up] :
				 {std::pair{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}}) {
				const core::Vector3 corner = at.PointToWorldSpace({right * half, up * half, 0.0f});
				leaves.Vertices.push_back(
					{{corner.X, corner.Y, corner.Z}, {normal.X, normal.Y, normal.Z}, {}}
				);
			}
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
				leaves.Indices.push_back(base + index);
			if (both)
				for (const uint32_t index : {0u, 2u, 1u, 0u, 3u, 2u})
					leaves.Indices.push_back(base + index);
		}
		leaves.ComputeBounds();
		return leaves;
	}

	// A world with one field and its species, seen through the collector.
	struct FoliageWorld {
		ecs::Store Store{"foliage-picture"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Views;

		FoliageWorld() {
			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			Store.SetParent(Species, Field);
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(Species);
			look.WindStrength = look.WindFlutter = look.Translucency = 0.0f;
			look.Roughness = 0.65f;
			look.AlphaCutoff = 0.0f;
		}

		scene::FoliageSpecies &Look() {
			return *Store.GetMutable<scene::FoliageSpecies>(Species);
		}

		std::span<const FoliageFieldView> Collect() {
			CollectFoliage(Store, Views);
			return Views;
		}
	};
}

TEST_CASE("fewer lines bring plant levels nearer but never past half", "[render][foliage]") {
	struct Shown {
		uint32_t Lines;
		float Scale, Detail;
	};
	constexpr Shown SHOWN[]{
		{270, 1.0f, 0.5f},
		{270, 0.25f, 0.5f},
		{360, 1.0f, 0.5f},
		{360, 0.25f, 0.5f},
		{720, 1.0f, 0.5f},
		{720, 0.25f, 0.5f},
		{1080, 1.0f, 0.75f},
		{1080, 0.25f, 0.5f},
		{1440, 1.0f, 1.0f},
		{1440, 0.5625f, 0.75f},
		{1440, 0.25f, 0.5f},
		{2160, 1.0f, 1.0f},
		{2160, 0.25f, 0.75f}
	};
	for (const Shown &shown : SHOWN) {
		INFO(shown.Lines << " lines of which " << shown.Scale << " are drawn");
		CHECK(FoliageDetail(shown.Lines, shown.Scale) == shown.Detail);
	}
}

TEST_CASE("gusts and shaking leaves go on from where they are while the wind changes", "[render][foliage]") {
	// As `WindGust` has it, at one place.
	const auto phaseOf = [](double seconds, float speed, double gone) {
		return seconds * (0.5 + 0.9 * double(speed)) + gone;
	};
	// Half an hour in, someone drags a wind of 3 m/s up to 60 and down to 1 within two seconds.
	double seconds = 1800.0, gone = 0.0, phase = phaseOf(seconds, 0.3f, gone);
	float speed = 0.3f;
	double shakeGone = 0.0, before = seconds * ShakePace(speed);
	for (int frame = 0; frame < 120; ++frame) {
		seconds += 1.0 / 60.0;
		const float now = frame < 60 ? 0.3f + 0.095f * float(frame + 1) : 6.0f - 0.0983f * float(frame - 59);
		gone = CarryGusts(gone, seconds, speed, now);
		// The new wind's pace holds from this frame on, and the one before had the time up to it.
		shakeGone = CarryShake(shakeGone, seconds, speed, now);
		const float was = std::exchange(speed, now);
		const double next = phaseOf(seconds, speed, gone);
		// The gusts go on by what this frame's wind carries them and no more, whole turns aside.
		CHECK(
			std::abs(std::remainder(next - phase, 2.0 * std::numbers::pi)) <= (0.5 + 0.9 * 6.0) / 60.0 + 1e-6
		);
		CHECK(std::abs(gone) < 2.0 * std::numbers::pi);
		phase = next;
		const double shaken = seconds * ShakePace(speed) + shakeGone;
		CHECK(shaken - before == Catch::Approx(ShakePace(was) / 60.0).margin(1e-6));
		before = shaken;
	}
	CHECK(CarryGusts(0.0, 1800.0, 0.3f, 0.3f) == 0.0);
	CHECK(CarryShake(0.0, 1800.0, 0.3f, 0.3f) == 0.0);
	// About half as fast in a light wind as from 10 m/s on, and no faster past that.
	CHECK(ShakePace(0.3f) == Catch::Approx(0.545));
	CHECK(ShakePace(1.0f) == 1.0);
	CHECK(ShakePace(6.0f) == 1.0);
}

TEST_CASE("no frame waits for what plants are drawn with", "[render][foliage][shader][gpu]") {
	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {8.0f, 0.5f, 8.0f};
	FoliageWorld world;
	world.Look().Meshes[0] = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
	const std::vector plants{
		scene::MakeFoliageInstance(core::CFrame(core::Vector3{0.0f, 1.2f, 0.0f}), 2.0f, {0.8f, 0.1f, 0.1f})
	};
	REQUIRE(scene::AddFoliage(world.Store, world.Field, core::Name("Tree"), plants));
	const auto bareLook = [&](FoliagePictures &pictures) {
		View view = pictures.Look();
		view.Instances = {&floor, 1};
		return view;
	};
	// The same plants with a crown that keeps light from itself.
	FoliageWorld shady;
	shady.Look() = world.Look();
	shady.Look().CrownShade = 1.0f;
	REQUIRE(scene::AddFoliage(shady.Store, shady.Field, core::Name("Tree"), plants));
	const auto waits = [&](FoliageWorld &from, const char *name) {
		FoliagePictures pictures;
		View view = bareLook(pictures);
		view.Foliage = from.Collect();
		return pictures.Take(view, 3, name);
	};
	const std::vector<uint8_t> waited = waits(world, "waited.bmp"), crowned = waits(shady, "crowned.bmp");
	REQUIRE(crowned != waited);

	struct Pool {
		Pool() {
			parallel::Jobs::Start(4);
		}
		~Pool() {
			parallel::Jobs::Stop();
		}
	} pool;
	{
		FoliagePictures pictures;
		auto &state = *RendererAccess::State(pictures.Device.Render);
		state.ReadyAhead();
		REQUIRE(state.MakesBehind());
		// Holds every thread that does background work until the frames went by.
		std::atomic<bool> open{false};
		struct Opened {
			std::atomic<bool> &Gate;
			~Opened() {
				Gate = true;
				Gate.notify_all();
			}
		};
		parallel::TaskScope held("foliage picture", parallel::TaskLane::Background);
		const Opened last{open};
		const auto hold = [&] {
			for (int task = 0; task < 8; ++task)
				(void)held.Start("held", [&open] { open.wait(false); });
		};
		hold();
		View view = bareLook(pictures);
		const auto bare = pictures.Take(view, 3, "bare-ahead.bmp");
		view.Foliage = world.Collect();
		CHECK(pictures.Take(view, 3, "behind.bmp") == bare);
		REQUIRE(state.Foliage != nullptr);
		CHECK(state.Foliage->Awaited());
		// A picture that nothing moves in is drawn again until they are there.
		const uint64_t first = pictures.Device.Render.TextureAnimationSignature(1.0);
		CHECK(first != 0);
		(void)pictures.Take(view, 1, "behind-still.bmp");
		CHECK(pictures.Device.Render.TextureAnimationSignature(1.0) != first);
		const auto comes = [&](const std::vector<uint8_t> &wanted) {
			open = true;
			open.notify_all();
			const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			std::vector<uint8_t> shown;
			while ((shown = pictures.Take(view, 1, "ahead.bmp")) != wanted &&
				   std::chrono::steady_clock::now() < end)
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			const bool came = shown == wanted;
			CHECK(came);
			CHECK_FALSE(state.Foliage->Awaited());
		};
		comes(waited);

		// Nor for the shade of a crown, which is not there until it was read.
		held.Join();
		open = false;
		hold();
		view.Foliage = shady.Collect();
		const bool shaded = pictures.Take(view, 3, "crown-behind.bmp") == crowned;
		CHECK_FALSE(shaded);
		CHECK(state.Foliage->Awaited());
		comes(crowned);
	}
	// A renderer that goes while they are made leaves nothing behind.
	FoliagePictures brief;
	RendererAccess::State(brief.Device.Render)->ReadyAhead();
	View view = bareLook(brief);
	view.Foliage = world.Collect();
	REQUIRE(brief.Device.Render.Render({&view, 1}, brief.Overlay, nullptr, false).Submitted);
}

TEST_CASE("plants are drawn, shaded and shadowed as parts are", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	const core::Name cube(assets::BuiltinName(assets::BuiltinMesh::Cube));
	const core::Name sphere(assets::BuiltinName(assets::BuiltinMesh::Sphere));
	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {8.0f, 0.5f, 8.0f};

	// Two turned cubes, once as parts and once as plants of a turned field.
	std::vector<scene::DrawInstance> parts{floor, floor, floor};
	parts[1].Source = 2;
	parts[1].Mesh = cube;
	parts[1].Frame = core::CFrame::Angles(0.0f, 0.5f, 0.2f);
	parts[1].Frame.Position = {-1.6f, 1.4f, 0.0f};
	parts[1].HalfExtent = {1.0f, 1.0f, 1.0f};
	parts[1].Tint = {0.8f, 0.1f, 0.1f};
	parts[2] = parts[1];
	parts[2].Source = 3;
	parts[2].Frame.Position = {1.8f, 1.2f, 1.0f};
	parts[2].HalfExtent = {0.6f, 0.6f, 0.6f};
	parts[2].Tint = {0.1f, 0.2f, 0.8f};

	FoliageWorld world;
	world.Look().Meshes[0] = cube;
	core::CFrame home = core::CFrame::Angles(0.0f, 0.7f, 0.0f);
	home.Position = {0.4f, 0.3f, -0.2f};
	world.Store.Set(world.Field, scene::Transform{home});
	std::vector<scene::FoliageInstance> plants;
	for (size_t part : {1, 2})
		plants.push_back(
			scene::MakeFoliageInstance(
				home.Inverse() * parts[part].Frame, parts[part].HalfExtent.X * 2.0f, parts[part].Tint
			)
		);
	REQUIRE(scene::AddFoliage(world.Store, world.Field, core::Name("Tree"), plants));

	View view = pictures.Look();
	view.Instances = std::span(parts).first(1);
	const auto bare = pictures.Take(view, 3, "bare.bmp");
	view.Instances = parts;
	const auto asParts = pictures.Take(view, 3, "parts.bmp");
	view.Instances = std::span(parts).first(1);
	view.Foliage = world.Collect();
	const auto asPlants = pictures.Take(view, 3, "plants.bmp");
	const size_t seen = FoliageDiffering(bare, asParts, 12);
	CHECK(seen > 2000);
	CHECK(FoliageDiffering(bare, asPlants, 12) > seen * 95 / 100);
	CHECK(FoliageDiffering(asParts, asPlants, 24) < seen / 50);

	SECTION("a wireframe view shows the edges of both") {
		world.Look().CastShadow = false;
		view.Foliage = world.Collect();
		pictures.Device.Render.SetWireframe(true);
		const auto plantLines = pictures.Take(view, 3, "plant-lines.bmp");
		view.Foliage = {};
		const auto floorLines = pictures.Take(view, 3, "floor-lines.bmp");
		view.Instances = parts;
		const auto partLines = pictures.Take(view, 3, "part-lines.bmp");
		const size_t edges = FoliageDiffering(floorLines, partLines, 12);
		CHECK(edges > 100);
		CHECK(edges < seen / 2);
		CHECK(FoliageDiffering(floorLines, plantLines, 12) > edges * 8 / 10);
		// The same edges in the same places, give or take the pixel a line is rounded to.
		const auto lit = [&](const std::vector<uint8_t> &picture, int x, int y) {
			const size_t at = (size_t(y) * 320 + size_t(x)) * 4;
			return std::abs(picture[at] - floorLines[at]) + std::abs(picture[at + 1] - floorLines[at + 1]) +
					   std::abs(picture[at + 2] - floorLines[at + 2]) >
				   12;
		};
		size_t apart = 0;
		for (int y = 1; y < 239; ++y)
			for (int x = 1; x < 319; ++x) {
				if (!lit(plantLines, x, y)) continue;
				bool beside = false;
				for (int near = 0; near < 9; ++near)
					beside = beside || lit(partLines, x + near % 3 - 1, y + near / 3 - 1);
				apart += !beside;
			}
		CHECK(apart < edges / 50);
	}

	SECTION("the same picture is kept until something asks for another") {
		Renderer &renderer = pictures.Device.Render;
		CHECK(renderer.TextureAnimationSignature(1.0) == renderer.TextureAnimationSignature(2.0));
		world.Look().WindStrength = 1.0f;
		view.Foliage = world.Collect();
		view.Wind = core::Vector3{12.0f, 0.0f, 0.0f};
		const auto blown = pictures.Take(view, 2, "wind.bmp");
		// The wind bends them, and a retained picture is drawn again while it blows.
		CHECK(FoliageDiffering(asPlants, blown, 12) > 100);
		CHECK(renderer.TextureAnimationSignature(1.0) != renderer.TextureAnimationSignature(2.0));
		view.Wind = core::Vector3{};
		CHECK(FoliageDiffering(asPlants, pictures.Take(view, 2, "calm.bmp"), 2) == 0);
		CHECK(renderer.TextureAnimationSignature(1.0) == renderer.TextureAnimationSignature(2.0));

		// The wind of the world's settings, which reaches a view with its environment. A calm
		// goes before each, after which gusts begin anew.
		view.OverrideLighting = true;
		scene::GlobalWind &authored = view.Lighting.EnvironmentState.Wind;
		const auto under = [&](const core::Vector3 &weather, const scene::GlobalWind &setting) {
			view.Wind = core::Vector3{};
			authored = {};
			(void)pictures.Take(view, 1, "between.bmp");
			view.Wind = weather;
			authored = setting;
			return pictures.Take(view, 2, "authored-wind.bmp");
		};
		const core::Vector3 weather{12.0f, 0.0f, 0.0f}, half{6.0f, 0.0f, 0.0f};
		const auto still = under({}, {}), windy = under(weather, {}), light = under(half, {});
		CHECK(FoliageDiffering(still, windy, 12) > 100);
		CHECK(FoliageDiffering(light, windy, 12) > 50);
		CHECK(FoliageDiffering(windy, under({}, {weather, 1}), 2) == 0);
		CHECK(FoliageDiffering(windy, under({0.0f, 0.0f, -5.0f}, {weather, 0}), 2) == 0);
		CHECK(renderer.TextureAnimationSignature(1.0) != renderer.TextureAnimationSignature(2.0));
		// Where zero is a calm plants stand as in a calm, and the picture rests.
		CHECK(FoliageDiffering(still, under(weather, {{}, 0}), 2) == 0);
		CHECK(renderer.TextureAnimationSignature(1.0) == renderer.TextureAnimationSignature(2.0));
	}

	SECTION("leaves shake on from where they are when the wind changes late in the day") {
		world.Look().WindStrength = 0.0f;
		world.Look().WindFlutter = 1.0f;
		view.Foliage = world.Collect();
		pictures.Device.Render.SetAnimationTime(1800.0);
		const auto under = [&](float speed, const char *name) {
			view.Wind = core::Vector3{speed, 0.0f, 0.0f};
			return pictures.Take(view, 2, name);
		};
		const auto before = under(3.0f, "shake-before.bmp");
		const auto after = under(3.05f, "shake-after.bmp");
		(void)under(0.0f, "shake-calm.bmp");
		// After a calm the same wind has shaken them for its own time, which is seconds less or more.
		const auto anew = under(3.05f, "shake-anew.bmp");
		const size_t jumped = FoliageDiffering(before, anew, 12);
		CHECK(jumped > 100);
		CHECK(FoliageDiffering(before, after, 12) < jumped / 10);
	}

	SECTION("a level takes over at its distance and a plant ends at its own") {
		// Shadows are cast by a coarser level than the eye sees, so they stay out.
		world.Look().CastShadow = false;
		view.Foliage = world.Collect();
		const auto unshadowed = pictures.Take(view, 2, "unshadowed.bmp");
		world.Look().Meshes[1] = sphere;
		world.Look().LodDistances[0] = 1.0f;
		view.Foliage = world.Collect();
		const auto coarse = pictures.Take(view, 2, "coarse.bmp");
		CHECK(FoliageDiffering(unshadowed, coarse, 12) > 300);
		// Distances are meant for 1440 lines. One that lies behind the plants there has them
		// past it in this small picture.
		const float lines = FoliageDetail(pictures.Target.Height, 1.0f);
		const auto differ = [&](const char *name) {
			std::array<std::vector<uint8_t>, 2> taken;
			for (const bool distant : {false, true}) {
				world.Look().LodDistances[0] = distant ? 5000.0f : 9.0f;
				view.Foliage = world.Collect();
				taken[distant] = pictures.Take(view, 2, name);
			}
			return FoliageDiffering(taken[0], taken[1], 12);
		};
		CHECK(differ("few-lines.bmp") > 300);
		pictures.Target = {960, 1440};
		CHECK(differ("many-lines.bmp") == 0);
		pictures.Target = {320, 240};
		// The first level again, by asking for it from further away.
		world.Look().LodDistances[0] = 500.0f;
		view.Foliage = world.Collect();
		CHECK(FoliageDiffering(unshadowed, pictures.Take(view, 2, "fine.bmp"), 2) == 0);
		// Partway through a change the two levels share the pixels between them, so
		// a plant whose levels are one mesh never shows it.
		world.Look().Meshes[1] = cube;
		for (const float start : {3.0f, 5.0f, 7.0f, 9.0f, 11.0f, 13.0f, 17.0f, 23.0f}) {
			INFO("second level from " << start);
			world.Look().LodDistances[0] = start / lines;
			view.Foliage = world.Collect();
			CHECK(FoliageDiffering(unshadowed, pictures.Take(view, 2, "between.bmp"), 2) == 0);
		}
		world.Look().CullDistance = 0.5f;
		view.Foliage = world.Collect();
		CHECK(FoliageDiffering(bare, pictures.Take(view, 2, "culled.bmp"), 2) == 0);

		// Its shadow is whole while anything of it is drawn, and ends with it.
		REQUIRE(scene::EraseFoliage(world.Store, world.Field, parts[2].Frame.Position, 0.1f) == 1);
		const auto ending = [&](float at, bool casts, const char *name) {
			world.Look().CullDistance = at;
			world.Look().CastShadow = casts;
			view.Foliage = world.Collect();
			return pictures.Take(view, 2, name);
		};
		const auto plant = ending(0.0f, false, "plant.bmp");
		const size_t shadow = FoliageDiffering(plant, ending(0.0f, true, "plant-shadow.bmp"), 12);
		REQUIRE(shadow > 300);
		// A plant counts its distance in its own size.
		const float away = (view.CameraFrame.Position - parts[1].Frame.Position).Magnitude() *
						   view.SeenFrom().DetailScale() / (parts[1].HalfExtent.X * 2.0f);
		const auto last = ending(away * 1.005f, false, "plant-last.bmp");
		CHECK(FoliageDiffering(bare, last, 12) < FoliageDiffering(bare, plant, 12) / 4);
		const size_t left = FoliageDiffering(last, ending(away * 1.005f, true, "plant-last-shadow.bmp"), 12);
		INFO("of a shadow of " << shadow << " pixels " << left << " are left");
		CHECK(left > shadow * 9 / 10);
		CHECK(FoliageDiffering(bare, ending(away * 0.995f, true, "plant-ended.bmp"), 2) == 0);
	}

	SECTION("erased plants go, and a world without a field draws none") {
		CHECK(scene::EraseFoliage(world.Store, world.Field, parts[2].Frame.Position, 0.1f) == 1);
		view.Foliage = world.Collect();
		const auto one = pictures.Take(view, 2, "erased.bmp");
		CHECK(FoliageDiffering(one, asPlants, 12) > 300);
		CHECK(FoliageDiffering(one, bare, 12) > 1000);
		view.Foliage = {};
		CHECK(FoliageDiffering(bare, pictures.Take(view, 2, "gone.bmp"), 0) == 0);
		// Behind the camera there is nothing to draw, and nothing breaks.
		view.Foliage = world.Collect();
		view.CameraFrame = core::CFrame::LookAt({0.0f, 5.0f, 9.0f}, {0.0f, 5.0f, 30.0f});
		(void)pictures.Take(view, 2, "behind.bmp");
	}
}

TEST_CASE(
	"no species the engine grows lies flat, and a leaf with its own normals does", "[render][foliage]"
) {
	const assets::MeshData leaf = FlatLeaves(false), both = FlatLeaves(true);
	CHECK(FoliageLiesFlat(leaf.Vertices, leaf.Indices));
	CHECK_FALSE(FoliageLiesFlat(both.Vertices, both.Indices));
	assets::MeshData grass = leaf;
	for (assets::MeshVertex &vertex : grass.Vertices)
		std::swap(vertex.Normal[1], vertex.Normal[2]);
	CHECK_FALSE(FoliageLiesFlat(grass.Vertices, grass.Indices));
	CHECK_FALSE(FoliageLiesFlat({}, {}));

	for (const vegetation::SpeciesRecipe &recipe : vegetation::BuiltInSpecies()) {
		INFO(recipe.Name);
		size_t flat = 0;
		for (size_t level = 0; level < scene::FOLIAGE_LODS; ++level) {
			const assets::MeshData grown = test::GrownSpecies(recipe.Name.c_str(), level);
			flat += FoliageLiesFlat(grown.Vertices, grown.Indices) ? 1 : 0;
		}
		CHECK(flat < scene::FOLIAGE_LODS);
	}
}

TEST_CASE("a flat leaf is lit on the side one sees, as a mesh and as an impostor", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	Renderer &renderer = pictures.Device.Render;
	RendererAccess::Impl &state = *RendererAccess::State(renderer);
	FoliageWorld world;
	world.Look().CastShadow = false;
	const auto plant = [&](float x, float turn) {
		core::CFrame at = core::CFrame::Angles(0.0f, turn, 0.0f);
		at.Position = {x, 0.0f, 0.0f};
		return scene::MakeFoliageInstance(at, 1.0f);
	};
	// The front of the left one is seen, and the back of the right one.
	const std::vector<scene::FoliageInstance> plants{
		plant(-1.0f, 0.0f), plant(1.0f, std::numbers::pi_v<float>)
	};
	REQUIRE(scene::AddFoliage(world.Store, world.Field, core::Name("Tree"), plants));
	View view = pictures.Look();
	view.CameraFrame = core::CFrame::LookAt({0.0f, 0.6f, 3.0f}, {0.0f, 0.5f, 0.0f});
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	view.Lighting.Ambient = {0.05f, 0.05f, 0.05f};
	view.Lighting.Direction = core::Vector3{0.0f, -0.2f, -1.0f}.Unit();
	const auto bare = pictures.Take(view, 3, "leaf-bare.bmp");
	// The same two behind the eye, in a mirror before it, with the sun behind the mirror's
	// eye again. A mirror's picture draws plants with a shader of its own. It shows the back
	// of the left one and the front of the right one.
	View behind = view;
	behind.CameraFrame = core::CFrame::LookAt({0.0f, 0.6f, -1.5f}, {0.0f, 0.6f, -3.0f});
	behind.Lighting.Direction = core::Vector3{0.0f, -0.2f, 1.0f}.Unit();
	test::MirrorScene mirror(behind.CameraFrame, {0.0f, 0.6f, -3.0f}, 4.0f, 2.0f, 640, 320);
	// It stands between them and the sun.
	mirror.Part.CastShadow = false;
	behind.Instances = {&mirror.Part, 1};
	behind.Surfaces = {&mirror.Surface, 1};
	const auto blank = pictures.Take(behind, 3, "leaf-blank.bmp");

	// How bright the left and the right half of the picture are where a plant is.
	const auto halves = [&](const std::vector<uint8_t> &picture, const std::vector<uint8_t> &without) {
		std::array<double, 2> sum{}, count{};
		for (size_t pixel = 0; pixel + 3 < picture.size(); pixel += 4) {
			if (std::abs(int(picture[pixel + 1]) - int(without[pixel + 1])) <= 12) continue;
			const size_t side = pixel / 4 % pictures.Target.Width >= pictures.Target.Width / 2 ? 1 : 0;
			sum[side] += picture[pixel + 1], ++count[side];
		}
		REQUIRE(count[0] > 300);
		REQUIRE(count[1] > 300);
		return std::array{sum[0] / count[0], sum[1] / count[1]};
	};
	// One leaf alone has no outline from its side, so its impostor is refused.
	constexpr int SIDE = 5;
	for (const bool sheet : {true, false}) {
		// Both windings over the same corners, as a grown leaf has: which one is seen says
		// nothing, so its stored normal holds on either side.
		const core::Name name(sheet ? "foliage-picture.sheet" : "foliage-picture.both");
		REQUIRE(renderer.AddMesh(name, FlatLeaves(!sheet, SIDE)));
		world.Look().Meshes[0] = name;
		view.Foliage = world.Collect();
		const auto mesh = halves(pictures.Take(view, 3, sheet ? "leaf-sheet.bmp" : "leaf-both.bmp"), bare);
		INFO((sheet ? "a sheet" : "both windings") << ", front " << mesh[0] << ", back " << mesh[1]);
		const auto sides = [&](double front, double back) {
			CHECK(front > 100.0);
			if (sheet)
				CHECK(std::abs(front - back) < 4.0);
			else
				CHECK(back < front * 0.6);
		};
		sides(mesh[0], mesh[1]);

		behind.Foliage = view.Foliage;
		const auto shown =
			halves(pictures.Take(behind, 4, sheet ? "leaf-sheet-mirror.bmp" : "leaf-both-mirror.bmp"), blank);
		INFO("in a mirror " << shown[1] << " and " << shown[0]);
		sides(shown[1], shown[0]);

		renderer.SetImpostorView(false, true);
		for (int frame = 0; frame < 900 && state.Foliage->Counts().Impostors == 0; ++frame) {
			REQUIRE(renderer.Render({&view, 1}, pictures.Overlay, nullptr, false).Submitted);
			SDL_Delay(1);
			if (state.Impostors->Refused() != 0) break;
		}
		REQUIRE(state.Impostors->Refused() == 0);
		REQUIRE(state.Foliage->Counts().Impostors == 1);
		const auto far =
			halves(pictures.Take(view, 2, sheet ? "leaf-sheet-far.bmp" : "leaf-both-far.bmp"), bare);
		INFO("as impostors " << far[0] << " and " << far[1]);
		CHECK(std::abs(far[0] - mesh[0]) < 12.0);
		CHECK(std::abs(far[1] - mesh[1]) < 12.0);
		renderer.SetImpostorView(false, false);
	}
}

TEST_CASE("a plant is painted, tinted and swayed by its vertices", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	const std::array<float, 4> paint{0.3f, 0.5f, 0.2f, 1.0f};
	const auto cube = [&](const char *name, std::array<float, 4> sway) {
		assets::MeshData mesh = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
		// As plain as the part: no bark, and no place on a leaf for veins.
		for (assets::MeshVertex &vertex : mesh.Vertices)
			vertex.TexCoord[0] = vertex.TexCoord[1] = 0.0f;
		mesh.Attributes[0].assign(mesh.Vertices.size(), paint);
		mesh.Attributes[1].assign(mesh.Vertices.size(), sway);
		REQUIRE(pictures.Device.Render.AddMesh(core::Name(name), mesh));
		return core::Name(name);
	};
	const core::Name leaf = cube("foliage-picture.leaf", {0.0f, 0.0f, 0.0f, 1.0f});
	const core::Name bark = cube("foliage-picture.bark", {0.0f, 0.0f, 0.0f, -1.0f});
	const core::Name loose = cube("foliage-picture.loose", {0.8f, 0.0f, 0.0f, -1.0f});

	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {8.0f, 0.5f, 8.0f};
	std::vector<scene::DrawInstance> parts{floor, floor};
	parts[1].Source = 2;
	parts[1].Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
	parts[1].Frame.Position = {0.0f, 1.5f, 0.0f};
	parts[1].HalfExtent = {1.5f, 1.5f, 1.5f};

	FoliageWorld world;
	const core::Color3 tint{0.5f, 1.0f, 0.25f};
	REQUIRE(
		scene::AddFoliage(
			world.Store,
			world.Field,
			core::Name("Tree"),
			{scene::MakeFoliageInstance(parts[1].Frame, 3.0f, tint)}
		)
	);
	View view = pictures.Look();
	const auto asPart = [&](const core::Color3 &colour, const char *name) {
		view.Foliage = {};
		view.Instances = parts;
		parts[1].Tint = colour;
		return pictures.Take(view, 3, name);
	};
	const auto asPlant = [&](const core::Name &mesh, const char *name) {
		world.Look().Meshes[0] = mesh;
		view.Instances = std::span(parts).first(1);
		view.Foliage = world.Collect();
		return pictures.Take(view, 3, name);
	};
	const core::Color3 painted{paint[0], paint[1], paint[2]};
	const auto untinted = asPart(painted, "part-untinted.bmp");
	const auto tinted = asPart({paint[0] * tint.R, paint[1] * tint.G, paint[2] * tint.B}, "part-tinted.bmp");
	CHECK(FoliageDiffering(untinted, tinted, 12) > 1000);
	CHECK(FoliageDiffering(tinted, asPlant(leaf, "leaf.bmp"), 12) < 100);
	const auto still = asPlant(bark, "bark.bmp");
	CHECK(FoliageDiffering(untinted, still, 12) < 100);

	// Seen from the side the sun does not reach, a leaf glows and bark does not.
	const core::CFrame front = view.CameraFrame;
	const core::Vector3 back = core::Vector3{scene::SUN_DIRECTION.X, 0.0f, scene::SUN_DIRECTION.Z}.Unit();
	const auto sheet = [&](const char *name, bool leafy) {
		const core::Vector3 side = core::Vector3::YAxis.Cross(back) * 0.5f, up{0.0f, 0.5f, 0.0f};
		test::FoliageShape shape;
		shape.Quad({-side - up, side - up, side + up, up - side}, {0.3f, 0.5f, 0.2f}, leafy);
		shape.Finish();
		REQUIRE(pictures.Device.Render.AddMesh(core::Name(name), shape.Mesh));
		return core::Name(name);
	};
	const core::Name blade = sheet("foliage-picture.blade", true);
	const core::Name board = sheet("foliage-picture.board", false);
	view.CameraFrame = core::CFrame::LookAt(parts[1].Frame.Position + back * 9.0f, parts[1].Frame.Position);
	const auto light = [](const std::vector<uint8_t> &pixels) {
		uint64_t total = 0;
		for (size_t pixel = 0; pixel < pixels.size(); pixel += 4)
			total += pixels[pixel + 1];
		return double(total);
	};
	const auto dark = asPlant(blade, "leaf-dark.bmp"), wood = asPlant(board, "bark-dark.bmp");
	world.Look().Translucency = 1.0f;
	const auto glowing = asPlant(blade, "leaf-glowing.bmp");
	CHECK(FoliageDiffering(dark, glowing, 12) > 500);
	CHECK(light(glowing) > light(dark));
	CHECK(FoliageDiffering(wood, asPlant(board, "bark-glowing.bmp"), 2) == 0);
	view.CameraFrame = front;

	// The wind moves what the vertices say and not what the species says.
	world.Look().WindStrength = 2.0f;
	view.Wind = core::Vector3{12.0f, 0.0f, 0.0f};
	CHECK(FoliageDiffering(still, asPlant(bark, "bark-wind.bmp"), 2) == 0);
	world.Look().WindStrength = 0.0f;
	CHECK(FoliageDiffering(still, asPlant(loose, "loose-wind.bmp"), 12) > 500);
}

TEST_CASE("plants give way to who walks through them and stand up after", "[render][foliage][bend][gpu]") {
	FoliagePictures pictures;
	Renderer &renderer = pictures.Device.Render;
	const auto mesh = [&](const char *name, test::FoliageShape shape) {
		REQUIRE(renderer.AddMesh(core::Name(name), shape.Mesh));
		return core::Name(name);
	};
	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {12.0f, 0.5f, 12.0f};

	FoliageWorld world;
	world.Look().Meshes[0] = mesh("foliage-bend.grass", test::FoliageGrassShape(14));
	world.Look().BendStrength = 1.0f;
	std::vector<scene::FoliageInstance> plants;
	test::FoliageChance chance{7};
	for (int plant = 0; plant < 900; ++plant)
		plants.push_back(
			scene::MakeFoliageInstance(
				core::CFrame(core::Vector3{chance(-6.0f, 6.0f), 0.0f, chance(-5.0f, 5.0f)}) *
					core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f),
				chance(0.8f, 1.2f),
				{0.4f, 0.8f, 0.3f}
			)
		);
	REQUIRE(scene::AddFoliage(world.Store, world.Field, core::Name("Tree"), plants));

	View view = pictures.Look();
	view.CameraFrame = core::CFrame::LookAt({0.0f, 7.0f, 7.0f}, {0.0f, 0.0f, 0.0f});
	view.Instances = {&floor, 1};
	view.Foliage = world.Collect();
	view.Wind = core::Vector3{};
	double seconds = 10.0;
	// What rests or rises does it in long steps of time, which come to the same as short ones.
	constexpr double LONG = 0.25;
	const auto take = [&](uint32_t frames, const char *name, double step = 1.0 / 60.0) {
		std::vector<uint8_t> pixels;
		for (uint32_t frame = 0; frame < frames; ++frame) {
			renderer.SetAnimationTime(seconds += step);
			if (frame + 1 == frames)
				pixels = pictures.Take(view, 1, name);
			else
				REQUIRE(renderer.Render({&view, 1}, pictures.Overlay, nullptr, false).Submitted);
		}
		return pixels;
	};
	const auto quiet = [&] {
		return renderer.TextureAnimationSignature(1.0) == renderer.TextureAnimationSignature(2.0);
	};
	const auto still = take(3, "bend-still.bmp");
	CHECK(quiet());

	std::vector<FoliageBender> walkers{{ecs::Entity{77}, {-4.0f, 0.0f, 0.0f}, 1.7f}};
	const auto walk = [&](float to, uint32_t frames, const char *name) {
		const float from = walkers[0].Feet.X;
		std::vector<uint8_t> pixels;
		for (uint32_t frame = 1; frame <= frames; ++frame) {
			walkers[0].Feet.X = from + (to - from) * float(frame) / float(frames);
			view.FoliageBenders = walkers;
			pixels = take(1, name);
		}
		return pixels;
	};
	// How many pixels changed in each column.
	const auto columns = [&](const std::vector<uint8_t> &pixels) {
		std::vector<size_t> count(pictures.Target.Width);
		for (size_t pixel = 0; pixel < still.size() / 4; ++pixel) {
			bool differs = false;
			for (size_t channel = 0; channel < 3; ++channel)
				differs |= std::abs(int(still[pixel * 4 + channel]) - int(pixels[pixel * 4 + channel])) > 12;
			count[pixel % count.size()] += differs;
		}
		return count;
	};
	// And left and right of the middle.
	const auto sides = [&](const std::vector<uint8_t> &pixels) {
		const std::vector<size_t> count = columns(pixels);
		const auto middle = count.begin() + std::ptrdiff_t(count.size() / 2);
		return std::array{
			std::accumulate(count.begin(), middle, size_t(0)), std::accumulate(middle, count.end(), size_t(0))
		};
	};

	// Everybody leaves and the plants stand as they did, so the next ones find them so.
	const auto clear = [&] {
		view.FoliageBenders = {};
		CHECK(FoliageDiffering(still, take(8, "bend-risen.bmp", LONG), 0) == 0);
		CHECK(quiet());
	};

	// Only round the feet, and rising in their own time.
	{
		// Every frame is a new picture while the feet move, and the plants far off
		// stand as they did.
		const auto left = sides(walk(-3.0f, 24, "bend-left.bmp"));
		CHECK(left[0] > 800);
		CHECK(left[1] == 0);
		CHECK_FALSE(quiet());
		const auto walked = walk(3.0f, 60, "bend-right.bmp");
		CHECK(sides(walked)[1] > 800);
		// The trail behind is still down, and gone when they rest. So it is what lies left of
		// all that the resting feet bend.
		const auto resting = take(16, "bend-rested.bmp", LONG);
		const auto rested = sides(resting);
		CHECK(rested[1] > 800);
		const std::vector<size_t> bent = columns(resting), before = columns(walked);
		const auto feet = std::ranges::find_if(bent, [](size_t count) { return count != 0; }) - bent.begin();
		const size_t trail = std::accumulate(before.begin(), before.begin() + feet, size_t(0));
		INFO(trail << " pixels of the trail are left of column " << feet);
		CHECK(trail > 40);
		CHECK(quiet());
		// They are gone. The plants rise, and stand exactly as before.
		view.FoliageBenders = {};
		const auto rising = sides(take(12, "bend-rising.bmp"));
		CHECK_FALSE(quiet());
		CHECK(rising[1] > 100);
		CHECK(rising[1] < rested[1]);
		clear();
	}

	// Behind a slow walker as much as ahead of one.
	{
		walkers[0].Feet = {-0.15f, 0.0f, 0.0f};
		const auto count = sides(walk(0.0f, 30, "bend-slow.bmp"));
		INFO(count[0] << " behind, " << count[1] << " ahead");
		CHECK(float(count[0]) > 0.75f * float(count[1]));
		clear();
	}

	// Not for a species that does not bend, nor for feet above or below.
	{
		walkers[0].Feet = {0.0f, 30.0f, 0.0f};
		view.FoliageBenders = walkers;
		CHECK(FoliageDiffering(still, take(2, "bend-above.bmp", LONG), 0) == 0);
		walkers[0].Feet = {0.0f, -6.0f, 0.0f};
		CHECK(FoliageDiffering(still, take(2, "bend-below.bmp", LONG), 0) == 0);
		walkers[0].Feet = {};
		const size_t whole = FoliageDiffering(still, take(2, "bend-middle.bmp", LONG), 12);
		CHECK(whole > 800);
		world.Look().BendStrength = 0.4f;
		view.Foliage = world.Collect();
		const size_t less = FoliageDiffering(still, take(2, "bend-less.bmp"), 12);
		CHECK(less > 200);
		world.Look().BendStrength = 0.0f;
		view.Foliage = world.Collect();
		CHECK(FoliageDiffering(still, take(2, "bend-none.bmp"), 0) == 0);
		world.Look().BendStrength = 1.0f;
		view.Foliage = world.Collect();
		clear();
	}

	// A crowd costs no more than the nearest, and nobody leaves with a jump.
	{
		walkers.clear();
		for (uint32_t body = 0; body < 200; ++body)
			walkers.push_back({ecs::Entity{100 + body}, {float(body) * 0.9f - 5.0f, 0.0f, 0.0f}, 1.7f});
		view.FoliageBenders = walkers;
		const auto crowd = take(2, "bend-crowd.bmp", LONG);
		const auto pressed = sides(crowd);
		CHECK(pressed[0] > 800);
		CHECK(pressed[1] > 800);
		// In whatever order they are listed.
		std::ranges::reverse(walkers);
		CHECK(FoliageDiffering(crowd, take(2, "bend-reversed.bmp"), 0) == 0);
	}
}

// An impostor does not bend. A plant that still did as it faded into one would
// jump up there.
TEST_CASE("a plant stands up before it becomes an impostor", "[render][foliage][bend][gpu]") {
	FoliagePictures pictures;
	Renderer &renderer = pictures.Device.Render;
	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {12.0f, 0.5f, 12.0f};
	// A tree as low as a bush: blades of grass are too thin to get an impostor.
	const core::Name bush("foliage-upright.bush");
	assets::MeshData mesh = test::FoliageTreeShape(48).Mesh;
	for (assets::MeshVertex &vertex : mesh.Vertices)
		for (float &along : vertex.Position)
			along *= 0.12f;
	mesh.ComputeBounds();
	REQUIRE(renderer.AddMesh(bush, mesh));
	View view = pictures.Look();
	const core::Vector3 eye{0.0f, 2.0f, 6.0f};
	view.CameraFrame = core::CFrame::LookAt(eye, {0.0f, 0.3f, 0.0f});
	view.Instances = {&floor, 1};
	view.Wind = core::Vector3{};

	struct Case {
		float Scale, FieldOfView;
	};
	// As large as authored, twice that, and through a long lens.
	for (const Case &at : {Case{1.0f, 1.22f}, Case{2.0f, 1.22f}, Case{1.0f, 0.5f}}) {
		INFO("scale " << at.Scale << ", field of view " << at.FieldOfView);
		view.Camera.FieldOfViewRadians = at.FieldOfView;
		// One clump, narrow enough to be all as far away.
		FoliageWorld world;
		world.Look().Meshes[0] = bush;
		world.Look().BendStrength = 1.0f;
		std::vector<scene::FoliageInstance> plants;
		test::FoliageChance chance{5};
		for (int plant = 0; plant < 24; ++plant)
			plants.push_back(
				scene::MakeFoliageInstance(
					core::CFrame(core::Vector3{chance(-0.8f, 0.8f), 0.0f, chance(-0.05f, 0.05f)}), at.Scale
				)
			);
		REQUIRE(scene::AddFoliage(world.Store, world.Field, core::Name("Tree"), plants));
		const float lens = std::tan(at.FieldOfView * 0.5f) / std::tan(0.61f);
		const float away = eye.Magnitude() * lens / at.Scale;

		double seconds = 10.0;
		const std::vector<FoliageBender> walker{{ecs::Entity{77}, {0.5f, 0.0f, 0.3f}, 1.7f}};
		const auto pushed = [&](float impostors, const char *name) {
			world.Look().ImpostorDistance = impostors;
			view.Foliage = world.Collect();
			view.FoliageBenders = {};
			REQUIRE(renderer.Render({&view, 1}, pictures.Overlay, nullptr, false).Submitted);
			const RendererAccess::Impl &state = *RendererAccess::State(renderer);
			for (int tries = 0; tries < 900 && state.Foliage->Counts().Impostors == 0; ++tries) {
				REQUIRE(renderer.Render({&view, 1}, pictures.Overlay, nullptr, false).Submitted);
				SDL_Delay(1);
			}
			REQUIRE(state.Impostors->Refused() == 0);
			std::vector<uint8_t> seen[2];
			for (int walked = 0; walked < 2; ++walked) {
				if (walked == 1) view.FoliageBenders = walker;
				// A second and a quarter: who came is there, and who left is gone.
				for (int frame = 0; frame < 5; ++frame) {
					renderer.SetAnimationTime(seconds += 0.25);
					if (frame < 4)
						REQUIRE(renderer.Render({&view, 1}, pictures.Overlay, nullptr, false).Submitted);
					else
						seen[walked] = pictures.Take(view, 1, name);
				}
			}
			REQUIRE(state.Foliage->Counts().Impostors == 1);
			return FoliageDiffering(seen[0], seen[1], 12);
		};
		// The impostor is baked once a plant is far enough to want it, so that comes
		// first. Then half way into the fade, and a long way before it.
		const size_t past = pushed(away * 0.5f, "upright-past.bmp");
		const size_t fading = pushed(away / (1.0f - 0.5f * scene::IMPOSTOR_FADE), "upright-fading.bmp");
		const size_t near = pushed(away * 4.0f, "upright-near.bmp");
		INFO(near << " near, " << fading << " fading, " << past << " past");
		CHECK(near > 100);
		CHECK(fading == 0);
		CHECK(past == 0);
	}
}

TEST_CASE("a world's characters are who its plants bend away from", "[render][foliage][bend]") {
	FoliageWorld world;
	scene::InstallServices(world.Store);
	std::vector<FoliageBender> benders;
	CollectFoliageBenders(world.Store, benders);
	CHECK(benders.empty());
	scene::CharacterDesc desc;
	desc.Frame = core::CFrame(core::Vector3{3.0f, 1.5f, -2.0f});
	const ecs::Entity model = scene::MakeCharacter(world.Store, desc);
	REQUIRE(model != ecs::NULL_ENTITY);
	CollectFoliageBenders(world.Store, benders);
	REQUIRE(benders.size() == 1);
	CHECK((benders[0].Feet - desc.Frame.Position).Magnitude() < 0.05f);
	CHECK(benders[0].Reach > scene::R6_CAPSULE_RADIUS);
	CHECK(benders[0].Reach < 2.5f);

	// The picture is another one when they move, if there are plants at all.
	View view;
	view.WorldName = core::Name("foliage-benders");
	view.FoliageBenders = benders;
	const uint64_t bare = ScenePresentationSignature(view, {});
	benders[0].Feet.X += 0.1f;
	CHECK(ScenePresentationSignature(view, {}) == bare);
	view.Foliage = world.Collect();
	const uint64_t planted = ScenePresentationSignature(view, {});
	benders[0].Feet.X += 0.1f;
	CHECK(ScenePresentationSignature(view, {}) != planted);

	world.Store.DestroyInstance(model);
	CollectFoliageBenders(world.Store, benders);
	CHECK(benders.empty());
}

TEST_CASE("a world's plants reach its view, read again only when they change", "[render][foliage]") {
	FoliageWorld world;
	const core::Name tree("Tree");
	std::vector<scene::FoliageInstance> plants;
	for (int at = 0; at < 40; ++at)
		plants.push_back(
			scene::MakeFoliageInstance(core::CFrame(core::Vector3{float(at) * 5.0f, 0.0f, 0.0f}))
		);
	REQUIRE(scene::AddFoliage(world.Store, world.Field, tree, plants));
	const auto first = world.Collect();
	REQUIRE(first.size() == 1);
	CHECK(first[0].Source == world.Field);
	CHECK(first[0].Batches.size() == 4);
	REQUIRE(first[0].Species.size() == 1);
	CHECK(first[0].Casts);
	CHECK(first[0].Maximum.X == 195.0f);
	const uint64_t revision = first[0].Revision;

	// Another instance in the world changes nothing, so the picture is kept.
	View view;
	view.WorldName = core::Name("foliage-view");
	const auto signature = [&] {
		view.Foliage = world.Collect();
		return ScenePresentationSignature(view, {});
	};
	const uint64_t still = signature();
	const ecs::Entity other = world.Store.CreateInstance(scene::FoliageFieldClass(), "Other");
	CHECK(world.Collect()[0].Revision == revision);
	world.Store.DestroyInstance(other);
	CHECK(signature() == still);

	// A species that goes leaves its batches waiting, and one of that name
	// anywhere brings them back.
	const scene::FoliageSpecies look = world.Look();
	world.Store.DestroyInstance(world.Species);
	const uint64_t without = signature();
	CHECK(world.Views[0].Batches.size() == 4);
	CHECK_FALSE(world.Views[0].Casts);
	CHECK(without != still);
	const ecs::Entity again = world.Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	world.Store.Set(again, look);
	CHECK(signature() == still);

	// A generated field is built by being shown.
	scene::RegisterFoliageGenerator(core::Name("foliage-picture-row"), [&](const scene::FoliageRequest &) {
		return scene::BatchFoliage(tree, plants);
	});
	const ecs::Entity made = world.Store.CreateInstance(scene::FoliageFieldClass(), "Made");
	world.Store.Set(made, scene::Transform{});
	world.Store.GetMutable<scene::FoliageField>(made)->Generator = core::Name("foliage-picture-row");
	const auto both = world.Collect();
	REQUIRE(both.size() == 2);
	CHECK(both[1].Batches.size() == 4);

	// One field that changes leaves the other's copy alone.
	const uint64_t quiet = both[1].Revision, moved = both[0].Revision;
	const scene::FoliageBatch *const kept = both[1].Batches.data();
	world.Store.GetMutable<scene::FoliageField>(made)->Batches.clear();
	REQUIRE(scene::AddFoliage(world.Store, world.Field, tree, {scene::MakeFoliageInstance({})}));
	REQUIRE(world.Collect().size() == 2);
	CHECK(world.Views[0].Revision != moved);
	CHECK(world.Views[1].Revision == quiet);
	CHECK(world.Views[1].Batches.data() == kept);
	scene::RegisterFoliageGenerator(core::Name("foliage-picture-row"), {});

	world.Store.GetMutable<scene::FoliageField>(world.Field)->Enabled = false;
	REQUIRE(world.Collect().size() == 1);
	CHECK(world.Views[0].Source == made);
}

// The openness of a low plant's leaves stands in for the shadow the sun's maps do not give them.
// Trees and bushes have those maps, and their impostors know nothing of the openness, so there it
// changes no sunlight.
TEST_CASE("a low plant is dark at its foot, and a tree keeps its sunlight", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	FoliageWorld world;
	const auto add = [&](const std::string &name, const assets::MeshData &mesh) {
		REQUIRE(pictures.Device.Render.AddMesh(core::Name(name), mesh));
		return core::Name(name);
	};
	// An upright leaf that faces the eye, open to the sky at its top.
	const auto sheet = [&](const char *name, float foot) {
		test::FoliageShape shape;
		shape.Quad(
			{core::Vector3{-0.5f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f}, {0.5f, 1.0f, 0.0f}, {-0.5f, 1.0f, 0.0f}},
			{0.3f, 0.5f, 0.2f},
			true
		);
		shape.Mesh.ComputeBounds();
		shape.Mesh.Attributes[0][0][3] = shape.Mesh.Attributes[0][1][3] = foot;
		return add(name, shape.Mesh);
	};
	const core::Name shut = sheet("foliage-picture.shut", 0.2f), open = sheet("foliage-picture.open", 1.0f);
	REQUIRE(
		scene::AddFoliage(
			world.Store, world.Field, core::Name("Tree"), {scene::MakeFoliageInstance(core::CFrame{}, 1.0f)}
		)
	);
	View view = pictures.Look();
	view.TransparentBackground = true;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	view.Lighting.Ambient = {};
	view.Lighting.Direction = core::Vector3{0.0f, -0.8f, -0.6f};
	// A plant of this height is four fifths of the picture high.
	view.Camera.FieldOfViewRadians = 2.0f * std::atan(0.625f / 3.0f);
	const auto take =
		[&](const core::Name &mesh, float height, bool casts, float impostor, const char *name) {
			world.Look().Meshes[0] = mesh;
			world.Look().CastShadow = casts;
			world.Look().CullDistance = 50.0f;
			world.Look().ImpostorDistance = impostor;
			view.CameraFrame =
				core::CFrame::LookAt({0.0f, 0.5f * height, 3.0f * height}, {0.0f, 0.5f * height, 0.0f});
			view.Foliage = world.Collect();
			return pictures.Take(view, 3, name);
		};

	// How bright the foot and the top of the leaf are.
	const auto ends = [&](const core::Name &mesh, bool casts, float impostor, const char *name) {
		const auto pixels = take(mesh, 1.0f, casts, impostor, name);
		std::array<double, 2> light{};
		for (size_t end = 0; end < 2; ++end)
			for (size_t row = 0; row < 16; ++row)
				for (size_t column = 150; column < 170; ++column)
					light[end] += pixels[((end == 0 ? 196 : 28) + row) * 320 * 4 + column * 4 + 1];
		return light;
	};
	const auto tall = ends(shut, true, -1.0f, "foot-tall.bmp");
	const auto whole = ends(open, true, -1.0f, "foot-open.bmp");
	const auto low = ends(shut, false, -1.0f, "foot-low.bmp");
	// Through this lens it stands as if 0.89 m away, where the last 12 % before an impostor have
	// begun.
	const auto far = ends(shut, false, 0.95f, "foot-far.bmp");
	INFO("tall " << tall[0] << ", open " << whole[0] << ", low " << low[0] << ", far " << far[0]);
	REQUIRE(whole[0] > 20.0 * 320.0);
	CHECK(std::abs(tall[0] / whole[0] - 1.0) < 0.03);
	CHECK(low[0] < whole[0] * 0.6);
	CHECK(low[1] > whole[1] * 0.8);
	CHECK(far[0] > whole[0] * 0.9);

	// A fern casts a shadow as a bush does, and is low all the same. The light of a grown plant
	// is held against the same one with every leaf open to the sky.
	const auto kept = [&](const std::string &species) {
		assets::MeshData mesh = test::GrownSpecies(species.c_str());
		const float height = mesh.Maximum.Y;
		std::array<double, 2> light{};
		for (size_t opened = 0; opened < 2; ++opened) {
			if (opened == 1)
				for (auto &paint : mesh.Attributes[0])
					paint[3] = 1.0f;
			const std::string name = "foot-" + species + (opened == 1 ? "-open" : "");
			const auto pixels = take(add(name, mesh), height, true, -1.0f, (name + ".bmp").c_str());
			double covered = 0.0;
			for (size_t at = 0; at < pixels.size(); at += 4)
				if (pixels[at + 3] > 127) light[opened] += pixels[at + 1], ++covered;
			REQUIRE(covered > 2000.0);
			light[opened] /= covered;
		}
		REQUIRE(light[1] > 20.0);
		return light[0] / light[1];
	};
	const double fern = kept("Fern"), hazel = kept("Hazel");
	INFO("of its sunlight a fern keeps " << fern << ", a hazel " << hazel);
	if (std::getenv("FOLIAGE_PICTURES") != nullptr) std::printf("fern %.3f, hazel %.3f\n", fern, hazel);
	CHECK(fern < 0.85);
	CHECK(std::abs(hazel - 1.0) < 0.02);
}

TEST_CASE("bark and veins show close by and leave a plant its light", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	FoliageWorld world;
	REQUIRE(
		scene::AddFoliage(
			world.Store, world.Field, core::Name("Tree"), {scene::MakeFoliageInstance(core::CFrame{}, 1.0f)}
		)
	);
	View view = pictures.Look();
	view.TransparentBackground = true;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	view.Lighting.Ambient = {};
	view.Lighting.Direction = core::Vector3{0.0f, -0.6f, -0.8f};
	world.Look().CullDistance = 100.0f;
	world.Look().CastShadow = true;
	world.Look().ImpostorDistance = -1.0f;

	// A sheet two metres high, turned so that it meets the pattern as a round trunk does: its mean light and
	// how far its pixels are from it, as a share. Last how many pixels it covers.
	struct Seen {
		double Light = 0.0, Spread = 0.0, Pixels = 0.0;
	};
	// `pieces` is how many leaves lie side by side in it, and as many one over the other.
	const auto look = [&](const char *name, float tissue, bool placed, float away, int pieces = 1) {
		test::FoliageShape shape;
		const auto at = [&](int across, int up) {
			const float share = float(across) / float(pieces) * 2.0f - 1.0f;
			return core::Vector3{share, 2.0f * float(up) / float(pieces), -0.6f * share};
		};
		for (int up = 0; up < pieces; ++up)
			for (int across = 0; across < pieces; ++across)
				shape.Quad(
					{at(across, up), at(across + 1, up), at(across + 1, up + 1), at(across, up + 1)},
					{0.12f, 0.1f, 0.08f}
				);
		for (size_t index = 0; index < shape.Mesh.Vertices.size(); ++index) {
			const size_t corner = index % 4;
			shape.Mesh.Attributes[1][index][3] = tissue;
			if (!placed) continue;
			shape.Mesh.Vertices[index].TexCoord[0] = corner == 1 || corner == 2 ? 1.0f : 0.0f;
			shape.Mesh.Vertices[index].TexCoord[1] = corner >= 2 ? 1.0f : 0.0f;
		}
		shape.Mesh.ComputeBounds();
		const std::string file = std::string("detail-") + name + (away > 10.0f ? "-far.bmp" : ".bmp");
		REQUIRE(pictures.Device.Render.AddMesh(core::Name(file), shape.Mesh));
		world.Look().Meshes[0] = core::Name(file);
		view.CameraFrame = core::CFrame::LookAt({0.0f, 1.0f, away}, {0.0f, 1.0f, 0.0f});
		view.Foliage = world.Collect();
		const auto pixels = pictures.Take(view, 3, file.c_str());
		Seen seen;
		double count = 0.0, squares = 0.0;
		for (size_t at = 0; at < pixels.size(); at += 4) {
			if (pixels[at + 3] < 250) continue;
			// Light and not the picture's code for it.
			const double light = std::pow(pixels[at + 1] / 255.0, 2.2);
			seen.Light += light, squares += light * light, ++count;
		}
		// A sheet at twenty metres is three hundred pixels, and sprays cover a third of it.
		REQUIRE(count > 60.0);
		seen.Light /= count;
		seen.Pixels = count;
		seen.Spread = std::sqrt(std::max(squares / count - seen.Light * seen.Light, 0.0)) / seen.Light;
		return seen;
	};

	const Seen plain = look("plain", -1.0f, true, 3.0f), distant = look("plain", -1.0f, true, 20.0f);
	const Seen bare = look("bare-leaf", 1.0f, false, 3.0f);
	REQUIRE(plain.Light > 0.01);
	CHECK(plain.Spread < 0.15);
	// A leaf whose mesh does not say where its rib is has none.
	CHECK(std::abs(bare.Spread - plain.Spread) < 0.02);
	struct Kind {
		const char *Name;
		float Tissue;
		double Least;
	};
	for (const Kind &kind :
		 {Kind{"oak", 0.0f, 0.3}, {"birch", 0.765f, 0.3}, {"palm", -0.5f, 0.3}, {"leaf", 1.0f, 0.12}}) {
		const bool leaf = kind.Tissue == 1.0f;
		const Seen near = look(kind.Name, kind.Tissue, true, 3.0f),
				   far = look(kind.Name, kind.Tissue, true, 20.0f);
		const double same = leaf ? bare.Light : plain.Light;
		if (std::getenv("FOLIAGE_PICTURES") != nullptr)
			std::printf(
				"%s: near %.3f of the light, spread %.3f; far %.3f, spread %.3f\n",
				kind.Name,
				near.Light / same,
				near.Spread,
				far.Light / near.Light * plain.Light / distant.Light,
				far.Spread
			);
		INFO(
			kind.Name << ": near " << near.Light << " of " << same << ", spread " << near.Spread << ", far "
					  << far.Light
		);
		CHECK(near.Spread > kind.Least);
		CHECK(std::abs(near.Light / same - 1.0) < 0.1);
		// The pattern is gone before its pixels are too coarse for it, and takes no light along.
		CHECK(std::abs(far.Light / near.Light * plain.Light / distant.Light - 1.0) < 0.1);
	}

	// A spray has gaps between its small leaves, and far off it is one leaf as large as all of
	// them: the crown keeps its cover and its light. A broad leaf has a rim of its own at any
	// distance. The four corners of a leaf fill half of the sheet, and the host takes this share
	// of them.
	for (const Kind &kind :
		 {Kind{"spray", scene::FOLIAGE_SPRAY, 0.2},
		  {"lobed-spray", scene::FOLIAGE_LOBED_SPRAY, 0.2},
		  {"fine-spray", scene::FOLIAGE_FINE_SPRAY, 0.2},
		  {"needles", scene::FOLIAGE_NEEDLES, 0.12},
		  {"broad-leaf", scene::FOLIAGE_BROAD_LEAF, 0.12}}) {
		const double filled = 0.5 * scene::FoliageFill(kind.Tissue);
		// Eighty small leaves close by, or the draws of a few would be the light of all.
		const Seen near = look(kind.Name, kind.Tissue, true, 3.0f, 3),
				   far = look(kind.Name, kind.Tissue, true, 20.0f, 8);
		// Edges are smoothed, by some drivers over more pixels than by others and the dimmer for it, so
		// only the light of all pixels tells.
		const double sends = near.Pixels * near.Light / (bare.Pixels * bare.Light);
		const double kept = far.Pixels * far.Light / (distant.Pixels * distant.Light) / sends;
		if (std::getenv("FOLIAGE_PICTURES") != nullptr)
			std::printf(
				"%s: sends %.3f of a whole sheet's light, spread %.3f; far off %.3f of that\n",
				kind.Name,
				sends,
				near.Spread,
				kept
			);
		INFO(
			kind.Name << ": sends " << sends << " and should " << filled << ", far off " << kept << " of that"
		);
		CHECK(near.Spread > kind.Least);
		CHECK(std::abs(sends / filled - 1.0) < 0.1);
		CHECK(std::abs(kept - 1.0) < 0.15);
	}
}

TEST_CASE("a meadow far off is one green, and close by dark at its foot", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	FoliageWorld world;
	std::vector<scene::FoliageInstance> plants;
	for (int row = 0; row < 8; ++row)
		for (int column = -12; column <= 12; ++column)
			plants.push_back(
				scene::MakeFoliageInstance(
					core::CFrame(core::Vector3{1.1f * float(column), 1.3f * float(row), -0.4f * float(row)}),
					1.0f
				)
			);
	REQUIRE(scene::AddFoliage(world.Store, world.Field, core::Name("Tree"), plants));
	View view = pictures.Look();
	view.TransparentBackground = true;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	view.Lighting.Ambient = {};
	view.Lighting.Direction = core::Vector3{0.0f, -0.8f, -0.6f};
	world.Look().CastShadow = false;
	world.Look().CullDistance = 500.0f;
	world.Look().ImpostorDistance = -1.0f;

	// An upright leaf that opens to the sky along its length. One whose mesh does not say how
	// far along it a corner is keeps its foot dark at any distance, and is what the other is
	// held against.
	const auto blade = [&](const char *name, bool placed) {
		test::FoliageShape shape;
		shape.Quad(
			{core::Vector3{-0.5f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f}, {0.5f, 1.0f, 0.0f}, {-0.5f, 1.0f, 0.0f}},
			{0.3f, 0.5f, 0.2f},
			true
		);
		for (size_t corner = 0; corner < 4; ++corner) {
			shape.Mesh.Attributes[0][corner][3] = corner < 2 ? 0.12f : 1.0f;
			if (placed) shape.Mesh.Vertices[corner].TexCoord[1] = corner < 2 ? 0.0f : 1.0f;
		}
		shape.Mesh.ComputeBounds();
		REQUIRE(pictures.Device.Render.AddMesh(core::Name(name), shape.Mesh));
		return core::Name(name);
	};
	const std::array meshes{blade("meadow.unplaced", false), blade("meadow.placed", true)};
	const auto take = [&](size_t mesh, float away) {
		world.Look().Meshes[0] = meshes[mesh];
		view.CameraFrame = core::CFrame::LookAt({0.0f, 5.0f, away}, {0.0f, 5.0f, 0.0f});
		view.Foliage = world.Collect();
		const std::string name = std::string("meadow-") + (mesh == 1 ? "placed" : "unplaced") +
								 (away > 10.0f ? "-far.bmp" : ".bmp");
		return pictures.Take(view, 3, name.c_str());
	};
	// The mean light of what is covered, and how far its pixels are from it as a share.
	const auto seen = [](const std::vector<uint8_t> &pixels) {
		double count = 0.0, sum = 0.0, squares = 0.0;
		for (size_t at = 0; at < pixels.size(); at += 4) {
			if (pixels[at + 3] < 250) continue;
			const double light = std::pow(pixels[at + 1] / 255.0, 2.2);
			sum += light, squares += light * light, ++count;
		}
		REQUIRE(count > 400.0);
		const double mean = sum / count;
		REQUIRE(mean > 0.005);
		return std::array{mean, std::sqrt(std::max(squares / count - mean * mean, 0.0)) / mean};
	};
	const auto specks = seen(take(0, 40.0f)), settled = seen(take(1, 40.0f));
	INFO(
		"far off the light is " << settled[0] << " give or take " << settled[1] << ", and unsettled "
								<< specks[0] << " give or take " << specks[1]
	);
	CHECK(specks[1] > 0.3);
	CHECK(settled[1] < 0.4 * specks[1]);
	CHECK(std::abs(settled[0] / specks[0] - 1.0) < 0.2);
	CHECK(FoliageDiffering(take(0, 4.0f), take(1, 4.0f), 2) == 0);
}

TEST_CASE("a plant that ends loses whole leaves and not single pixels", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	FoliageWorld world;
	REQUIRE(
		scene::AddFoliage(
			world.Store, world.Field, core::Name("Tree"), {scene::MakeFoliageInstance(core::CFrame{}, 1.0f)}
		)
	);
	View view = pictures.Look();
	view.TransparentBackground = true;
	view.CameraFrame = core::CFrame::LookAt({0.0f, 1.0f, 3.0f}, {0.0f, 1.0f, 0.0f});
	world.Look().CastShadow = false;
	world.Look().ImpostorDistance = -1.0f;

	// How many pixels a sheet of 64 pieces covers, and how often that changes from one pixel
	// of a row to the next.
	const auto look = [&](bool leaf, float cull, const char *name) {
		test::FoliageShape shape;
		constexpr int SIDE = 8;
		const auto at = [](int across, int up) {
			return core::Vector3{
				2.0f * float(across) / float(SIDE) - 1.0f, 2.0f * float(up) / float(SIDE), 0.0f
			};
		};
		for (int up = 0; up < SIDE; ++up)
			for (int across = 0; across < SIDE; ++across)
				shape.Quad(
					{at(across, up), at(across + 1, up), at(across + 1, up + 1), at(across, up + 1)},
					{0.2f, 0.4f, 0.1f},
					leaf
				);
		shape.Mesh.ComputeBounds();
		const core::Name mesh(name);
		REQUIRE(pictures.Device.Render.AddMesh(mesh, shape.Mesh));
		world.Look().Meshes[0] = mesh;
		world.Look().CullDistance = cull;
		view.Foliage = world.Collect();
		const auto pixels = pictures.Take(view, 3, name);
		std::array<double, 2> found{};
		for (size_t row = 0; row < 240; ++row)
			for (size_t column = 1; column < 320; ++column) {
				const bool here = pixels[(row * 320 + column) * 4 + 3] > 127;
				const bool before = pixels[(row * 320 + column - 1) * 4 + 3] > 127;
				found[0] += here ? 1.0 : 0.0;
				found[1] += here != before ? 1.0 : 0.0;
			}
		return found;
	};
	// The middle of the sheet is this far away, half way through the last 12 % before the end.
	const float end = 3.0f * view.SeenFrom().DetailScale() / 0.94f;
	const auto whole = look(true, 0.0f, "ends-whole.bmp"), leaves = look(true, end, "ends-leaves.bmp"),
			   wood = look(false, end, "ends-wood.bmp");
	INFO(
		"of " << whole[0] << " pixels " << leaves[0] << " are left with " << leaves[1]
			  << " edges, and of wood " << wood[0] << " with " << wood[1]
	);
	REQUIRE(whole[0] > 5000.0);
	for (const auto &half : {leaves, wood}) {
		CHECK(half[0] > 0.3 * whole[0]);
		CHECK(half[0] < 0.7 * whole[0]);
	}
	CHECK(leaves[1] < 0.2 * leaves[0]);
	CHECK(wood[1] > 0.4 * wood[0]);
}
