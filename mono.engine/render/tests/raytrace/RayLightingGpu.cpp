// The `ray-trace` and `path-trace` nodes inside the frames the engine ships, held
// against the picture `reference-trace` settles on from the same camera.

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "WideLand.hpp"
#include "raytrace/PathTracer.hpp"
#include "raytrace/RayScene.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cmath>
#include <string>

TEST_SUITE_ID("engine.render.raytrace.realtime")
TEST_DEPENDS("engine.render.raytrace.node")
TEST_DEPENDS("engine.render.upscalegpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 240, HEIGHT = 160;
	const core::Name REFERENCE("reference");
	const glm::quat AHEAD(1, 0, 0, 0);

	std::string Preset(const char *name, std::string_view settings = {}) {
		const graph::PipelineDocument *document = graph::BuiltinFrame(core::Name(name));
		REQUIRE(document != nullptr);
		return graph::Write(*document) + std::string(settings) + ExportNode("image-export", "upscaled");
	}

	// Nothing drawn small, so what is left is the lighting's own error.
	std::string FullSize(const char *name, std::string_view settings = {}) {
		return Preset(name, "set \"scale\" \"1\" \"upscale\"\n" + std::string(settings));
	}

	std::string Raster() {
		return graph::Write(graph::DefaultPbrDocument()) + ExportNode("image-export", "wormholed");
	}

	// A room lit through its open side and by a panel in the ceiling, with a red
	// wall, a green wall, a block, and a mirror that shows what is behind the camera.
	void Furnish(Stage &stage) {
		stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
		stage.View.Lighting.Direction = {0.35f, -0.62f, -0.7f};
		const core::Color3 white{0.8f, 0.8f, 0.8f};
		const float quarter = std::numbers::pi_v<float> / 2;
		const glm::quat rightwards = glm::angleAxis(quarter, glm::vec3(0, 1, 0));
		const glm::quat leftwards = glm::angleAxis(-quarter, glm::vec3(0, 1, 0));
		stage.Add({0, -2, -5}, UPWARDS, {8, 10}, white);
		stage.Add({0, 2.4f, -6}, glm::angleAxis(quarter, glm::vec3(1, 0, 0)), {8, 6}, white);
		stage.Add({0, 0, -9}, AHEAD, {8, 6}, white);
		stage.Add({-4, 0, -5}, rightwards, {10, 6}, {0.75f, 0.1f, 0.08f});
		stage.Add({4, 0, -5}, leftwards, {10, 6}, {0.12f, 0.6f, 0.16f});
		scene::DrawInstance &panel =
			stage.Add({-1, 2.35f, -6}, glm::angleAxis(quarter, glm::vec3(1, 0, 0)), {2, 2}, white);
		panel.EmissiveTint = {1.0f, 0.9f, 0.7f};
		panel.EmissiveStrength = 5.0f;
		// A block of four sides and a top.
		const glm::vec3 at{1.2f, -1.2f, -6};
		for (int side = 0; side < 4; ++side) {
			const glm::quat turn = glm::angleAxis(0.4f + quarter * float(side), glm::vec3(0, 1, 0));
			stage.Add(at + turn * glm::vec3(0, 0, 0.8f), turn, {1.6f, 1.6f}, white);
		}
		stage.Add(
			at + glm::vec3(0, 0.8f, 0),
			glm::angleAxis(0.4f, glm::vec3(0, 1, 0)) * UPWARDS,
			{1.6f, 1.6f},
			white
		);
		scene::DrawInstance &mirror =
			stage.Add({-1.6f, 0, -8.95f}, AHEAD, {2.6f, 2.6f}, {0.95f, 0.95f, 0.95f});
		mirror.RoughnessMap = core::Name("stage.black");
		mirror.MetalnessMap = core::Name("stage.white");
		mirror.SpecularFactor = 1.0f;
		// Behind the camera, seen only in the mirror.
		scene::DrawInstance &sign = stage.Add(
			{-3.5f, 0, 6}, glm::angleAxis(2 * quarter, glm::vec3(0, 1, 0)), {4, 4}, {0.1f, 0.2f, 0.9f}
		);
		sign.EmissiveTint = {0.1f, 0.25f, 1.0f};
		sign.EmissiveStrength = 1.0f;
	}

	// The settled picture of the scene as it stands.
	HdrImage Settled(Stage &stage, uint32_t bounces = 3) {
		const core::Name pipeline = stage.View.Pipeline;
		const size_t slot = stage.View.Slot;
		stage.View.Pipeline = core::Name("truth");
		stage.View.Slot = 20;
		stage.Use(
			BeforeOutput(
				graph::Write(graph::DefaultPbrDocument()),
				"resource \"radiance\" storage RGBA16F\nnode \"reference\" \"reference-trace\" view\n"
				"reads \"view-camera\" \"camera\"\nwrites \"radiance\" \"radiance\"\n"
				"set \"samples-per-frame\" \"64\"\nset \"noise-target\" \"0\"\n"
				"set \"sample-target\" \"2048\"\nset \"max-bounces\" \"" +
					std::to_string(bounces) + "\"\n"
			) +
			ExportNode("image-export", "radiance")
		);
		// The trees arrive over the first few frames, and only then does it count.
		const auto settled = [&stage] {
			return ReferenceStateOf(stage.Fixture.Render, stage.View.Slot, REFERENCE).Phase ==
				   ReferencePhase::Converged;
		};
		for (int frame = 0; frame < 200 && !settled(); ++frame)
			stage.Draw();
		REQUIRE(settled());
		HdrImage image = stage.Capture("image-export");
		stage.View.Pipeline = pipeline;
		stage.View.Slot = slot;
		return image;
	}

	// The part of the picture whose displayed value is off by more than `limit`.
	float Outliers(const HdrImage &image, const HdrImage &truth, float limit) {
		size_t count = 0;
		for (size_t index = 0; index < image.Pixels.size(); ++index) {
			const glm::vec3 apart = glm::min(glm::vec3(image.Pixels[index]), glm::vec3(1.0f)) -
									glm::min(glm::vec3(truth.Pixels[index]), glm::vec3(1.0f));
			count += std::max({apart.r, apart.g, apart.b}) > limit ? 1 : 0;
		}
		return float(count) / float(image.Pixels.size());
	}

	// The land of `WideLand` under a low sun, seen from sixty metres up.
	void OverLand(Stage &stage, const WideLand &land) {
		stage.Rows = land.Rows;
		stage.View.InstanceRevision = 7;
		stage.View.Camera.FieldOfViewRadians = 1.1f;
		stage.View.Camera.FarPlane = 12'000.0f;
		stage.View.Lighting.Direct = {2.2f, 2.0f, 1.8f};
		stage.View.Lighting.Direction = {0.5f, -0.55f, -0.65f};
		stage.View.Lighting.OutdoorAmbient = {0.45f, 0.55f, 0.75f};
		stage.View.CameraFrame = core::CFrame::Angles(-0.12f, 0.0f, 0.0f);
		stage.View.CameraFrame.Position = {0.0f, 60.0f, 0.0f};
	}

	// Draws until rays meet the whole of what they are meant to.
	RayScene &Arrived(Stage &stage) {
		stage.Draw();
		RayScene &scene = RaySceneFor(*RendererAccess::State(stage.Fixture.Render), stage.View, true);
		for (int frame = 0; frame < 400 && (frame < 16 || !scene.Complete()); ++frame)
			stage.Draw();
		return scene;
	}

	// How far a picture is from the reference where it shows a surface. The sky is
	// none, and only the reference draws one in a world without.
	float LandError(const HdrImage &image, const HdrImage &truth) {
		return DisplayError(image, truth, [&image](uint32_t x, uint32_t y) {
			return glm::dot(image.At(x, y), glm::vec3(1.0f)) > 0.0f;
		});
	}
}

