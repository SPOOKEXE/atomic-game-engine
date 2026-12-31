// Smooth ground drawn: closed from near to the horizon while it streams, edited,
// made of its layers, and the same in a mirror.

#include "../PictureScenes.hpp"
#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "../upscale/UpscaleFrame.hpp"
#include "GroundWorld.hpp"
#include "RendererTestHooks.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.terrainpicture");

namespace {
	// Holds whoever asks for a height while it is shut. It gives up after some seconds, so
	// a frame that does wait fails the test and does not hang it.
	struct {
		std::atomic<bool> Open{true};
		std::atomic<int> Inside{0};
	} Gate;
	float Gated(uint64_t seed, double x, double z) {
		if (!Gate.Open) {
			++Gate.Inside;
			for (int waited = 0; !Gate.Open && waited < 10'000; ++waited)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			Gate.Open = true;
			--Gate.Inside;
		}
		return Rough(seed, x, z);
	}

	// How two pictures of the same ground differ in light. The sky is black.
	struct LightApart {
		size_t Ground = 0, Darker = 0, Lighter = 0;
		LightApart(const std::vector<uint8_t> &fine, const std::vector<uint8_t> &other) {
			const auto light = [](const std::vector<uint8_t> &pixels, size_t at) {
				return int(pixels[at]) + pixels[at + 1] + pixels[at + 2];
			};
			for (size_t at = 0; at < fine.size(); at += 4) {
				Ground += light(fine, at) > 30;
				Darker += light(other, at) < light(fine, at) - 90;
				Lighter += light(other, at) > light(fine, at) + 90;
			}
		}
		std::string Said() const {
			return std::to_string(Ground) + " of ground, " + std::to_string(Darker) + " darker, " +
				   std::to_string(Lighter) + " lighter";
		}
	};

	// Land some kilometres wide whose water gathers in one vale that runs along z.
	float Vale(uint64_t, double x, double z) {
		if (!(std::abs(x) < 9'000.0 && std::abs(z) < 9'000.0)) return -1.0f;
		return float((20.0 + std::abs(x) * 0.03 + (9'000.0 - z) * 0.01) / 1'000.0);
	}

	// The same vale along x and lower, so that its river lies in low land a while before the sea.
	float Brook(uint64_t, double x, double z) {
		if (!(std::abs(x) < 9'000.0 && std::abs(z) < 9'000.0)) return -1.0f;
		return float((44.4 + std::abs(z) * 0.03 - x * 0.01) / 2'400.0);
	}

	// Land without a hill.
	float Level(uint64_t, double, double) {
		return 0.0f;
	}

	// Lets `Reflections` read the plane that holds them.
	void ShowReflections(GroundWorld &world) {
		REQUIRE(world.Device.Render.SetPipeline(
			world.Seen.Pipeline, BuildFrame(Raster() + ExportNode("material-export", "material"))
		));
	}

	// How strongly each pixel reflects, 0 to 255, once the ground has settled.
	std::vector<uint8_t> Reflections(GroundWorld &world) {
		world.Settle();
		const uint64_t token = QueueResourceImage(
			world.Device.Render, world.Seen.Pipeline, core::Name("material-export"), world.Seen.Slot
		);
		REQUIRE(token != 0);
		world.Frame(true);
		for (int tries = 0; tries < 10'000; ++tries) {
			const auto taken = TakeResourceImage(world.Device.Render, token);
			if (!taken) {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				continue;
			}
			REQUIRE(taken->Status == ResourceImageStatus::Ok);
			REQUIRE(taken->Format == ResourceImageFormat::RGBA8_UNorm);
			std::vector<uint8_t> out;
			for (uint32_t y = 0; y < taken->Height; ++y)
				for (uint32_t x = 0; x < taken->Width; ++x)
					out.push_back(std::to_integer<uint8_t>(taken->Pixels[y * taken->RowStride + x * 4 + 3]));
			return out;
		}
		FAIL("no capture of the material plane");
		return {};
	}
}

TEST_CASE(
	"smooth ground is closed to the horizon, also while it streams and is dug", "[render][terrain][gpu]"
) {
	GroundWorld world(640, 360);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().Enabled = true;
	world.Recipe().VerticalExtent = 600.0f;
	world.Settings().Horizon = 20000.0f;
	world.Settings().Detail = 1.0f;
	world.Seen.Camera.FarPlane = 40000.0f;
	world.Seen.Camera.NearPlane = 0.5f;
	world.AddLayer("Grass", {.Colour = {0.1f, 0.35f, 0.05f}, .Index = 0});
	world.AddLayer("Rock", {.Colour = {0.4f, 0.38f, 0.36f}, .MinimumSlope = 30.0f, .Index = 1});

	// A bright plate far below shows through any crack.
	scene::DrawInstance plate;
	plate.Source = 1;
	plate.Frame.Position = {0.0f, -2500.0f, 0.0f};
	plate.HalfExtent = {30000.0f, 1.0f, 30000.0f};
	plate.Tint = {1.0f, 0.0f, 1.0f};
	plate.CastShadow = false;
	world.Seen.Instances = {&plate, 1};
	const auto cracks = [](const std::vector<uint8_t> &pixels) {
		return Count(pixels, [](int red, int green, int blue) {
			return red > green + 25 && blue > green + 25;
		});
	};

	// Nothing is there at first, and the plate is seen.
	const core::CFrame above = core::CFrame::LookAt({0.0f, 1500.0f, 0.0f}, {900.0f, 0.0f, 300.0f});
	world.Seen.CameraFrame = above;
	CHECK(cracks(world.Take("terrain-empty.bmp")) > 100'000);
	const size_t frames = world.Settle();
	INFO("settled in " << frames << " frames");
	CHECK(cracks(world.Take("terrain-above.bmp")) == 0);
	const TerrainCounts &counts = world.Drawn().Counts();
	CHECK(counts.Chunks > 60);
	CHECK(counts.Triangles > 15'000);
	CHECK(counts.Drawn[size_t(TerrainEye::Camera)] < counts.Chunks);
	CHECK(counts.Drawn[size_t(TerrainEye::SunNear)] > 0);

	// Down to the ground and along it, a frame at a time, it never opens.
	size_t open = 0;
	for (int step = 0; step < 20; ++step) {
		const float along = float(step) * 120.0f;
		const float height = 1500.0f - float(step) * 40.0f;
		world.Seen.CameraFrame = core::CFrame::LookAt({along, height, 0.0f}, {along + 500.0f, 0.0f, 160.0f});
		open += cracks(world.Take("terrain-moving.bmp"));
	}
	CHECK(open == 0);

	// A shaft appears where one is dug, within a few frames, and only there.
	std::array<double, 3> spot{};
	REQUIRE(
		scene::TerrainHit(
			scene::TerrainSnapshotOf(world.Store), {40.0, 2000.0, 10.0}, {0.0f, -1.0f, 0.0f}, 4000.0, spot
		)
	);
	const core::Vector3 at{float(spot[0]), float(spot[1]), float(spot[2])};
	world.Seen.CameraFrame = core::CFrame::LookAt(at + core::Vector3{-26.0f, 22.0f, -14.0f}, at);
	world.Settle();
	const auto whole = world.Take("terrain-whole.bmp");
	REQUIRE(
		scene::EditTerrain(
			world.Store, {.Kind = scene::TerrainEditKind::Subtract, .Centre = spot, .Extent = {7, 7, 7}}
		)
	);
	const size_t took = world.Settle();
	INFO("the edit took " << took << " frames");
	const auto dug = world.Take("terrain-dug.bmp");
	size_t differ = 0;
	for (size_t pixel = 0; pixel < dug.size(); pixel += 4)
		differ += std::abs(int(dug[pixel + 1]) - int(whole[pixel + 1])) > 12 ? 1 : 0;
	CHECK(differ > 4'000);
	CHECK(differ < 120'000);
	CHECK(cracks(dug) == 0);
	// Still ground asks for no more frames.
	world.Frame();
	world.Frame();
	CHECK(TerrainMotionSignature(*RendererAccess::State(world.Device.Render), 0.0) == 0);
}

TEST_CASE(
	"ground that is looked at again from the same place is not listed again", "[render][terrain][gpu]"
) {
	GroundWorld world(320, 180);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().Enabled = true;
	world.Recipe().VerticalExtent = 300.0f;
	world.AddLayer("Grass", {.Colour = {0.1f, 0.35f, 0.05f}, .Index = 0});
	const core::Vector3 eye{0.0f, 400.0f, 0.0f};
	const core::CFrame ahead = core::CFrame::LookAt(eye, {900.0f, 0.0f, 300.0f});
	const core::CFrame aside = core::CFrame::LookAt(eye, {-300.0f, 0.0f, 900.0f});
	world.Seen.CameraFrame = ahead;
	world.Settle();
	const auto first = world.Take("terrain-list-first.bmp");
	const TerrainCounts &counts = world.Drawn().Counts();
	const auto drawn = counts.Drawn;
	const auto triangles = counts.DrawnTriangles;
	CHECK(drawn[size_t(TerrainEye::Camera)] > 0);
	for (int frame = 0; frame < 3; ++frame) {
		world.Frame();
		CHECK(counts.Looked == 0);
		CHECK(counts.ListBytes == 0);
		CHECK(counts.Drawn == drawn);
		CHECK(counts.DrawnTriangles == triangles);
	}
	CHECK(world.Take("terrain-list-still.bmp") == first);

	// An eye that turns or goes lists what it sees, and sends no place of a chunk again.
	world.Seen.CameraFrame = aside;
	world.Frame();
	CHECK(counts.Looked > 0);
	CHECK(counts.Looked < counts.Chunks * 4);
	const uint64_t turned = counts.ListBytes;
	CHECK(turned > 0);
	CHECK(world.Take("terrain-list-aside.bmp") != first);
	const auto drawsOnly = [&] {
		uint64_t rows = 0;
		for (const uint32_t seen : counts.Drawn)
			rows += seen;
		return counts.ListBytes <= rows * sizeof(SDL_GPUIndexedIndirectDrawCommand);
	};
	CHECK(drawsOnly());
	// Less than the step after which other chunks are picked.
	world.Seen.CameraFrame.Position.X += 3.0f;
	world.Frame();
	CHECK(counts.ListBytes > 0);
	CHECK(drawsOnly());
	world.Seen.CameraFrame.Position.X += 30.0f;
	world.Frame();
	world.Seen.CameraFrame = ahead;
	world.Settle();
	CHECK(world.Take("terrain-list-back.bmp") == first);

	// What a frame carried that never went out is sent again.
	world.Seen.CameraFrame = aside;
	world.Frame();
	world.Frame();
	CHECK(counts.ListBytes == 0);
	world.Seen.CameraFrame = ahead;
	test_support::FrameBatchSubmitFailure.Arm();
	CHECK_FALSE(world.Device.Render.Render({&world.Seen, 1}, world.Overlay, nullptr, false).Submitted);
	test_support::FrameBatchSubmitFailure.Disarm();
	world.Frame();
	CHECK(counts.ListBytes > 0);
	CHECK(world.Take("terrain-list-refused.bmp") == first);

	// Ground that is dug is listed again.
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Kind = scene::TerrainEditKind::Subtract, .Centre = {300.0, 0.0, 100.0}, .Extent = {60, 60, 60}}
		)
	);
	uint64_t sent = 0;
	do {
		world.Frame();
		sent += counts.ListBytes;
		std::this_thread::sleep_for(std::chrono::milliseconds(8));
	} while (!counts.Settled);
	CHECK(sent > 0);
	CHECK(world.Take("terrain-list-dug.bmp") != first);
}

TEST_CASE("layers lie by slope, height, distance and paint, near by and far off", "[render][terrain][gpu]") {
	GroundWorld world(640, 360);
	// A step of two flats with a wall between them.
	const auto box = [&](std::array<double, 3> centre, core::Vector3 half, uint8_t layer) {
		REQUIRE(
			scene::EditTerrain(
				world.Store,
				{.Shape = scene::TerrainBrushShape::Box, .Centre = centre, .Extent = half, .Material = layer}
			)
		);
	};
	box({0, -8, 0}, {100, 8, 60}, scene::TERRAIN_NATURAL);
	box({0, 10, -40}, {100, 10, 20}, scene::TERRAIN_NATURAL);
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Kind = scene::TerrainEditKind::Paint, .Centre = {30, 0, 10}, .Extent = {9, 9, 9}, .Material = 3}
		)
	);
	// Red low flats, green high ones, blue walls and yellow paint.
	world.AddLayer("Low", {.Colour = {0.7f, 0.02f, 0.02f}, .Index = 0});
	world.AddLayer(
		"High", {.Colour = {0.02f, 0.6f, 0.02f}, .MinimumHeight = 14.0f, .HeightBlend = 2.0f, .Index = 1}
	);
	world.AddLayer("Wall", {.Colour = {0.02f, 0.02f, 0.8f}, .MinimumSlope = 60.0f, .Index = 2});
	world.AddLayer("Path", {.Colour = {0.8f, 0.7f, 0.02f}, .Index = 3, .Grows = false});
	world.Seen.Camera.FarPlane = 4000.0f;
	std::vector<uint8_t> last;
	const auto shares = [&](const char *name) {
		world.Settle();
		last = world.Take(name);
		const std::vector<uint8_t> &pixels = last;
		return std::array{
			Count(pixels, [](int r, int g, int b) { return r > 2 * g + 20 && r > 2 * b + 20; }),
			Count(pixels, [](int r, int g, int b) { return g > 2 * r + 20 && g > 2 * b + 20; }),
			Count(pixels, [](int r, int g, int b) { return b > 2 * r + 20 && b > 2 * g + 20; }),
			Count(pixels, [](int r, int g, int b) {
				return r > 2 * b + 20 && g > 2 * b + 20 && g * 3 > r * 2;
			}),
		};
	};
	for (const float away : {1.0f, 9.0f}) {
		INFO("away " << away);
		world.Seen.CameraFrame =
			core::CFrame::LookAt(core::Vector3{0.0f, 45.0f, 75.0f} * away, {0.0f, 4.0f, -10.0f});
		world.Seen.Camera.FieldOfViewRadians = away > 1.0f ? 0.13f : 1.1f;
		const auto [low, high, wall, path] = shares(away > 1.0f ? "layers-far.bmp" : "layers-near.bmp");
		CHECK(low > 10'000);
		CHECK(high > 3'000);
		CHECK(wall > 3'000);
		CHECK(path > 800);
		// Ground well inside a layer's range is that layer alone: the wall is blue
		// with no red of the flats in it. Far off a cell is half as high as the wall,
		// and its normal leans.
		const size_t mixed = Count(last, [](int r, int g, int b) {
			return r > 60 && b > 60 && r < 2 * b && b < 2 * r && g < 60;
		});
		if (away == 1.0f) CHECK(mixed < 300);
	}
}

TEST_CASE(
	"far grass stands on its own layer past the last plant and keeps its colour", "[render][terrain][gpu]"
) {
	constexpr int WIDE = 640, HIGH = 360;
	constexpr float FROM = 90.0f, TALL = 1.2f;
	GroundWorld world(WIDE, HIGH);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().Enabled = true;
	world.Recipe().VerticalExtent = 300.0f;
	world.Settings().Horizon = 4000.0f;
	const ecs::Entity grass = world.AddLayer("Grass", {.Colour = {0.1f, 0.35f, 0.05f}, .Index = 0});
	world.AddLayer(
		"Rock", {.Colour = {0.45f, 0.42f, 0.4f}, .MinimumSlope = 11.0f, .SlopeBlend = 1.0f, .Index = 1}
	);
	// A wood that is seen only from far off takes no grass from the ground near by.
	world.AddLayer("Far wood", {.Colour = {0.1f, 0.35f, 0.05f}, .From = 6000.0f, .Index = 2});
	std::array<double, 3> foot{};
	REQUIRE(
		scene::TerrainHit(
			scene::TerrainSnapshotOf(world.Store), {0.0, 2000.0, 0.0}, {0.0f, -1.0f, 0.0f}, 4000.0, foot
		)
	);
	const core::Vector3 eye{float(foot[0]), float(foot[1]) + 14.0f, float(foot[2])};
	world.Seen.CameraFrame = core::CFrame::LookAt(eye, eye + core::Vector3{160.0f, -14.0f, 90.0f});
	world.Seen.Camera.FarPlane = 8000.0f;
	const auto turf = [&](float height, float from) {
		auto *const layer = world.Store.GetMutable<scene::TerrainLayer>(grass);
		layer->TurfHeight = height;
		layer->TurfFrom = from;
		world.Settle();
	};
	turf(0.0f, FROM);
	const TerrainCounts &counts = world.Drawn().Counts();
	CHECK(counts.TurfTriangles == 0);
	const auto bare = world.Take("terrain-turf-none.bmp");
	// Chunks that lie wholly under where a layer grows get no slices of its grass, and the ones
	// it is painted on do. The first layer lies under all the others.
	{
		TerrainRulesUniforms rules;
		TerrainTurfUniforms tall;
		tall.Rows[1].x = TALL;
		rules.Rows[1].Slope.w = 1.0f;
		rules.Rows[1].Height = {10.0f, 40.0f, 2.0f, 0.0f};
		CHECK(TerrainMayHaveTurf(tall, rules, 0, 0.0, 9.0));
		CHECK(TerrainMayHaveTurf(tall, rules, 0, 41.0, 90.0));
		CHECK_FALSE(TerrainMayHaveTurf(tall, rules, 0, 0.0, 7.5));
		CHECK_FALSE(TerrainMayHaveTurf(tall, rules, 0, 42.5, 90.0));
		CHECK_FALSE(TerrainMayHaveTurf(tall, rules, 1u << 2, 0.0, 7.5));
		CHECK(TerrainMayHaveTurf(tall, rules, 1u << 1, 0.0, 7.5));
		rules.Rows[1].Slope.w = 0.0f;
		CHECK_FALSE(TerrainMayHaveTurf(tall, rules, 0, 0.0, 90.0));
		tall.Rows[0].x = TALL;
		CHECK(TerrainMayHaveTurf(tall, rules, 0, 0.0, 7.5));
	}
	// Grass that starts past where it is a pixel tall is none.
	turf(TALL, 3900.0f);
	CHECK(world.Take("terrain-turf-beyond.bmp") == bare);
	turf(TALL, FROM);
	const auto grown = world.Take("terrain-turf.bmp");
	INFO(counts.TurfTriangles << " triangles of far grass over " << counts.DrawnTriangles[0] << " of ground");
	CHECK(counts.TurfTriangles > 0);
	CHECK(counts.TurfTriangles < counts.DrawnTriangles[0] * 6);

	// How far a pixel is told from its neighbours, over what is green in the bare picture.
	double greenBefore = 0.0, greenAfter = 0.0, roughBefore = 0.0, roughAfter = 0.0;
	size_t green = 0, stone = 0, stoneApart = 0, nearApart = 0;
	for (int row = 0; row + 1 < HIGH; ++row)
		for (int column = 0; column + 1 < WIDE; ++column) {
			const size_t at = size_t(row * WIDE + column) * 4;
			const auto lit = [&](const std::vector<uint8_t> &pixels, size_t pixel) {
				return int(pixels[pixel]) + pixels[pixel + 1] + pixels[pixel + 2];
			};
			const bool apart = std::abs(lit(bare, at) - lit(grown, at)) > 12;
			// The lowest rows are nearer than where grass begins to stand up.
			if (row > HIGH - 40) nearApart += apart ? 1 : 0;
			if (bare[at + 1] > bare[at] + 40) {
				++green;
				greenBefore += lit(bare, at);
				greenAfter += lit(grown, at);
				roughBefore += std::abs(lit(bare, at) - lit(bare, at + size_t(WIDE) * 4));
				roughAfter += std::abs(lit(grown, at) - lit(grown, at + size_t(WIDE) * 4));
			} else if (lit(bare, at) > 60) {
				++stone;
				stoneApart += apart ? 1 : 0;
			}
		}
	INFO(
		green << " green, light " << greenBefore / double(green) << " to " << greenAfter / double(green)
			  << ", rough " << roughBefore / double(green) << " to " << roughAfter / double(green) << "; "
			  << stone << " stone with " << stoneApart << " apart; " << nearApart << " apart near by"
	);
	REQUIRE(green > 20'000);
	CHECK(greenAfter > greenBefore * 0.88);
	CHECK(greenAfter < greenBefore * 1.12);
	CHECK(roughAfter > roughBefore * 1.3);
	// Grass in front of a stone hides its foot.
	CHECK(stoneApart < stone / 4);
	CHECK(nearApart == 0);

	// Plants are drawn between the depth of the ground and its colours. Those a hill hides change
	// nothing, and those before it no pixel but their own.
	{
		REQUIRE(
			world.Device.Render.AddMesh(core::Name("terrain_picture.tree"), FoliageTreeShape(60, 4).Mesh)
		);
		const ecs::Entity field = world.Store.CreateInstance(scene::FoliageFieldClass(), "Field");
		world.Store.Set(field, scene::Transform{});
		const ecs::Entity species = world.Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
		REQUIRE(world.Store.SetParent(species, field));
		auto &kind = *world.Store.GetMutable<scene::FoliageSpecies>(species);
		kind.Meshes[0] = core::Name("terrain_picture.tree");
		kind.AlphaCutoff = kind.WindStrength = kind.WindFlutter = 0.0f;
		kind.ImpostorDistance = -1.0f;
		kind.CastShadow = false;
		std::vector<FoliageFieldView> fields;
		const auto with = [&](float under, const char *name) {
			REQUIRE(scene::SetFoliageBatches(world.Store, field, {}));
			std::vector<scene::FoliageInstance> trees;
			for (int tree = -4; tree <= 4; ++tree) {
				const core::Vector3 off{16.0f - 2.0f * float(tree), -under, 9.0f + 4.0f * float(tree)};
				trees.push_back(scene::MakeFoliageInstance(core::CFrame(eye + off), 0.5f));
			}
			REQUIRE(scene::AddFoliage(world.Store, field, core::Name("Tree"), std::move(trees)));
			CollectFoliage(world.Store, fields);
			world.Seen.Foliage = fields;
			for (int frame = 0; frame < 8; ++frame)
				world.Frame();
			auto picture = world.Take(name);
			size_t changed = 0;
			for (size_t at = 0; at < picture.size(); at += 4)
				changed += std::abs(int(picture[at + 1]) - int(grown[at + 1])) > 8 ? 1 : 0;
			return changed;
		};
		const size_t hidden = with(90.0f, "terrain-turf-trees-under.bmp");
		const size_t standing = with(3.0f, "terrain-turf-trees.bmp");
		INFO("trees change " << hidden << " pixels from under the ground and " << standing << " on it");
		CHECK(hidden == 0);
		CHECK(standing > 500);
		CHECK(standing < size_t(WIDE * HIGH) / 3);
		world.Seen.Foliage = {};
	}

	// Through a doorway high over this place, from a hand before its plane, whoever steps through
	// has seen the same land already: as much grass and in the same light.
	const core::CFrame below = world.Seen.CameraFrame;
	const core::Vector3 up{0.0f, 60.0f, 0.0f};
	const core::CFrame above(below.Position + up, below.Rotation());
	const core::CFrame opening({0.0f, 0.0f, -0.3f});
	scene::WormholeState &pair = world.Seen.Lighting.Wormholes[0];
	pair = PassageScene(scene::WormholeShape::Box, {}, {}, {3.0f, 1.9f});
	pair.FrameA = above * opening;
	pair.FrameB = below * opening;
	world.Seen.Lighting.WormholeCount = 1;
	world.Seen.CameraFrame = above;
	world.Settle();
	const auto through = world.Take("terrain-turf-doorway.bmp");
	CHECK(counts.PictureTurfTriangles > 0);
	double greenThrough = 0.0, roughThrough = 0.0;
	for (int row = 0; row + 1 < HIGH; ++row)
		for (int column = 0; column + 1 < WIDE; ++column) {
			const size_t at = size_t(row * WIDE + column) * 4;
			const auto lit = [&](size_t pixel) {
				return int(through[pixel]) + through[pixel + 1] + through[pixel + 2];
			};
			if (!(bare[at + 1] > bare[at] + 40)) continue;
			greenThrough += lit(at);
			roughThrough += std::abs(lit(at) - lit(at + size_t(WIDE) * 4));
		}
	INFO(
		"through a doorway light " << greenThrough / double(green) << ", rough "
								   << roughThrough / double(green)
	);
	CHECK(greenThrough > greenAfter * 0.96);
	CHECK(greenThrough < greenAfter * 1.04);
	CHECK(roughThrough > roughAfter * 0.85);
	CHECK(roughThrough < roughAfter * 1.15);
}

TEST_CASE(
	"a layer lies in patches of its share, and one for under trees below crowns only",
	"[render][terrain][gpu]"
) {
	constexpr int WIDE = 480, HIGH = 480;
	constexpr float UP = 420.0f, FIELD = 1.0f;
	GroundWorld world(WIDE, HIGH);
	scene::RegisterTerrainGenerator(core::Name("terrain_picture.Level"), Level, true);
	world.Recipe().Generator = core::Name("terrain_picture.Level");
	world.Recipe().VerticalExtent = 100.0f;
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 900.0f;
	world.AddLayer("Ground", {.Colour = {0.7f, 0.1f, 0.05f}, .Index = 0});
	const ecs::Entity over = world.AddLayer("Over", {.Colour = {0.05f, 0.1f, 0.8f}, .Index = 1});
	const auto look = [&](float up, float field) {
		world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, up, 0.01f}, {});
		world.Seen.Camera.FieldOfViewRadians = field;
	};
	world.Seen.Camera.FarPlane = 60'000.0f;
	look(UP, FIELD);
	const auto blue = [](int red, int, int blue) { return blue > red; };
	const auto with = [&](float cover, float patch, float trees, const char *name) {
		auto &layer = *world.Store.GetMutable<scene::TerrainLayer>(over);
		layer.Cover = cover, layer.PatchSize = patch, layer.UnderTrees = trees;
		world.Settle();
		return world.Take(name);
	};
	const double all = double(WIDE) * HIGH;
	CHECK(Count(with(1.0f, 32.0f, 0.0f, "layers-cover-all.bmp"), blue) == size_t(all));
	CHECK(Count(with(0.0f, 32.0f, 0.0f, "layers-cover-none.bmp"), blue) == 0);
	for (const float cover : {0.2f, 0.5f, 0.8f}) {
		const auto picture = with(cover, 16.0f, 0.0f, "layers-cover-some.bmp");
		const double share = double(Count(picture, blue)) / all;
		INFO(cover << " asked for, " << share << " found");
		CHECK(std::abs(share - cover) < 0.08);
		// In patches: hardly a pixel has another neighbour, where grains would have one in three.
		size_t edges = 0;
		for (size_t at = 0; at + 8 < picture.size(); at += 4)
			edges += (picture[at + 2] > picture[at]) != (picture[at + 6] > picture[at + 4]) ? 1 : 0;
		CHECK(double(edges) < all * 0.12);
	}
	// Patches far under a pixel leave their share of the colour, the same in every pixel.
	{
		const auto picture = with(0.5f, 1.0f, 0.0f, "layers-cover-far.bmp");
		const size_t middle = (size_t(HIGH) / 2 * WIDE + WIDE / 2) * 4;
		CHECK(picture[middle] > 60);
		CHECK(picture[middle + 2] > 60);
	}

	// Trees on one side of the picture. None is known of before the plants have a shade.
	look(60.0f, FIELD);
	const auto bare = with(1.0f, 32.0f, 0.3f, "layers-trees-none.bmp");
	CHECK(Count(bare, blue) == 0);
	REQUIRE(world.Device.Render.AddMesh(core::Name("terrain_picture.tree"), FoliageTreeShape(60, 4).Mesh));
	const ecs::Entity field = world.Store.CreateInstance(scene::FoliageFieldClass(), "Field");
	world.Store.Set(field, scene::Transform{});
	const ecs::Entity species = world.Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	REQUIRE(world.Store.SetParent(species, field));
	{
		auto &kind = *world.Store.GetMutable<scene::FoliageSpecies>(species);
		kind.Meshes[0] = core::Name("terrain_picture.tree");
		kind.AlphaCutoff = kind.WindStrength = kind.WindFlutter = 0.0f;
		kind.ImpostorDistance = -1.0f;
		kind.CrownShade = 1.0f;
	}
	std::vector<scene::FoliageInstance> trees;
	for (int x = -10; x < -1; ++x)
		for (int z = -10; z < 10; ++z)
			trees.push_back(scene::MakeFoliageInstance(core::CFrame({float(x) * 3, 0, float(z) * 3}), 1.4f));
	REQUIRE(scene::AddFoliage(world.Store, field, core::Name("Tree"), std::move(trees)));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(world.Store, fields);
	world.Seen.Foliage = fields;
	for (int frame = 0; frame < 8; ++frame)
		world.Frame();
	// From above one sees ground only between the outermost trees. The leaves are neither red nor blue.
	const auto shaded = world.Take("layers-trees.bmp");
	size_t under = 0, open = 0;
	for (int row = HIGH / 4; row < HIGH * 3 / 4; ++row)
		for (int column = 0; column < WIDE; ++column) {
			const uint8_t *pixel = &shaded[size_t(row * WIDE + column) * 4];
			const bool mould = pixel[2] > pixel[0] + 20 && pixel[2] > pixel[1] + 20;
			(column < WIDE / 2 ? under : open) += mould ? 1 : 0;
		}
	INFO(under << " under the outer trees, " << open << " in the open");
	CHECK(under > 300);
	CHECK(open == 0);
}

TEST_CASE("a layer near water keeps to the bed and the banks of a river", "[render][terrain][gpu]") {
	constexpr int WIDE = 640, HIGH = 360;
	// The edge wanders in waves of 16 and 64 metres, so the picture has to be wider than one.
	constexpr float NEAR = 3.0f, UP = 160.0f, FIELD = 0.6f;
	GroundWorld world(WIDE, HIGH);
	// One river, which grows in a moment where those of an island take seconds. It runs along the
	// wide side of the picture.
	scene::RegisterTerrainGenerator(core::Name("terrain_picture.Brook"), Brook, true);
	world.Recipe().Generator = core::Name("terrain_picture.Brook");
	world.Recipe().Seed = 7;
	world.Recipe().VerticalExtent = 2'400.0f;
	world.Recipe().Enabled = true;
	world.Settings().RiverCatchment = 16.0f;
	// All of the picture lies within 200 metres.
	world.Settings().Horizon = 250.0f;
	world.Settings().Detail = 1.0f;
	world.AddLayer("Ground", {.Colour = {0.7f, 0.1f, 0.05f}, .Index = 0});
	world.AddLayer("Stones", {.Colour = {0.05f, 0.1f, 0.8f}, .NearWater = NEAR, .Index = 1});
	const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(world.Store);
	REQUIRE(ground.Rivers != nullptr);
	// Low land, so that the banks lie nearly level.
	const auto points = ground.Rivers->Points();
	const auto river = std::ranges::find_if(points, [](const scene::RiverPoint &point) {
		return point.Width > 8.0f && point.Y > 5.0f && point.Y < 60.0f;
	});
	REQUIRE(river != points.end());
	world.Seen.CameraFrame =
		core::CFrame::LookAt({river->X, river->Y + UP, river->Z + 0.01f}, {river->X, river->Y, river->Z});
	world.Seen.Camera.FieldOfViewRadians = FIELD;
	world.Seen.Camera.FarPlane = 4000.0f;
	world.Settle();
	const std::vector<uint8_t> picture = world.Take("layers-river.bmp");
	const double metres = 2.0 * UP * std::tan(FIELD * 0.5) / HIGH;
	size_t stones = 0, land = 0, wrong = 0;
	// By whole metres from the water: how many pixels, and how many of stones.
	std::array<std::array<size_t, 2>, 7> strip{};
	for (int row = 0; row < HIGH; ++row)
		for (int column = 0; column < WIDE; ++column) {
			const double x = river->X + (column + 0.5 - WIDE * 0.5) * metres;
			const double z = river->Z + (row + 0.5 - HIGH * 0.5) * metres;
			scene::RiverShore shore;
			const float away = ground.Rivers->ShoreAt(x, z, shore) ? shore.Away : 100.0f;
			// The strip is wider here and narrower there, its edge fades, and high banks are
			// not where a level plane has them.
			const uint8_t *pixel = &picture[size_t(row * WIDE + column) * 4];
			const bool blue = pixel[2] > pixel[0];
			if (away > 0.0f && away < 7.0f) {
				++strip[size_t(away)][0];
				strip[size_t(away)][1] += blue ? 1 : 0;
				continue;
			}
			++(away < NEAR ? stones : land);
			wrong += blue != (away < NEAR) ? 1 : 0;
		}
	INFO(stones << " pixels of stones, " << land << " of land, " << wrong << " wrong");
	CHECK(stones > 5'000);
	CHECK(land > 50'000);
	CHECK(wrong < (stones + land) / 100);
	// At one distance from the water there are stones in one place and none in another.
	const auto covered = [&](size_t away) {
		return double(strip[away][1]) / double(std::max<size_t>(strip[away][0], 1));
	};
	INFO(
		covered(1) << ", " << covered(2) << ", " << covered(3) << ", " << covered(4)
				   << " covered from 1, 2, 3 and 4 metres"
	);
	// An edge that keeps one distance covers 0.95 and 0.09 of these two, and one a metre further out
	// 0.89 and 0.44.
	CHECK(covered(1) > 0.5);
	CHECK(covered(2) < 0.87);
	CHECK(covered(4) > 0.13);
	CHECK(covered(4) < 0.33);
}

TEST_CASE(
	"rivers past the reach of real water lie on the ground whole and shine as water does",
	"[render][terrain][gpu]"
) {
	constexpr int WIDE = 640, HIGH = 360;
	GroundWorld world(WIDE, HIGH);
	ShowReflections(world);
	scene::RegisterTerrainGenerator(core::Name("terrain_picture.Vale"), Vale, true);
	world.Recipe().Generator = core::Name("terrain_picture.Vale");
	world.Recipe().VerticalExtent = 1'000.0f;
	world.Recipe().Enabled = true;
	world.Settings().RiverCatchment = 16.0f;
	world.Settings().Horizon = 6'500.0f;
	const ecs::Entity layer = world.AddLayer("Ground", {.Colour = {0.5f, 0.25f, 0.05f}, .Index = 0});
	const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(world.Store);
	REQUIRE(ground.Rivers != nullptr);
	const auto shown = [&](double x, double z) {
		return core::Vector3{float(x), ground.Rivers->Carve(x, z, Vale(0, x, z) * 1'000.0f), float(z)};
	};
	// High up and off to one side, so that the river is past the start of them.
	const core::CFrame look = core::CFrame::LookAt({4'600.0f, 3'000.0f, 3'000.01f}, shown(0.0, 3'000.0));
	world.Seen.CameraFrame = look;
	world.Seen.Camera.NearPlane = 10.0f;
	world.Seen.Camera.FarPlane = 20'000.0f;
	// The pixel that shows a place, or none at the rim of the picture.
	const auto pixel = [&](core::Vector3 place) -> std::optional<std::array<int, 2>> {
		const core::Vector3 from = look.PointToObjectSpace(place);
		const double half = -from.Z * std::tan(world.Seen.Camera.FieldOfViewRadians * 0.5);
		const int column = int((from.X / half * HIGH / WIDE + 1.0) * 0.5 * WIDE);
		const int row = int((1.0 - from.Y / half) * 0.5 * HIGH);
		if (column < 8 || row < 8 || column >= WIDE - 8 || row >= HIGH - 8) return std::nullopt;
		return std::array{column, row};
	};
	const auto blue = [](const std::vector<uint8_t> &picture, int column, int row) {
		const uint8_t *const at = &picture[size_t(row * WIDE + column) * 4];
		return int(at[2]) - int(at[0]);
	};

	// How strongly each pixel reflects where the ground's material leaves half of it out. How many
	// reflect as water does: a half falls between two steps of eight bits, and each driver takes
	// its own.
	const core::Name dull("terrain_picture.dull");
	scene::MaterialMaps maps;
	maps.SpecularFactor = 0.5f;
	scene::RecordMaterial(world.Store, dull, maps);
	const auto reflections = [&] {
		world.Store.GetMutable<scene::TerrainLayer>(layer)->Material = dull;
		std::vector<uint8_t> plane = Reflections(world);
		world.Store.GetMutable<scene::TerrainLayer>(layer)->Material = {};
		return plane;
	};
	const auto shining = [](const std::vector<uint8_t> &plane) {
		return std::ranges::count_if(plane, [](uint8_t is) { return is == 127 || is == 128; });
	};

	// Dry without a body of water that fills them.
	world.Seen.Camera.FieldOfViewRadians = 0.03f;
	world.Settle();
	CHECK(Count(world.Take("rivers-far-dry.bmp"), [](int r, int, int b) { return b > r; }) == 0);
	CHECK(shining(reflections()) == 0);
	const ecs::Entity body =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("WaterBody")), "Rivers");
	REQUIRE(world.Store.SetParent(body, scene::WorkspaceOf(world.Store)));
	world.Store.GetMutable<scene::WaterBody>(body)->Shape = scene::WaterShape::Terrain;
	{
		const std::vector<uint8_t> plane = reflections();
		INFO(shining(plane) << " pixels shine with a river");
		CHECK(shining(plane) > 800);
		CHECK(std::ranges::count(plane, 64) > 80'000);
	}
	auto &water = *world.Store.GetMutable<scene::WaterAppearance>(body);
	water.Colour = {0.02f, 0.05f, 0.9f};
	water.Absorption = {1.0f, 1.0f, 1.0f};
	water.Turbidity = 1.0f;

	// Some pixels to each metre: every one is water or ground as the network has it.
	world.Settle();
	const std::vector<uint8_t> close = world.Take("rivers-far-close.bmp");
	size_t wet = 0, dry = 0, wrong = 0;
	for (double z = 2'850.0; z < 3'150.0; z += 2.0)
		for (double x = -150.0; x < 150.0; x += 2.0) {
			const auto at = pixel(shown(x, z));
			if (!at) continue;
			scene::RiverShore shore;
			const float away = ground.Rivers->ShoreAt(x, z, shore) ? shore.Away : 100.0f;
			// Bays, and ground this coarse, move the edge by some metres.
			if (std::abs(away) < 4.0f) continue;
			++(away < 0.0f ? wet : dry);
			wrong += (blue(close, (*at)[0], (*at)[1]) > 0) != (away < 0.0f) ? 1 : 0;
		}
	INFO(wet << " wet, " << dry << " dry, " << wrong << " wrong");
	CHECK(wet > 200);
	CHECK(dry > 2'000);
	CHECK(wrong * 50 < wet);

	// A pixel now covers up to four times the width of the river. It is still one line without
	// gaps, bluer than the ground on both sides of it all along.
	world.Seen.Camera.FieldOfViewRadians = 0.9f;
	world.Settle();
	const std::vector<uint8_t> wide = world.Take("rivers-far-wide.bmp");
	size_t seen = 0, gaps = 0;
	for (const scene::RiverPoint &point : ground.Rivers->Points()) {
		const auto at = pixel({point.X, point.Y, point.Z});
		if (!at || point.Width < 6.0f) continue;
		const auto [column, row] = *at;
		const int line =
			std::max({blue(wide, column, row - 1), blue(wide, column, row), blue(wide, column, row + 1)});
		const int beside = std::max(blue(wide, column, row - 4), blue(wide, column, row + 4));
		++seen;
		gaps += line < beside + 25 ? 1 : 0;
	}
	INFO(gaps << " gaps at " << seen << " places");
	CHECK(seen > 150);
	CHECK(gaps * 50 < seen);

	// Closer by, each stretch is painted from the distance where the ground's cells become
	// too wide for its bed, the narrow ones first. Before that it is left to real water,
	// which this world does not draw. From high above, so that no row of pixels
	// holds two bends. The wide places are still water where the narrow ones are paint.
	constexpr float DETAIL = 2.0f;
	world.Settings().Detail = DETAIL;
	world.Settings().Horizon = 2'500.0f;
	const core::CFrame near = core::CFrame::LookAt(
		shown(0.0, 5'000.0) + core::Vector3{300.0f, 1'400.0f, 0.01f}, shown(0.0, 5'000.0)
	);
	world.Seen.CameraFrame = near;
	world.Seen.Camera.NearPlane = 1.0f;
	world.Seen.Camera.FieldOfViewRadians = 1.2f;
	world.Settle();
	const std::vector<uint8_t> creeks = world.Take("rivers-switch.bmp");
	size_t painted = 0, left = 0, missing = 0, early = 0;
	for (const scene::RiverPoint &point : ground.Rivers->Points()) {
		const core::Vector3 place{point.X, point.Y, point.Z}, from = near.PointToObjectSpace(place);
		const double half = -from.Z * std::tan(0.6);
		if (half <= 0.0) continue;
		const int column = int((from.X / half * HIGH / WIDE + 1.0) * 0.5 * WIDE);
		const int row = int((1.0 - from.Y / half) * 0.5 * HIGH);
		if (column < 8 || row < 8 || column >= WIDE - 8 || row >= HIGH - 8) continue;
		// Two pixels wide at least, or it is only a tint.
		if (point.Width * HIGH * 0.5 / half < 2.0) continue;
		const core::Vector3 away = place - near.Position;
		const float share = std::max({std::abs(away.X), std::abs(away.Y), std::abs(away.Z)}) /
							(point.Width * scene::RiverSwitchMetres(DETAIL));
		const bool wet = blue(creeks, column, row) > 0;
		if (share > 1.05f) {
			++painted;
			missing += wet ? 0 : 1;
		} else if (share < 0.75f) {
			++left;
			early += wet ? 1 : 0;
		}
	}
	INFO(
		painted << " painted, " << missing << " missing; " << left << " left to water, " << early << " early"
	);
	CHECK(painted > 25);
	CHECK(left > 25);
	CHECK(missing * 50 < painted);
	CHECK(early == 0);
}

TEST_CASE("a layer shows its material, as sharp, as rough and as steady as it is", "[render][terrain][gpu]") {
	GroundWorld world(640, 360);
	// Level ground is as good in large pieces.
	world.Settings().Detail = 1.0f;
	const auto box = [&](std::array<double, 3> centre, core::Vector3 half) {
		REQUIRE(
			scene::EditTerrain(
				world.Store, {.Shape = scene::TerrainBrushShape::Box, .Centre = centre, .Extent = half}
			)
		);
	};
	box({0, -8, 0}, {100, 8, 60});
	box({0, 10, -40}, {100, 10, 20});
	const auto upload = [&](const char *name, auto &&texel) {
		assets::TextureData image;
		image.Width = image.Height = 64;
		image.Format = std::string_view(name).ends_with("colour") ? assets::TextureFormat::RGBA8
																  : assets::TextureFormat::RGBA8_LINEAR;
		for (int y = 0; y < 64; ++y)
			for (int x = 0; x < 64; ++x)
				for (const int part : std::array<int, 4>(texel(x, y)))
					image.Pixels.push_back(std::byte(part));
		REQUIRE(world.Device.Render.AddTexture(core::Name(name), image));
	};
	const core::Name tiles("terrain_picture.tiles");
	const ecs::Entity floor = world.AddLayer("Floor", {.Material = tiles, .TileSize = 12.0f, .Index = 0});
	world.AddLayer("Wall", {.Colour = {0.02f, 0.02f, 0.8f}, .MinimumSlope = 60.0f, .Index = 2});
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 22.0f, 40.0f}, {0.0f, 2.0f, 0.0f});
	const auto counts = [&](const char *name) {
		const std::vector<uint8_t> pixels = world.Take(name);
		return std::array{
			Count(pixels, [](int r, int g, int b) { return r > 2 * g + 20 && r > 2 * b + 20; }),
			Count(pixels, [](int r, int g, int b) { return g > 2 * r + 20 && g > 2 * b + 20; }),
			Count(pixels, [](int r, int g, int b) { return b > 2 * r + 20 && b > 2 * g + 20; }),
		};
	};

	// A material nobody published, and then one whose pictures are still on their way, leave
	// ground as dark and brown as ground is, and the wall is as ever. A layer that names no
	// material is its own colour, here white.
	const auto lit = [&](const char *name) {
		const std::vector<uint8_t> pixels = world.Take(name);
		std::array<double, 3> sum{};
		for (size_t y = 300; y < 360; ++y)
			for (size_t x = 0; x < 640; ++x)
				for (size_t part = 0; part < 3; ++part)
					sum[part] += pixels[(y * 640 + x) * 4 + part] / (60.0 * 640.0);
		INFO(name << ": " << sum[0] << ", " << sum[1] << ", " << sum[2]);
		CHECK(Count(pixels, [](int r, int g, int b) { return b > 2 * r + 20 && b > 2 * g + 20; }) > 5'000);
		return sum;
	};
	world.Settle();
	const auto unknown = lit("terrain-material-unknown.bmp");
	scene::RecordMaterial(
		world.Store,
		tiles,
		{.Colour = core::Name("terrain_picture.colour"), .Normal = core::Name("terrain_picture.normal")}
	);
	world.Settle();
	const auto coming = lit("terrain-material-coming.bmp");
	world.Store.GetMutable<scene::TerrainLayer>(floor)->Material = {};
	world.Settle();
	const auto plain = lit("terrain-material-plain.bmp");
	world.Store.GetMutable<scene::TerrainLayer>(floor)->Material = tiles;
	world.Settle();
	INFO("green " << unknown[1] << " unknown, " << coming[1] << " coming, " << plain[1] << " plain");
	CHECK(unknown[0] > unknown[1] * 1.05);
	CHECK(unknown[1] > unknown[2] * 1.1);
	CHECK(plain[1] > unknown[1] * 1.6);
	for (size_t part = 0; part < 3; ++part)
		CHECK(std::abs(unknown[part] - coming[part]) < 1.5);
	upload("terrain_picture.colour", [](int x, int y) {
		return (x < 32) == (y < 32) ? std::array{230, 20, 20, 255} : std::array{20, 200, 20, 255};
	});
	upload("terrain_picture.normal", [](int, int) { return std::array{128, 128, 255, 255}; });
	world.Frame();
	// The floor's. The wall has no pictures, and the index nobody has uses the floor's.
	CHECK(world.Drawn().Counts().SlicesWritten == 1);
	const auto flat = world.Take("terrain-material.bmp");
	// Written once, and still ground asks for nothing more.
	CHECK(world.Drawn().Counts().SlicesWritten == 0);
	const uint64_t held = world.Drawn().Counts().MapBytes;
	CHECK(held > 0);
	// Another layer of the same material in another colour lies in the same slice.
	const ecs::Entity again = world.AddLayer(
		"Again", {.Material = tiles, .Colour = {0.5f, 0.5f, 0.5f}, .MinimumHeight = 90'000.0f, .Index = 2}
	);
	world.Frame();
	CHECK(world.Drawn().Counts().SlicesWritten == 0);
	CHECK(world.Drawn().Counts().MapBytes == held);
	world.Store.Destroy(again);
	world.Frame();
	{
		const auto [red, green, blue] = counts("terrain-material.bmp");
		CHECK(red > 20'000);
		CHECK(green > 20'000);
		CHECK(blue > 5'000);
	}

	// Another place for the origin is the same picture: neither the maps nor the
	// patches of light and dark slide.
	const auto differ = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
		size_t found = 0;
		for (size_t at = 0; at < a.size(); at += 4)
			found += std::abs(int(a[at]) - int(b[at])) + std::abs(int(a[at + 1]) - int(b[at + 1])) > 24;
		return found;
	};
	const float step = world::WorldOriginOf(world.Store).Step;
	REQUIRE(world::ShiftWorldOrigin(world.Store, {3, 0, -5}));
	const core::CFrame still = world.Seen.CameraFrame;
	world.Seen.CameraFrame.Position = still.Position - core::Vector3{3.0f * step, 0.0f, -5.0f * step};
	world.Settle();
	const size_t slid = differ(flat, world.Take("terrain-material-shifted.bmp"));
	INFO(slid << " pixels differ after the origin moved");
	CHECK(slid < 400);
	REQUIRE(world::ShiftWorldOrigin(world.Store, {-3, 0, 5}));
	world.Seen.CameraFrame = still;

	// A picture that changes is taken up, and one of bumps bends the light.
	upload("terrain_picture.normal", [](int x, int) {
		return std::array{x % 16 < 8 ? 210 : 46, 128, 200, 255};
	});
	world.Settle();
	world.Frame();
	const size_t bent = differ(flat, world.Take("terrain-material-bumps.bmp"));
	INFO(bent << " pixels differ with bumps");
	CHECK(bent > 20'000);

	// So far off that a copy is a few pixels wide, larger copies stand in for it: squares of the
	// picture that hold some copies each still differ, where the small ones alone are one flat
	// colour that repeats.
	world.Recipe().Generator = core::Name("Flat");
	world.Recipe().Enabled = true;
	upload("terrain_picture.normal", [](int, int) { return std::array{128, 128, 255, 255}; });
	world.Seen.Camera.FieldOfViewRadians = 0.4f;
	world.Seen.Camera.FarPlane = 8000.0f;
	world.Settings().Horizon = 8000.0f;
	const auto far = [&](float along, const char *name) {
		world.Seen.CameraFrame = core::CFrame::LookAt({along, 1400.0f, 2400.0f}, {along, 0.0f, 1400.0f});
		world.Settle();
		return world.Take(name);
	};
	const std::vector<uint8_t> wide = far(779.99f, "terrain-material-far.bmp");
	CHECK(Count(wide, [](int r, int g, int b) { return r + g > 60 && r + g > 2 * b; }) == 640 * 360);
	std::vector<double> squares;
	for (size_t y = 0; y + 24 <= 360; y += 24)
		for (size_t x = 0; x + 24 <= 640; x += 24) {
			double sum = 0.0;
			for (size_t at = 0; at < 24 * 24; ++at)
				sum += wide[((y + at / 24) * 640 + x + at % 24) * 4];
			squares.push_back(sum / (24.0 * 24.0));
		}
	double middle = 0.0, spread = 0.0;
	for (const double square : squares)
		middle += square / double(squares.size());
	for (const double square : squares)
		spread += (square - middle) * (square - middle) / double(squares.size());
	INFO("squares differ by " << std::sqrt(spread) << " about " << middle);
	CHECK(std::sqrt(spread) > 10.0);
	// 65 copies of 12 metres from the world's zero the place in a map starts again. The larger
	// copies go on over it, so an eye that steps across sees the same ground.
	const size_t jumped = differ(wide, far(780.01f, "terrain-material-far-over.bmp"));
	INFO(jumped << " pixels differ over the place where the maps start again");
	CHECK(jumped < 400);

	// A world whose layers are colours again holds no maps.
	world.Store.Each<const scene::TerrainLayer>([&](ecs::Entity entity, const scene::TerrainLayer &) {
		world.Store.GetMutable<scene::TerrainLayer>(entity)->Material = {};
	});
	world.Frame();
	CHECK(world.Drawn().Counts().MapBytes == 0);
}

TEST_CASE("ground reflects as strongly as its material says", "[render][terrain][gpu]") {
	GroundWorld world(320, 180);
	ShowReflections(world);
	const auto box = [&](std::array<double, 3> centre, core::Vector3 half) {
		REQUIRE(
			scene::EditTerrain(
				world.Store, {.Shape = scene::TerrainBrushShape::Box, .Centre = centre, .Extent = half}
			)
		);
	};
	box({0, -8, 0}, {100, 8, 60});
	box({0, 10, -40}, {100, 10, 20});
	const core::Name grass("terrain_picture.grass"), wood("terrain_picture.wood");
	const ecs::Entity floor = world.AddLayer("Floor", {.Index = 0});
	world.AddLayer("Wall", {.MinimumSlope = 60.0f, .Index = 2});
	const ecs::Entity distant = world.AddLayer(
		"Wood", {.MaximumSlope = 45.0f, .MinimumHeight = 14.0f, .From = 40.0f, .CrownSize = 7.0f, .Index = 5}
	);
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 34.0f, 40.0f}, {0.0f, 2.0f, -8.0f});

	// Half as strongly as a part, which no material at all and one that leaves nothing out share
	// to the last bit.
	const std::vector<uint8_t> bare = Reflections(world);
	const auto count = [](const std::vector<uint8_t> &plane, int low, int high) {
		return std::ranges::count_if(plane, [&](uint8_t is) { return is >= low && is <= high; });
	};
	const auto usual = count(bare, 127, 128);
	REQUIRE(usual > 30'000);
	CHECK(usual == count(bare, 1, 255));
	for (const bool mapped : {false, true}) {
		INFO((mapped ? "with" : "without") << " a map");
		scene::MaterialMaps maps;
		if (mapped) {
			assets::TextureData grey;
			grey.Width = grey.Height = 1;
			grey.Format = assets::TextureFormat::RGBA8;
			grey.Pixels.assign(4, std::byte{128});
			maps.Colour = core::Name("terrain_picture.grey");
			REQUIRE(world.Device.Render.AddTexture(maps.Colour, grey));
		}
		const auto record = [&](const core::Name &material, float strength) {
			maps.SpecularFactor = strength;
			scene::RecordMaterial(world.Store, material, maps);
		};
		record(grass, 1.0f);
		record(wood, 1.0f);
		world.Store.GetMutable<scene::TerrainLayer>(floor)->Material = grass;
		world.Store.GetMutable<scene::TerrainLayer>(distant)->Material = wood;
		CHECK(Reflections(world) == bare);

		// The floor alone, and then what is only seen from afar alone. The rest stays.
		record(grass, 0.5f);
		const std::vector<uint8_t> dull = Reflections(world);
		INFO(count(dull, 63, 64) << " dull, " << count(dull, 127, 128) << " as ever");
		CHECK(count(dull, 63, 64) > 8'000);
		CHECK(count(dull, 127, 128) > 3'000);
		CHECK(count(dull, 1, 62) + count(dull, 129, 255) == 0);
		record(grass, 1.0f);
		record(wood, 0.0f);
		const std::vector<uint8_t> airy = Reflections(world);
		INFO(count(airy, 0, 1) - count(bare, 0, 1) << " of the wood");
		CHECK(count(airy, 0, 1) - count(bare, 0, 1) > 1'500);
		CHECK(count(airy, 127, 128) > 8'000);
	}
}

TEST_CASE("a layer scatters light where its scatter map says", "[render][terrain][gpu]") {
	GroundWorld world(320, 180);
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Shape = scene::TerrainBrushShape::Box, .Centre = {0, -8, 0}, .Extent = {100, 8, 60}}
		)
	);
	const core::Name sand("terrain_picture.sand");
	world.AddLayer("Floor", {.Material = sand, .TileSize = 4.0f, .Index = 0});
	// The low sun lies before the eye, so all of the floor glints.
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 10.0f}, {0.0f, 0.0f, 0.0f});
	world.Seen.Lighting.Direction = core::Vector3{0.0f, -0.4f, 1.0f}.Unit();
	const auto map = [&](const char *name, uint8_t left, uint8_t right) {
		assets::TextureData made;
		made.Width = made.Height = 64;
		made.Format = assets::TextureFormat::RGBA8_LINEAR;
		for (uint32_t texel = 0; texel < 64 * 64; ++texel) {
			const std::byte share{texel % 64 < 32 ? left : right};
			made.Pixels.insert(made.Pixels.end(), {share, share, std::byte{0}, std::byte{255}});
		}
		REQUIRE(world.Device.Render.AddTexture(core::Name(name), made));
		return core::Name(name);
	};
	const core::Name grey = map("terrain_picture.even", 128, 128);
	const auto take = [&](const char *name, const core::Name &scatter, float sparkle) {
		scene::MaterialMaps maps;
		maps.Colour = grey;
		maps.Scatter = scatter;
		maps.Sparkle = sparkle;
		maps.SparkleGrains = 200.0f;
		scene::RecordMaterial(world.Store, sand, maps);
		world.Settle();
		return world.Take(name);
	};
	const auto apart = [](const std::vector<uint8_t> &one, const std::vector<uint8_t> &other) {
		double sum = 0.0;
		for (size_t at = 0; at < one.size(); ++at)
			sum += std::abs(int(one[at]) - int(other[at]));
		return sum / double(one.size());
	};
	const auto dull = take("scatter-dull.bmp", {}, 0.0f);
	const auto bare = take("scatter-bare.bmp", {}, 1.0f);
	const double glint = apart(bare, dull);
	INFO("grains change a value by " << glint);
	REQUIRE(glint > 2.0);
	CHECK(apart(take("scatter-full.bmp", map("terrain_picture.full", 255, 255), 1.0f), bare) < 0.01 * glint);
	CHECK(apart(take("scatter-none.bmp", map("terrain_picture.none", 0, 0), 1.0f), dull) < 0.01 * glint);
	// Half of each copy of the map glints, whichever way its patches turn.
	const double some = apart(take("scatter-half.bmp", map("terrain_picture.half", 0, 255), 1.0f), dull);
	INFO("and half of them by " << some);
	CHECK(some > 0.3 * glint);
	CHECK(some < 0.7 * glint);
}

// Bumps that are too small to see far off still scatter the sun, so ground made of them
// has no bright patch where a smooth one mirrors it.
TEST_CASE("bumps too far off to see still scatter the light", "[render][terrain][gpu]") {
	GroundWorld world(320, 180);
	world.Recipe().Generator = core::Name("Flat");
	world.Recipe().Enabled = true;
	// Level ground is as good in large pieces.
	world.Settings().Detail = 1.0f;
	const auto upload = [&](const char *name, assets::TextureFormat format, auto &&texel) {
		assets::TextureData image;
		image.Width = image.Height = 64;
		image.Format = format;
		for (int at = 0; at < 64 * 64; ++at)
			for (const int part : std::array<int, 4>(texel(at % 64, at / 64)))
				image.Pixels.push_back(std::byte(part));
		REQUIRE(world.Device.Render.AddTexture(core::Name(name), image));
	};
	const core::Name material("terrain_picture.scatter");
	const char *const normal = "terrain_picture.scatter-normal";
	const auto even = [](int, int) { return std::array{128, 128, 255, 255}; };
	upload("terrain_picture.scatter-colour", assets::TextureFormat::RGBA8, [](int, int) {
		return std::array{60, 60, 60, 255};
	});
	upload(normal, assets::TextureFormat::RGBA8_LINEAR, even);
	scene::RecordMaterial(
		world.Store,
		material,
		{.Colour = core::Name("terrain_picture.scatter-colour"), .Normal = core::Name(normal)}
	);
	world.AddLayer("Floor", {.Material = material, .TileSize = 6.0f, .Roughness = 0.45f, .Index = 0});
	const core::Vector3 sun = world.Seen.Lighting.Direction;
	world.Seen.CameraFrame =
		core::CFrame::LookAt(core::Vector3{sun.X, -sun.Y, sun.Z} * 140.0f, {0.0f, 0.0f, 0.0f});
	// How much brighter the brightest square is than the picture's middle one of all.
	const auto patch = [&](const char *name) {
		world.Settle();
		const std::vector<uint8_t> pixels = world.Take(name);
		std::vector<double> squares;
		for (size_t y = 0; y + 20 <= 180; y += 20)
			for (size_t x = 0; x + 20 <= 320; x += 20) {
				double sum = 0.0;
				for (size_t at = 0; at < 400; ++at)
					sum += pixels[((y + at / 20) * 320 + x + at % 20) * 4 + 1] / 400.0;
				squares.push_back(sum);
			}
		std::ranges::sort(squares);
		return squares.back() - squares[squares.size() / 2];
	};
	const double mirrored = patch("terrain-scatter-smooth.bmp");
	upload(normal, assets::TextureFormat::RGBA8_LINEAR, [](int x, int y) {
		return std::array{x % 2 == 0 ? 192 : 64, y % 2 == 0 ? 192 : 64, 218, 255};
	});
	const double scattered = patch("terrain-scatter-bumps.bmp");
	INFO("the patch stands out by " << mirrored << " without bumps and " << scattered << " with them");
	CHECK(mirrored > 20.0);
	// In the picture's own values the patch keeps 0.72 of itself, and 0.98 where the smaller
	// levels of a map forget the bumps. The limit lies between the two.
	CHECK(scattered < mirrored * 0.85);
}

// A layer that stands for a wood shows tree tops where a pixel can hold them. Over
// all of them it is as bright as without, so nothing changes where they fade out.
TEST_CASE("a layer far off shows the crowns of its wood", "[render][terrain][gpu]") {
	GroundWorld world(640, 360);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().Enabled = true;
	world.Recipe().VerticalExtent = 300.0f;
	world.Settings().Horizon = 20'000.0f;
	world.Settings().Detail = 1.0f;
	world.AddLayer("Turf", {.Colour = {0.3f, 0.3f, 0.3f}, .Index = 0});
	world.AddLayer("Wood", {.Colour = {0.1f, 0.4f, 0.05f}, .From = 100.0f, .Index = 1});
	const ecs::Entity wood = world.Store.FindFirstChild(scene::TerrainInstanceOf(world.Store), "Wood");
	REQUIRE(world.Store.Get<scene::TerrainLayer>(wood) != nullptr);
	world.Seen.Camera.FarPlane = 20'000.0f;
	// Ground on both sides of the world's zero.
	const auto picture = [&](float height, float crown, const char *name) {
		world.Store.GetMutable<scene::TerrainLayer>(wood)->CrownSize = crown;
		world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, height, 0.0f}, {0.0f, 0.0f, -height * 0.3f});
		world.Settle();
		return world.Take(name);
	};
	// How much light it gives, and how much two neighbours differ.
	const auto measure = [](const std::vector<uint8_t> &pixels) {
		double sum = 0.0, step = 0.0;
		for (size_t at = 4; at < pixels.size(); at += 4) {
			sum += std::pow(double(pixels[at + 1]) / 255.0, 2.2);
			step += std::abs(int(pixels[at + 1]) - int(pixels[at - 3]));
		}
		return std::array{sum / double(pixels.size() / 4), step / double(pixels.size() / 4)};
	};
	// Without crowns the layer lies in patches with the turf between them, and with crowns
	// it is closed.
	const auto turf = [](int r, int g, int) { return r * 10 > g * 9; };
	const size_t bare = Count(picture(400.0f, 0.0f, "crowns-off.bmp"), turf);
	// Crowns too small for any pixel: the same closed wood without them.
	constexpr float UNSEEN = 0.01f;
	const std::vector<uint8_t> none = picture(400.0f, UNSEEN, "crowns-none.bmp");
	const size_t closed = Count(none, turf);
	INFO(bare << " pixels of turf without crowns, " << closed << " with");
	CHECK(bare > 10'000);
	CHECK(closed < bare / 10);
	const auto [evenLight, evenStep] = measure(none);
	for (const float size : {9.0f, 16.0f}) {
		const auto [light, step] =
			measure(picture(400.0f, size, size < 10.0f ? "crowns-9.bmp" : "crowns-16.bmp"));
		INFO(
			size << " m: light " << light << ", step " << step << "; even " << evenLight << ", " << evenStep
		);
		CHECK(step > evenStep * 4.0);
		CHECK(std::abs(light - evenLight) < evenLight * 0.2);
	}
	// A frame drawn at half its size and built back up keeps them: they fade by the size they
	// have in the finished picture, not by that of the small one.
	{
		graph::PipelineDocument document;
		core::Name offender;
		graph::RenderGraph graph;
		REQUIRE(
			graph::Read(test::UpscaledFrame("temporal", 0.5f), document, offender) ==
			graph::PipelineDocumentStatus::Ok
		);
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		const core::Name half("crowns-half");
		REQUIRE(world.Device.Render.SetPipeline(half, graph));
		const double whole = measure(picture(400.0f, 9.0f, "crowns-whole.bmp"))[1];
		const core::Name before = std::exchange(world.Seen.Pipeline, half);
		(void)picture(400.0f, 9.0f, "crowns-half-first.bmp");
		for (int frame = 0; frame < 40; ++frame)
			world.Frame();
		const double small = measure(world.Take("crowns-half.bmp"))[1];
		world.Seen.Pipeline = before;
		INFO("drawn whole: step " << whole << "; drawn at half: " << small);
		CHECK(small > whole * 0.5);
	}
	// From so high that a pixel holds many crowns, there is nothing left of them.
	const auto [highLight, highStep] = measure(picture(6'000.0f, UNSEEN, "crowns-high-none.bmp"));
	const auto [light, step] = measure(picture(6'000.0f, 9.0f, "crowns-high.bmp"));
	INFO("high: light " << light << ", step " << step << "; even " << highLight << ", " << highStep);
	CHECK(step < highStep * 1.25);
	CHECK(std::abs(light - highLight) < highLight * 0.08);

	// Crowns a hundred pixels wide on land that is nearly level: whole where the eye looks
	// down on them, and an even wood where it looks along the ground, not torn into bands.
	world.Recipe().VerticalExtent = 4.0f;
	world.Seen.Camera.FieldOfViewRadians = 0.05f;
	const auto across = [&](float down, float crown, const char *name) {
		world.Store.GetMutable<scene::TerrainLayer>(wood)->CrownSize = crown;
		world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 60.0f, 0.0f}, {0.0f, 60.0f - down, -1.0f});
		world.Settle();
		return measure(world.Take(name))[1];
	};
	const double below = across(0.4f, 9.0f, "crowns-below.bmp");
	const double belowNone = across(0.4f, UNSEEN, "crowns-below-none.bmp");
	const double along = across(0.12f, 9.0f, "crowns-along.bmp");
	const double alongNone = across(0.12f, UNSEEN, "crowns-along-none.bmp");
	INFO("looking down: " << below << " and " << belowNone << "; along: " << along << " and " << alongNone);
	CHECK(below > belowNone + 1.0);
	CHECK(along < alongNone + 0.2);
}

TEST_CASE("a mirror shows the ground behind the camera", "[render][terrain][gpu]") {
	GroundWorld world(512, 320);
	REQUIRE(
		scene::EditTerrain(
			world.Store, {.Shape = scene::TerrainBrushShape::Box, .Centre = {0, -8, 0}, .Extent = {90, 8, 90}}
		)
	);
	REQUIRE(scene::EditTerrain(world.Store, {.Centre = {0, 0, 40}, .Extent = {12, 12, 12}}));
	world.AddLayer("Low", {.Colour = {0.1f, 0.1f, 0.5f}, .Index = 0});
	world.AddLayer(
		"High", {.Colour = {0.7f, 0.05f, 0.02f}, .MinimumHeight = 3.0f, .HeightBlend = 1.0f, .Index = 1}
	);
	scene::SurfacePane pane;
	pane.Centre = {0.0f, 2.0f, -3.0f};
	pane.Normal = {0.0f, 0.0f, 1.0f};
	pane.First = {5.0f, 0.0f, 0.0f};
	pane.Second = {0.0f, 2.0f, 0.0f};
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 6.0f}, {0.0f, 2.0f, 0.0f});
	const auto eye = scene::ReflectCamera(pane, world.Seen.CameraFrame, {});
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
	scene::DrawInstance mirror;
	mirror.Source = 2;
	mirror.Frame.Position = {0.0f, 2.0f, -3.05f};
	mirror.HalfExtent = {5.0f, 2.0f, 0.05f};
	mirror.Surface = 0;
	world.Seen.Instances = {&mirror, 1};
	world.Seen.Surfaces = {&surface, 1};
	world.Settle();
	// The hill is behind the eye, so red is only ever in the mirror.
	const auto red = [](int r, int g, int b) { return r > 2 * g + 20 && r > 2 * b + 20; };
	CHECK(Count(world.Take("terrain-mirror.bmp"), red) > 2'000);

	// It does not keep the ground of the frame before, where the graph draws none or the
	// world has none.
	graph::PipelineDocument document = graph::DefaultPbrDocument();
	document.Record({.Kind = graph::EditKind::Enable, .Name = core::Name("terrain"), .Enabled = false});
	graph::RenderGraph groundless;
	core::Name offender;
	REQUIRE(graph::Build(document, groundless, offender) == graph::PipelineDocumentStatus::Ok);
	const core::Name whole = world.Seen.Pipeline, without("terrain-picture-groundless");
	REQUIRE(world.Device.Render.SetPipeline(without, groundless));
	world.Seen.Pipeline = without;
	CHECK(Count(world.Take("terrain-mirror-groundless.bmp"), red) == 0);
	world.Seen.Pipeline = whole;
	CHECK(Count(world.Take("terrain-mirror-again.bmp"), red) > 2'000);
	world.Settings().Smooth = false;
	CHECK(Count(world.Take("terrain-mirror-gone.bmp"), red) == 0);
}

TEST_CASE("no frame waits for a mesh that is being made when its world is left", "[render][terrain][gpu]") {
	GroundWorld world(320, 180);
	scene::RegisterTerrainGenerator(core::Name("terrain_picture.Gated"), Gated);
	world.Recipe().Generator = core::Name("terrain_picture.Gated");
	world.Recipe().VerticalExtent = 600.0f;
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 2000.0f;
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 700.0f, 0.0f}, {1.0f, 699.5f, 0.0f});
	Gate.Open = false;
	for (int frames = 0; Gate.Inside == 0 && frames < 2000; ++frames) {
		world.Frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	// A task stands in the middle of its mesh, and still does once the world is left.
	REQUIRE(Gate.Inside > 0);
	world.Device.Render.ForgetWorld(world.Seen.World, world.Seen.WorldName);
	CHECK(Gate.Inside > 0);
	CHECK(world.Drawn().Working() > 0);
	for (int frame = 0; frame < 5; ++frame)
		world.Frame();
	CHECK(Gate.Inside > 0);
	// The same world again starts from nothing, and the old one ends by itself.
	Gate.Open = true;
	world.Settle();
	for (int tries = 0; world.Drawn().Working() != 0 && tries < 2000; ++tries) {
		world.Frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	CHECK(world.Drawn().Working() == 0);
	CHECK(world.Drawn().Counts().Chunks > 20);
}

TEST_CASE("no frame waits for what ground is drawn with", "[render][terrain][shader][gpu]") {
	const auto hills = [](GroundWorld &world) {
		world.Recipe().Generator = core::Name("terrain_picture.Rough");
		world.Recipe().VerticalExtent = 600.0f;
		world.Recipe().Enabled = true;
	};
	const auto place = [](GroundWorld &world) {
		world.Settings().Horizon = 2000.0f;
		world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 700.0f, 0.0f}, {1.0f, 699.5f, 0.0f});
	};
	std::vector<uint8_t> waited;
	{
		// Without a window a frame waits, so that it is whole.
		GroundWorld world(320, 180);
		place(world);
		hills(world);
		world.Frame();
		CHECK_FALSE(world.Drawn().Awaited());
		world.Settle();
		waited = world.Take("terrain-waited.bmp");
	}
	struct Behind {
		Behind() {
			test_support::PipelinesBehind.Arm();
		}
		~Behind() {
			test_support::PipelinesBehind.Disarm();
		}
	} behind;
	{
		GroundWorld world(320, 180);
		place(world);
		auto &state = *RendererAccess::State(world.Device.Render);
		state.ReadyAhead();
		REQUIRE(state.MakesBehind());
		// Holds every thread that does background work, so what is made now is made by a frame.
		std::atomic<bool> open{false};
		struct Opened {
			std::atomic<bool> &Gate;
			~Opened() {
				Gate = true;
				Gate.notify_all();
			}
		};
		parallel::TaskScope held("terrain picture", parallel::TaskLane::Background);
		const Opened last{open};
		for (int task = 0; task < 8; ++task)
			(void)held.Start("held", [&open] { open.wait(false); });

		// Smooth and without any ground, it asks for nothing.
		for (int frame = 0; frame < 3; ++frame)
			world.Frame();
		CHECK_FALSE(world.Drawn().Awaited());
		CHECK(world.Drawn().Counts().Settled);
		// Somebody builds a hill. The frames go on without it.
		hills(world);
		for (int frame = 0; frame < 5; ++frame) {
			world.Frame();
			CHECK(world.Drawn().Awaited());
			CHECK_FALSE(world.Drawn().Counts().Settled);
			CHECK_FALSE(world.Drawn().Draws(TerrainEye::Camera));
			CHECK(world.Drawn().Arriving(state.FrameCounter));
		}
		open = true;
		open.notify_all();
		world.Settle();
		CHECK_FALSE(world.Drawn().Awaited());
		CHECK(world.Take("terrain-behind.bmp") == waited);
		// They are there for good.
		world.Settings().Smooth = false;
		world.Frame();
		CHECK_FALSE(world.Drawn().Draws(TerrainEye::Camera));
		world.Settings().Smooth = true;
		world.Frame();
		CHECK_FALSE(world.Drawn().Awaited());
		world.Settle();
		CHECK(world.Take("terrain-again.bmp") == waited);
	}
	// A renderer that goes while they are made leaves nothing behind.
	GroundWorld brief(320, 180);
	hills(brief);
	RendererAccess::State(brief.Device.Render)->ReadyAhead();
	brief.Frame();
}

TEST_CASE("no sea lies over land that is still on its way", "[render][terrain][water][gpu]") {
	GroundWorld world(320, 180);
	scene::RegisterTerrainGenerator(core::Name("terrain_picture.Gated"), Gated);
	world.Recipe().Generator = core::Name("terrain_picture.Gated");
	world.Recipe().VerticalExtent = 600.0f;
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 2000.0f;
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 700.0f, 0.0f}, {1.0f, 699.0f, 0.0f});
	water::RegisterWaterTypes();
	const ecs::Entity sea = world.Store.CreateInstance(ecs::Classes::Find(core::Name("WaterBody")), "Sea");
	REQUIRE(world.Store.SetParent(sea, scene::WorkspaceOf(world.Store)));
	auto &body = *world.Store.GetMutable<scene::WaterBody>(sea);
	body.Shape = scene::WaterShape::Ocean;
	// Under the highest hills and over the rest, so that the picture has both.
	world.Store.GetMutable<scene::Transform>(sea)->Frame.Position.Y = 150.0f;
	auto &looks = *world.Store.GetMutable<scene::WaterAppearance>(sea);
	looks.Colour = {0.02f, 0.05f, 0.9f};
	looks.Turbidity = 1.0f;
	SyncWater(world.Device.Render, world.Store, world.Seen.WorldName);
	const auto wet = [&](const char *name) {
		return Count(world.Take(name), [](int r, int, int b) { return b > r + 40; });
	};

	Gate.Open = false;
	for (int frames = 0; Gate.Inside == 0 && frames < 2000; ++frames) {
		world.Frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	REQUIRE(Gate.Inside > 0);
	REQUIRE(world.Drawn().Counts().Chunks == 0);
	const size_t early = wet("terrain-sea-early.bmp");
	CHECK(Gate.Inside > 0);
	Gate.Open = true;
	world.Settle();
	const size_t late = wet("terrain-sea-late.bmp");
	// Moved far enough for another set of ground, the sea stays: only the first is waited for.
	Gate.Open = false;
	world.Seen.CameraFrame = core::CFrame::LookAt({9000.0f, 700.0f, 0.0f}, {9001.0f, 699.0f, 0.0f});
	world.Frame();
	const size_t moved = wet("terrain-sea-moved.bmp");
	CHECK_FALSE(world.Drawn().Counts().Settled);
	Gate.Open = true;
	// A world with no ground has its sea at once.
	world.Settings().Smooth = false;
	const size_t alone = wet("terrain-sea-alone.bmp");
	INFO(early << " early, " << late << " late, " << moved << " moved, " << alone << " alone");
	CHECK(early == 0);
	CHECK(late > 2'000);
	CHECK(moved > 2'000);
	CHECK(alone > 2'000);
}

// The parts of a wireframe view are in WireframeGpu.cpp.
TEST_CASE(
	"a wireframe view shows the edges of the ground and of its sea",
	"[render][terrain][water][wireframe][gpu]"
) {
	GroundWorld world(320, 180);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().VerticalExtent = 600.0f;
	world.Recipe().Enabled = true;
	const auto steep = [](float height) {
		return core::CFrame::LookAt({0.0f, height, 0.0f}, {2.0f, height - 10.0f, 0.0f});
	};
	const auto differing = [](const std::vector<uint8_t> &left, const std::vector<uint8_t> &right) {
		size_t found = 0;
		for (size_t at = 0; at < left.size(); at += 4)
			found += std::abs(int(left[at]) - int(right[at])) +
						 std::abs(int(left[at + 1]) - int(right[at + 1])) +
						 std::abs(int(left[at + 2]) - int(right[at + 2])) >
					 24;
		return found;
	};
	// The whole picture is of what is looked at, and between its edges one sees the sky.
	const auto check = [&](const char *solid, const char *lines) {
		const auto before = world.Take(solid);
		world.Device.Render.SetWireframe(true);
		const size_t open = differing(before, world.Take(lines));
		world.Device.Render.SetWireframe(false);
		const size_t again = differing(before, world.Take(solid));
		INFO(open << " pixels changed, " << again << " stayed so");
		CHECK(open > before.size() / 4 / 2);
		CHECK(again < before.size() / 4 / 50);
	};
	// So near that the triangles are many pixels wide.
	std::array<double, 3> spot{};
	REQUIRE(
		scene::TerrainHit(
			scene::TerrainSnapshotOf(world.Store), {0.0, 2000.0, 0.0}, {0.0f, -1.0f, 0.0f}, 4000.0, spot
		)
	);
	world.Seen.CameraFrame = steep(float(spot[1]) + 12.0f);
	world.Settle();
	check("ground-solid.bmp", "ground-lines.bmp");

	water::RegisterWaterTypes();
	const ecs::Entity sea = world.Store.CreateInstance(ecs::Classes::Find(core::Name("WaterBody")), "Sea");
	REQUIRE(world.Store.SetParent(sea, scene::WorkspaceOf(world.Store)));
	auto &body = *world.Store.GetMutable<scene::WaterBody>(sea);
	body.Shape = scene::WaterShape::Ocean;
	world.Store.GetMutable<scene::Transform>(sea)->Frame.Position.Y = 700.0f;
	SyncWater(world.Device.Render, world.Store, world.Seen.WorldName);
	world.Seen.CameraFrame = steep(708.0f);
	world.Settle();
	check("sea-solid.bmp", "sea-lines.bmp");
}

TEST_CASE(
	"with parallel rays the ground is there wherever the camera stands", "[render][terrain][water][gpu]"
) {
	GroundWorld world(320, 180);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().VerticalExtent = 300.0f;
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 2000.0f;
	std::array<double, 3> spot{};
	REQUIRE(
		scene::TerrainHit(
			scene::TerrainSnapshotOf(world.Store), {40.0, 2000.0, 10.0}, {0.0f, -1.0f, 0.0f}, 4000.0, spot
		)
	);
	const core::Vector3 middle{float(spot[0]), float(spot[1]), float(spot[2])};
	// A crate where the camera looks, which has to keep its shadow on the ground too.
	scene::DrawInstance crate;
	crate.Source = 7;
	crate.Frame.Position = middle + core::Vector3{0.0f, 6.0f, 0.0f};
	crate.HalfExtent = {5.0f, 5.0f, 5.0f};
	crate.Tint = {0.9f, 0.1f, 0.1f};
	world.Seen.Instances = {&crate, 1};
	// A sea a kilometre under the ground, which shows only where there is no ground.
	water::RegisterWaterTypes();
	const ecs::Entity sea = world.Store.CreateInstance(ecs::Classes::Find(core::Name("WaterBody")), "Sea");
	REQUIRE(world.Store.SetParent(sea, scene::WorkspaceOf(world.Store)));
	world.Store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
	world.Store.GetMutable<scene::Transform>(sea)->Frame.Position.Y = -1000.0f;
	SyncWater(world.Device.Render, world.Store, world.Seen.WorldName);

	world.Seen.Camera.Projection = scene::CameraProjection::Orthographic;
	world.Seen.Camera.OrthographicSize = 80.0f;
	const core::Vector3 along = core::Vector3{0.6f, -0.5f, 0.3f}.Unit();
	const auto from = [&](float away, const char *name) {
		world.Seen.CameraFrame = core::CFrame::LookAt(middle - along * away, middle);
		world.Seen.Camera.FarPlane = away * 2.0f;
		world.Settle();
		return world.Take(name);
	};
	const std::vector<uint8_t> near = from(600.0f, "terrain-parallel-near.bmp");
	const std::vector<uint8_t> far = from(24'000.0f, "terrain-parallel-far.bmp");
	size_t apart = 0;
	for (size_t at = 0; at < near.size(); at += 4)
		apart += std::abs(int(near[at]) - int(far[at])) + std::abs(int(near[at + 1]) - int(far[at + 1])) +
					 std::abs(int(near[at + 2]) - int(far[at + 2])) >
				 60;
	INFO(apart << " pixels apart");
	CHECK(world.Drawn().Counts().Drawn[size_t(TerrainEye::Camera)] > 0);
	CHECK(world.Drawn().Counts().Drawn[size_t(TerrainEye::SunNear)] > 0);
	CHECK(apart < near.size() / 4 / 50);
}

TEST_CASE("another world of the same ground finds it on the device", "[render][terrain][gpu]") {
	GroundWorld world(320, 180);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().VerticalExtent = 600.0f;
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 2000.0f;
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 700.0f, 0.0f}, {1.0f, 699.5f, 0.0f});
	world.Seen.Camera.FarPlane = 10'000.0f;
	const size_t frames = world.Settle();
	const std::vector<uint8_t> server = world.Take("terrain-shared-server.bmp");
	// There is ground in the picture, or the others would be equal to nothing.
	CHECK(Count(server, [](int red, int green, int blue) { return red + green + blue > 30; }) > 20'000);
	const TerrainCounts before = world.Drawn().Counts();
	REQUIRE(before.Chunks > 20);

	world.Seen.World += 1;
	world.Seen.WorldName = core::Name("terrain-picture-player");
	const size_t again = world.Settle();
	INFO(frames << " frames for the first and " << again << " for the second");
	CHECK(world.Drawn().Counts().Chunks == before.Chunks);
	CHECK(world.Drawn().Counts().Bytes == before.Bytes);
	CHECK(world.Take("terrain-shared-player.bmp") == server);

	// The first world goes. Its ground stays for as long as the other shows it.
	world.Device.Render.ForgetWorld(world.Seen.World - 1, core::Name("terrain-picture-world"));
	for (int frame = 0; frame < 8; ++frame)
		world.Frame();
	CHECK(world.Take("terrain-shared-left.bmp") == server);
	world.Device.Render.ForgetWorld(world.Seen.World, world.Seen.WorldName);
	world.Recipe().Enabled = false;
	for (int tries = 0; world.Drawn().Working() != 0 && tries < 2000; ++tries) {
		world.Frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	world.Recipe().Enabled = true;
	world.Settle();
	CHECK(world.Take("terrain-shared-again.bmp") == server);
}

TEST_CASE("a projected decal follows the curve of the ground", "[render][terrain][gpu]") {
	GroundWorld world(480, 480);
	REQUIRE(
		scene::EditTerrain(
			world.Store, {.Shape = scene::TerrainBrushShape::Box, .Centre = {0, -8, 0}, .Extent = {90, 8, 90}}
		)
	);
	// A round hill, and a round decal on its side as wide as the hill is curved.
	const core::Vector3 hill{0.0f, -4.0f, 0.0f};
	REQUIRE(scene::EditTerrain(world.Store, {.Centre = {hill.X, hill.Y, hill.Z}, .Extent = {16, 16, 16}}));
	world.AddLayer("Ground", {.Colour = {0.3f, 0.3f, 0.3f}, .Index = 0});
	const core::Vector3 out = core::Vector3{0.6f, 0.7f, 0.4f}.Unit();
	const core::Vector3 middle = hill + out * 16.0f;
	effects::DecalInstance ring;
	ring.Frame = core::CFrame::LookAt(middle, middle + out);
	ring.HalfExtent = {7.0f, 7.0f, 4.0f};
	ring.Shape = effects::DecalShape::Ellipse;
	ring.Colour = {0.9f, 0.02f, 0.02f};
	ring.Emission = {0, 0, 0};
	effects::DecalFrame decals;
	decals.Instances = {ring};
	decals.Revision = 1;
	world.Seen.CameraFrame = core::CFrame::LookAt(middle + out * 40.0f, middle);
	world.Seen.Camera.FieldOfViewRadians = 0.6f;
	world.Settle();
	const auto red = [](int r, int g, int b) { return r > 2 * g + 20 && r > 2 * b + 20; };
	CHECK(Count(world.Take("terrain-decal-none.bmp"), red) == 0);
	world.Seen.Decals = &decals;
	// Seen along its axis a disc is a disc whatever it lies on: as full as one, with
	// no part of it lost where the ground falls away under the edge or is dug out.
	const auto disc = [&](const char *name) {
		const std::vector<uint8_t> pixels = world.Take(name);
		size_t found = 0;
		int left = 480, right = -1, top = 480, bottom = -1;
		for (int y = 0; y < 480; ++y)
			for (int x = 0; x < 480; ++x) {
				const uint8_t *const pixel = pixels.data() + (size_t(y) * 480 + size_t(x)) * 4;
				if (!red(pixel[0], pixel[1], pixel[2])) continue;
				++found;
				left = std::min(left, x), right = std::max(right, x);
				top = std::min(top, y), bottom = std::max(bottom, y);
			}
		INFO(name << " " << found << " in " << right - left + 1 << " by " << bottom - top + 1);
		CHECK(right - left > 200);
		CHECK(std::abs((right - left) - (bottom - top)) < 12);
		const double full = double(found) / (double(right - left + 1) * double(bottom - top + 1));
		CHECK(full > 0.74);
		CHECK(full < 0.82);
	};
	disc("terrain-decal.bmp");
	// A bowl, no steeper than the decal still paints.
	const core::Vector3 rim = middle + out * 1.5f;
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Kind = scene::TerrainEditKind::Subtract,
			 .Centre = {rim.X, rim.Y, rim.Z},
			 .Extent = {3, 3, 3},
			 .Blend = 1.0f}
		)
	);
	world.Settle();
	disc("terrain-decal-dug.bmp");
}

TEST_CASE("ground sixty kilometres off is ground, not sky", "[render][terrain][gpu]") {
	GroundWorld world(640, 360);
	world.Recipe().Generator = core::Name("Flat");
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 100'000.0f;
	world.Settings().Detail = 1.0f;
	world.AddLayer("Ground", {.Colour = {0.6f, 0.3f, 0.1f}, .Index = 0});
	world.Seen.Camera.NearPlane = 0.1f;
	world.Seen.Camera.FarPlane = 100'000.0f;
	world.Seen.Camera.FieldOfViewRadians = 0.02f;
	// The middle of a picture that shows nothing but ground this far off, all looked at the same way.
	const auto seen = [&](double away, const char *name) {
		world.Seen.CameraFrame =
			core::CFrame::LookAt({0.0f, float(away * 0.2), 0.0f}, {0.0f, 0.0f, float(-away)});
		world.Settle();
		const std::vector<uint8_t> picture = world.Take(name);
		std::array<double, 3> sum{};
		for (size_t at = 0; at < picture.size(); at += 4)
			for (size_t channel = 0; channel < 3; ++channel)
				sum[channel] += double(picture[at + channel]) / double(picture.size() / 4);
		return sum;
	};
	const auto near = seen(3000.0, "terrain-far-3.bmp");
	const auto far = seen(60'000.0, "terrain-far-60.bmp");
	INFO("near " << near[0] << " " << near[1] << " " << near[2]);
	INFO("far " << far[0] << " " << far[1] << " " << far[2]);
	CHECK(near[0] > near[2] * 1.5);
	for (size_t channel = 0; channel < 3; ++channel)
		CHECK(std::abs(near[channel] - far[channel]) < 6.0);

	// Half way into a fog it is half of each, and not the fog alone.
	world.Seen.Lighting.FogStart = 20'000.0f;
	world.Seen.Lighting.FogEnd = 100'000.0f;
	world.Seen.Lighting.FogColor = {0.1f, 0.2f, 0.9f};
	const auto fogged = seen(60'000.0, "terrain-far-fog.bmp");
	INFO("fogged " << fogged[0] << " " << fogged[1] << " " << fogged[2]);
	CHECK(fogged[2] > far[2] + 20.0);
	CHECK(fogged[0] > far[0] * 0.4);
	CHECK(fogged[0] < far[0] - 10.0);
}

TEST_CASE("a hill kilometres off casts its shadow on the ground", "[render][terrain][gpu]") {
	GroundWorld world(640, 360);
	world.Recipe().Generator = core::Name("Flat");
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 8000.0f;
	world.AddLayer("Ground", {.Colour = {0.6f, 0.6f, 0.6f}, .Index = 0});
	world.Seen.Camera.FarPlane = 8000.0f;
	world.Seen.Camera.FieldOfViewRadians = 0.25f;
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 1600.0f, 2600.0f}, {0.0f, 0.0f, 0.0f});
	// The sun shines on every side of the tower this eye sees, so what is dark is shadow.
	const auto dark = [&](const char *name) {
		world.Settle();
		return Count(world.Take(name), [](int r, int g, int b) { return r + g + b < 450; });
	};
	CHECK(dark("terrain-shadow-none.bmp") == 0);
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Shape = scene::TerrainBrushShape::Box, .Centre = {0.0, 60.0, 0.0}, .Extent = {110, 120, 110}}
		)
	);
	const size_t shadow = dark("terrain-shadow-far.bmp");
	INFO(shadow << " pixels in shadow");
	CHECK(shadow > 2'000);
	CHECK(shadow < 20'000);
}

// The sun's wide maps draw the ground a level coarser than the camera sees it. The true answer is a walk
// along the height function: a slope whose ray clears the ground by a few texels has no speck of shadow,
// and where the ray goes that deep under a ridge there is no speck of light.
TEST_CASE("coarser ground in the sun's wide maps shades as the ground does", "[render][terrain][gpu]") {
	constexpr int WIDE = 480, HIGH = 270;
	GroundWorld world(WIDE, HIGH);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().Enabled = true;
	world.Recipe().VerticalExtent = 1600.0f;
	world.Settings().Horizon = 8'000.0f;
	world.Settings().VoxelSize = 4.0f;
	world.AddLayer("Ground", {.Colour = {0.6f, 0.6f, 0.6f}, .Index = 0});
	world.Seen.Camera.FarPlane = 12'000.0f;
	world.Seen.Camera.FieldOfViewRadians = 0.9f;
	world.Seen.Lighting.Direct = {2.0f, 2.0f, 2.0f};
	const core::Vector3 toSun = core::Vector3{0.75f, 0.34f, 0.3f}.Unit();
	world.Seen.Lighting.Direction = toSun * -1.0f;
	const float up = std::tan(world.Seen.Camera.FieldOfViewRadians * 0.5f);
	struct Tally {
		size_t Lit = 0, Specks = 0, Shaded = 0, Leaks = 0;
	};
	// Of the middle and of the far map.
	std::array<Tally, 2> tallies;
	for (const auto &[name, eye, target] : {
			 std::tuple{
				 "terrain-wide-near.bmp",
				 core::Vector3{0.0f, 100.0f, 0.0f},
				 core::Vector3{-300.0f, -282.0f, -600.0f}
			 },
			 std::tuple{
				 "terrain-wide-far.bmp",
				 core::Vector3{0.0f, 1500.0f, 0.0f},
				 core::Vector3{-1200.0f, -200.0f, -3000.0f}
			 },
		 }) {
		const core::CFrame frame = world.Seen.CameraFrame = core::CFrame::LookAt(eye, target);
		world.Settle();
		const std::vector<uint8_t> pixels = world.Take(name);
		const scene::TerrainField field = world.Ground->Ground.Field();
		const auto over = [&](const core::Vector3 &at) {
			return at.Y - field.Ground(field.Context, at.X, at.Z);
		};
		const auto rise = [&](const core::Vector3 &at, const core::Vector3 &step) {
			return over(at + step) - over(at - step);
		};
		const BeamUniforms &beams = RendererAccess::State(world.Device.Render)->Beams;
		REQUIRE(beams.SunCascade.z == 1.0f);
		for (int y = 1; y < HIGH; y += 2)
			for (int x = 1; x < WIDE; x += 2) {
				const core::Vector3 ray = frame.VectorToWorldSpace(
					core::Vector3{
						((float(x) + 0.5f) / WIDE * 2.0f - 1.0f) * up * float(WIDE) / HIGH,
						(1.0f - (float(y) + 0.5f) / HIGH * 2.0f) * up,
						-1.0f
					}
						.Unit()
				);
				float away = 0.0f;
				while (away < 6'000.0f && over(eye + ray * away) > 0.0f)
					away += 6.0f;
				if (away >= 6'000.0f) continue;
				for (float step = 3.0f; step > 0.01f; step *= 0.5f)
					away += over(eye + ray * away) > 0.0f ? step : -step;
				const core::Vector3 at = eye + ray * away;
				const core::Vector3 normal =
					core::Vector3{rise(at, {3.0f, 0.0f, 0.0f}), 6.0f, rise(at, {0.0f, 0.0f, 3.0f})}.Unit();
				// What the eye or the sun only grazes is neither.
				if (normal.Dot(ray) > -0.15f || normal.Dot(toSun) < 0.3f) continue;
				const glm::vec4 inMiddle = beams.SunMiddle * glm::vec4(at.X, at.Y, at.Z, 1.0f);
				const bool far = std::max(std::abs(inMiddle.x), std::abs(inMiddle.y)) > 0.8f;
				const glm::mat4 &light = far ? beams.SunFar : beams.SunMiddle;
				const float texel =
					2.0f * beams.SunCascade.y / glm::length(glm::vec3(light[0].x, light[1].x, light[2].x));
				// By how many texels the ray clears the ground, and how deep it goes under it. A
				// ridge far off has wide cells, twice as wide in the map as for the camera, and
				// its crest may be lower by as much.
				float clear = 1e9f, under = 1e9f;
				for (float along = texel * 6.0f; along < 3'000.0f; along += std::max(texel, 4.0f)) {
					const core::Vector3 passed = at + toSun * along;
					const float cell = std::max((passed - eye).Magnitude() / 48.0f, 8.0f),
								high = over(passed);
					clear = std::min(clear, high / texel);
					under = std::min(under, high / (texel * 3.0f + cell));
				}
				const size_t pixel = size_t(y * WIDE + x) * 4;
				const int bright = std::max({pixels[pixel], pixels[pixel + 1], pixels[pixel + 2]});
				Tally &tally = tallies[far];
				if (clear > 3.0f)
					++tally.Lit, tally.Specks += bright < 160;
				else if (under < -1.0f)
					++tally.Shaded, tally.Leaks += bright > 160;
			}
		// With about a quarter of the triangles.
		const TerrainCounts &counts = world.Drawn().Counts();
		CHECK(counts.DrawnTriangles[size_t(TerrainEye::SunFar)] > counts.Triangles / 8);
		CHECK(counts.DrawnTriangles[size_t(TerrainEye::SunFar)] < counts.Triangles / 3);
		CHECK(
			counts.DrawnTriangles[size_t(TerrainEye::SunMiddle)] <
			counts.DrawnTriangles[size_t(TerrainEye::SunFar)]
		);
	}
	for (const Tally &tally : tallies) {
		INFO(
			(&tally == &tallies[0] ? "middle map: " : "far map: ")
			<< tally.Lit << " lit with " << tally.Specks << " specks of shadow, " << tally.Shaded
			<< " shaded with " << tally.Leaks << " specks of light"
		);
		CHECK(tally.Lit > 3'000);
		CHECK(tally.Shaded > 700);
		CHECK(tally.Specks <= tally.Lit / 500);
		CHECK(tally.Leaks <= tally.Shaded / 500);
	}
}

// The sun's share of a slope is found from the depth that was stored for it. The nearer the near plane,
// the more metres one step of that depth is worth, and the slope must not shade itself for that. The eye
// stands 18 km out, where a walk across a large world ends. Its near plane is a centimetre, and it must see
// the hills as one of ten metres shows them: wide, on grazed slopes 6 km off, and at a horizon with no sky
// among its hills.
TEST_CASE("hills kilometres off have no dark slopes and no specks of shadow", "[render][terrain][gpu]") {
	GroundWorld world(480, 270);
	world.Recipe().Generator = core::Name("terrain_picture.Rough");
	world.Recipe().Enabled = true;
	world.Recipe().VerticalExtent = 1200.0f;
	world.Settings().Horizon = 100'000.0f;
	world.Settings().VoxelSize = 4.0f;
	// A third of the usual, which is ground enough for this and quick to make.
	world.Settings().Detail = 1.0f;
	world.AddLayer("Ground", {.Colour = {0.6f, 0.6f, 0.6f}, .Index = 0});
	world.Seen.Camera.FarPlane = 120'000.0f;
	// Low, so it grazes many slopes.
	world.Seen.Lighting.Direction = core::Vector3{-0.7f, -0.4f, -0.3f}.Unit();
	const core::Vector3 eye{0.0f, 1500.0f, -18'000.0f};
	const struct {
		const char *Name;
		core::Vector3 At;
		float FieldOfView;
	} views[] = {
		{"wide", {0.0f, 300.0f, -26'000.0f}, 0.9f},
		{"slopes", {0.0f, 0.0f, -24'000.0f}, 0.35f},
		{"horizon", {0.0f, 500.0f, -108'000.0f}, 0.05f},
	};
	for (const auto &view : views) {
		world.Seen.Camera.FieldOfViewRadians = view.FieldOfView;
		world.Seen.CameraFrame = core::CFrame::LookAt(eye, view.At);
		const auto picture = [&](float nearPlane, const char *name) {
			world.Seen.Camera.NearPlane = nearPlane;
			world.Settle();
			return world.Take((std::string("terrain-hills-") + view.Name + name).c_str());
		};
		const std::vector<uint8_t> fine = picture(10.0f, "-fine.bmp");
		const LightApart apart(fine, picture(0.01f, ".bmp"));
		INFO(view.Name << ": " << apart.Said());
		if (std::getenv("TERRAIN_PICTURES") != nullptr) WARN(view.Name << ": " << apart.Said());
		CHECK(apart.Ground > 30'000);
		CHECK(apart.Darker < apart.Ground / 20'000);
		CHECK(apart.Lighter < apart.Ground / 20'000);
	}
}