TEST_CASE("the traced frames come close to the reference and stay still", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	const HdrImage truth = Settled(stage);
	truth.Save("room-reference");
	stage.Use(Raster());
	const HdrImage plain = stage.Capture("image-export");
	plain.Save("room-raster");
	const float raster = DisplayError(plain, truth);
	const std::array names{"Ray Traced Performance", "Ray Traced Quality", "Path Traced"};
	std::array<float, 3> errors{};
	for (size_t index = 0; index < names.size(); ++index) {
		stage.Use(Preset(names[index]));
		stage.View.Slot = 1 + index;
		const FrameResult first = stage.Draw();
		CHECK(first.Ran(core::Name(index == 2 ? "path-trace" : "ray-trace")));
		const float cold = DisplayError(stage.Capture("image-export"), truth);
		for (int frame = 0; frame < 80; ++frame)
			stage.Draw();
		const HdrImage settled = stage.Capture("image-export");
		settled.Save("room-" + std::string(names[index]));
		const HdrImage next = stage.Capture("image-export");
		errors[index] = DisplayError(settled, truth);
		const float boil = DisplayError(next, settled);
		UNSCOPED_INFO(
			names[index] << ": first " << cold << ", settled " << errors[index] << ", boil " << boil
						 << ", brighter by a quarter " << Outliers(settled, truth, 0.25f)
		);
		CHECK(boil < 0.01f);
		CHECK(Outliers(settled, truth, 0.25f) < 0.01f);
	}
	INFO("raster " << raster);
	CHECK(errors[0] < 0.6f * raster);
	CHECK(errors[1] < errors[0]);
	CHECK(errors[2] < errors[0]);
	CHECK(errors[2] < 0.06f);
}

TEST_CASE("the traced light follows a moving camera and a moving block", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		stage.View.CameraFrame.Position.X = -0.8f;
		stage.Use(Preset(name));
		for (int frame = 0; frame < 40; ++frame)
			stage.Draw();
		for (int frame = 0; frame < 20; ++frame) {
			stage.View.CameraFrame.Position.X += 0.04f;
			for (size_t row = 6; row < 11; ++row)
				stage.Rows[row].Frame.Position.X -= 0.03f;
			stage.Draw();
		}
		stage.View.CameraFrame.Position.X += 0.04f;
		const HdrImage image = stage.Capture("image-export");
		const HdrImage truth = Settled(stage);
		image.Save(std::string("moving-") + name);
		truth.Save(std::string("moving-reference-") + name);
		for (size_t row = 6; row < 11; ++row)
			stage.Rows[row].Frame.Position.X += 0.6f;
		const float error = DisplayError(image, truth), spots = Outliers(image, truth, 0.25f);
		INFO(name << ": " << error << ", brighter by a quarter " << spots);
		CHECK(error < 0.11f);
		CHECK(spots < 0.02f);
	}
}

TEST_CASE("each traced effect can be switched off by itself", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	const auto settled = [&](const std::string &document) {
		stage.Use(document);
		++stage.View.Slot;
		for (int frame = 0; frame < 48; ++frame)
			stage.Draw();
		return stage.Capture("image-export");
	};
	const HdrImage raster = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"indirect\" \"off\" \"ray-trace\"\n"
		"set \"reflections\" \"off\" \"ray-trace\"\n"
	));
	// The mirror's middle shows the blue sign only once reflections are traced.
	const uint32_t x = uint32_t((0.5f - 1.6f / 8.95f / (2 * 1.5f)) * WIDTH), y = HEIGHT / 2;
	CHECK(raster.At(x, y).b < 0.3f);
	const HdrImage reflected = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"indirect\" \"off\" \"ray-trace\"\n"
	));
	reflected.Save("reflections-only");
	CHECK(reflected.At(x, y).b > 0.7f);
	CHECK(reflected.At(x, y).b > 2.0f * reflected.At(x, y).r);

	// The ceiling panel lights the room only through a bounce.
	const HdrImage bounced = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"reflections\" \"off\" \"ray-trace\"\n"
	));
	bounced.Save("bounce-only");
	const HdrImage shut = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"reflections\" \"off\" \"ray-trace\"\n"
		"set \"indirect-kind\" \"occlusion\" \"ray-trace\"\n"
	));
	const glm::vec3 wall = bounced.At(WIDTH / 8, HEIGHT / 3);
	CHECK(wall.r > raster.At(WIDTH / 8, HEIGHT / 3).r + 0.05f);
	CHECK(wall.r > shut.At(WIDTH / 8, HEIGHT / 3).r + 0.05f);
}

TEST_CASE("traced histories belong to one view each and do not outlive a cut", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	stage.Use(Preset("Path Traced"));
	const auto look = [&](size_t slot, float x) {
		stage.View.Slot = slot;
		stage.View.CameraFrame.Position.X = x;
		stage.Draw();
	};
	for (int frame = 0; frame < 48; ++frame) {
		look(3, -0.5f);
		look(4, 0.5f);
	}
	look(3, -0.5f);
	const HdrImage together = stage.Capture("image-export");
	for (int frame = 0; frame < 49; ++frame)
		look(5, -0.5f);
	const HdrImage alone = stage.Capture("image-export");
	CHECK(DisplayError(together, alone) < 0.03f);

	// Far off and back: the first frame back knows no more than a new view's.
	look(3, 80.0f);
	stage.View.CameraFrame.Position.X = -0.5f;
	const HdrImage back = stage.Capture("image-export");
	stage.View.Slot = 6;
	const HdrImage fresh = stage.Capture("image-export");
	const float kept = DisplayError(back, alone), started = DisplayError(fresh, alone);
	INFO("after a cut " << kept << ", from nothing " << started);
	CHECK(kept > 0.6f * started);
	CHECK(kept < 1.5f * started);
}

// Plants are boxes of haze to a ray, so what they do to the light around them is
// checked against the same plants traced leaf by leaf.
TEST_CASE("a grove shades the ground as its plants do", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.OutdoorAmbient = {0.35f, 0.45f, 0.6f};
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	stage.View.Lighting.Direction = {0.25f, -0.55f, 0.8f};
	// The grove from close by, where the sun's maps show the plants, and through a long
	// lens from past where they do.
	const bool far = GENERATE(false, true);
	const float away = far ? 900.0f : 47.0f;
	stage.View.CameraFrame = core::CFrame::Angles(-0.5f, 0.0f, 0.0f);
	stage.View.CameraFrame.Position = {0.0f, away * std::sin(0.5f), -30.0f + away * std::cos(0.5f)};
	stage.View.Camera.FieldOfViewRadians = far ? 0.082f : 1.4f;
	stage.View.Camera.FarPlane = 2000.0f;
	const std::string shot = far ? "grove-far-" : "grove-near-";
	stage.Add({0, 0, -20}, UPWARDS, {300, 300}, {0.6f, 0.6f, 0.6f});

	scene::RegisterSceneClasses();
	ecs::Store store("ray-grove");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	const core::Name mesh("ray-grove.tree");
	auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
	look.Meshes[0] = mesh;
	look.AlphaCutoff = 0.0f;
	const FoliageShape tree = FoliageTreeShape(60);
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, tree.Mesh));

	const size_t bare = stage.Rows.size();
	FoliageChance chance{11};
	std::vector<scene::FoliageInstance> plants;
	const core::Vector3 centre = (tree.Mesh.Minimum + tree.Mesh.Maximum) * 0.5f;
	const core::Vector3 half = (tree.Mesh.Maximum - tree.Mesh.Minimum) * 0.5f;
	for (int plant = 0; plant < 60; ++plant) {
		core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
		frame.Position = {chance(-24.0f, 24.0f), 0.0f, chance(-46.0f, -18.0f)};
		const float size = chance(0.9f, 1.3f);
		plants.push_back(scene::MakeFoliageInstance(frame, size));
		scene::DrawInstance row;
		row.Source = 100 + uint64_t(plant);
		row.Mesh = mesh;
		row.Texture = core::Name("stage.white");
		row.Tint = {0.2f, 0.35f, 0.1f};
		row.Frame = frame;
		row.Frame.Position = row.Frame.Position + centre * size;
		row.HalfExtent = half * size;
		row.SpecularFactor = 0.0f;
		stage.Rows.push_back(row);
	}
	const HdrImage truth = Settled(stage);
	truth.Save(shot + "reference");
	stage.Rows.resize(bare);
	const HdrImage empty = Settled(stage);
	empty.Save(shot + "empty");

	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	stage.View.Slot = 3;
	stage.Use(FullSize("Path Traced"));
	for (int frame = 0; frame < 60; ++frame)
		stage.Draw();
	const HdrImage image = stage.Capture("image-export");
	image.Save(shot + "haze");

	// The open ground this side of the grove, where its shadows fall.
	const auto brightness = [&](const HdrImage &of) {
		double sum = 0.0;
		for (uint32_t y = HEIGHT * 6 / 10; y < HEIGHT * 8 / 10; ++y)
			for (uint32_t x = WIDTH / 4; x < WIDTH * 3 / 4; ++x)
				sum += glm::dot(of.At(x, y), glm::vec3(1.0f / 3.0f));
		return float(sum / (HEIGHT / 5 * (WIDTH / 2)));
	};
	const float real = brightness(truth), hazed = brightness(image), open = brightness(empty);
	INFO("traced leaf by leaf " << real << ", as haze " << hazed << ", without " << open);
	CHECK(real < 0.95f * open);
	CHECK(std::abs(hazed - real) < (far ? 0.75f : 0.25f) * (open - real));

	// A felled grove takes its shade with it.
	stage.View.Foliage = {};
	for (int frame = 0; frame < 60; ++frame)
		stage.Draw();
	const HdrImage felled = stage.Capture("image-export");
	felled.Save(shot + "felled");
	CHECK(std::abs(brightness(felled) - open) < 0.04f * open);
}

// Sixteen kilometres with 131,072 things on them, which hold hundreds of millions of
// triangles: far more than a tree of boxes can.
TEST_CASE(
	"rays light a view over kilometres from a small part of its triangles", "[render][gpu][raytrace][.]"
) {
	Stage stage(640, 360);
	const WideLand land(stage.Fixture.Render);
	OverLand(stage, land);
	const HdrImage truth = Settled(stage);
	truth.Save("wide-reference");

	stage.View.Slot = 3;
	stage.Use(FullSize("Ray Traced Quality"));
	const RayScene &scene = Arrived(stage);
	CHECK(scene.Complete());
	CHECK(scene.Geometry.TriangleCount() > 200'000);
	CHECK(scene.Geometry.TriangleCount() <= RayThinning{}.MostTriangles);
	CHECK(scene.LeftOut > land.Rows.size() / 5);
	// On the way, and at rest where the reference stands.
	for (int frame = 24; frame > 0; --frame) {
		stage.View.CameraFrame.Position.Z = 0.8f * float(frame);
		stage.Draw();
	}
	stage.View.CameraFrame.Position.Z = 0.0f;
	const HdrImage moving = stage.Capture("image-export");
	moving.Save("wide-moving");
	for (int frame = 0; frame < 32; ++frame)
		stage.Draw();
	const HdrImage still = stage.Capture("image-export");
	still.Save("wide-still");
	const float passing = LandError(moving, truth), resting = LandError(still, truth);
	INFO("error on the move " << passing << ", at rest " << resting);
	CHECK(passing < 0.1f);
	CHECK(resting < 0.09f);
}

// Coarser meshes keep the budget, not holes, a step every thirty frames.
TEST_CASE("a traced scene stays within its budget of triangles", "[render][gpu][raytrace][.]") {
	Stage stage(640, 360);
	const WideLand land(stage.Fixture.Render, 8192, 2000.0f);
	OverLand(stage, land);
	const HdrImage truth = Settled(stage);
	truth.Save("budget-reference");

	stage.View.Slot = 3;
	stage.Use(FullSize("Ray Traced Quality"));
	const RayScene &scene = Arrived(stage);
	const size_t whole = scene.Geometry.TriangleCount();
	const HdrImage free = stage.Capture("image-export");
	free.Save("budget-none");

	const size_t most = whole / 2;
	stage.Use(FullSize(
		"Ray Traced Quality", "set \"most-triangles\" \"" + std::to_string(most) + "\" \"ray-trace\"\n"
	));
	for (int frame = 0; frame < 900 && scene.Geometry.TriangleCount() > most; ++frame)
		stage.Draw();
	INFO(whole << " triangles, " << scene.Geometry.TriangleCount() << " in a budget of " << most);
	CHECK(scene.Geometry.TriangleCount() <= most);
	for (int frame = 0; frame < 32; ++frame)
		stage.Draw();
	const HdrImage tight = stage.Capture("image-export");
	tight.Save("budget-half");
	const float before = LandError(free, truth), after = LandError(tight, truth);
	INFO("error " << before << ", in the budget " << after);
	CHECK(after < 1.2f * before);
}
