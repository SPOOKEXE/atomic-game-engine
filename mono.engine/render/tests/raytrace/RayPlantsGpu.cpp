// The plants of a `FoliageField` in the picture everything else is held against:
// leaf by leaf where the scene has room, haze past it, and in no other scene.

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "Truth.hpp"
#include "raytrace/RayScene.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.plants")
TEST_DEPENDS("engine.render.raytrace.node")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	const core::Name SPECIES("Plant");

	// A field of one species in a store of its own.
	struct Wood {
		ecs::Store Store{"ray-plants"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Views;

		explicit Wood(core::Name mesh) {
			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), SPECIES.Text());
			REQUIRE(Store.SetParent(Species, Field));
			Look().Meshes[0] = mesh;
			Look().Translucency = 0.0f;
			Look().ImpostorDistance = -1.0f;
		}

		scene::FoliageSpecies &Look() {
			return *Store.GetMutable<scene::FoliageSpecies>(Species);
		}

		void Plant(std::vector<scene::FoliageInstance> plants) {
			REQUIRE(scene::AddFoliage(Store, Field, SPECIES, std::move(plants)));
		}

		void Show(Stage &stage) {
			CollectFoliage(Store, Views);
			stage.View.Foliage = Views;
		}
	};

	const RayScene *SceneFor(Stage &stage, RayUse use) {
		const RendererAccess::Impl &state = *RendererAccess::State(stage.Fixture.Render);
		if (state.Rays == nullptr) return nullptr;
		for (const RayTraceState::World &world : state.Rays->Worlds)
			if (world.Use == use) return world.Scene.get();
		return nullptr;
	}

	void Daylight(Stage &stage) {
		stage.View.Lighting.OutdoorAmbient = {0.35f, 0.45f, 0.6f};
		stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
		stage.View.Lighting.Direction = {0.25f, -0.55f, 0.8f};
	}

	// A square a metre across that faces +Z, painted, as leaf or as bark.
	assets::MeshData Square(float leaf, const std::array<float, 3> &paint) {
		FoliageShape shape;
		shape.Quad(
			{core::Vector3{-0.5f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f}, {0.5f, 1.0f, 0.0f}, {-0.5f, 1.0f, 0.0f}},
			paint,
			leaf > 0.5f
		);
		constexpr float CORNERS[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
		for (size_t corner = 0; corner < 4; ++corner) {
			shape.Mesh.Vertices[corner].TexCoord[0] = CORNERS[corner][0];
			shape.Mesh.Vertices[corner].TexCoord[1] = CORNERS[corner][1];
		}
		shape.Mesh.ComputeBounds();
		return shape.Mesh;
	}
}

TEST_CASE("the reference shows a grove as its plants stand", "[render][gpu][raytrace][foliage][.]") {
	Stage stage(240, 160);
	Daylight(stage);
	stage.View.CameraFrame = core::CFrame::Angles(-0.12f, 0.0f, 0.0f);
	stage.View.CameraFrame.Position = {0.0f, 4.0f, 6.0f};
	stage.View.Camera.FarPlane = 500.0f;
	stage.Add({0, 0, -20}, UPWARDS, {300, 300}, {0.6f, 0.6f, 0.6f});
	const size_t bare = stage.Rows.size();
	const HdrImage empty = TracedTruth(stage, 256, 4);

	// Without channels of its own, so a draw row can show the same plant.
	const core::Name mesh("ray-plants.tree");
	FoliageShape tree = FoliageTreeShape(60);
	for (auto &channel : tree.Mesh.Attributes)
		channel.clear();
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, tree.Mesh));
	Wood wood(mesh);
	// What a ray takes a row without a map for.
	wood.Look().Roughness = 0.65f;
	wood.Look().AlphaCutoff = 0.0f;

	FoliageChance chance{11};
	std::vector<scene::FoliageInstance> plants;
	const core::Vector3 centre = (tree.Mesh.Minimum + tree.Mesh.Maximum) * 0.5f;
	const core::Vector3 half = (tree.Mesh.Maximum - tree.Mesh.Minimum) * 0.5f;
	const core::Color3 green{51.0f / 255.0f, 102.0f / 255.0f, 26.0f / 255.0f};
	for (int plant = 0; plant < 40; ++plant) {
		core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
		frame.Position = {chance(-16.0f, 16.0f), 0.0f, chance(-36.0f, -6.0f)};
		const float size = chance(0.9f, 1.3f);
		plants.push_back(scene::MakeFoliageInstance(frame, size, green));
		scene::DrawInstance row;
		row.Source = 100 + uint64_t(plant);
		row.Mesh = mesh;
		row.Texture = core::Name("stage.white");
		row.Tint = green;
		// The turn as the plant holds it.
		row.Frame = scene::FoliageInstanceFrame(plants.back());
		row.Frame.Position = row.Frame.Position + row.Frame.VectorToWorldSpace(centre * size);
		row.HalfExtent = half * size;
		row.SpecularFactor = 0.5f;
		stage.Rows.push_back(row);
	}
	const HdrImage rows = TracedTruth(stage, 256, 4);
	rows.Save("plants-rows");
	stage.Rows.resize(bare);
	wood.Plant(plants);
	wood.Show(stage);
	const HdrImage grown = TracedTruth(stage, 256, 4);
	grown.Save("plants-reference");
	const RayScene *scene = SceneFor(stage, RayUse::Reference);
	REQUIRE(scene != nullptr);
	CHECK(scene->PlantsGrown == plants.size());
	CHECK(scene->PlantsRefused == 0);
	const float apart = DisplayError(grown, rows), missing = DisplayError(empty, rows);
	INFO("as rows " << apart << ", without plants " << missing);
	CHECK(missing > 0.1f);
	CHECK(apart < 0.1f * missing);

	// The frames that light a game by rays keep their haze, and nothing keeps a plant once
	// no reference is drawn.
	stage.Use(Preset("Ray Traced Performance"));
	stage.Draw();
	const RayScene *light = SceneFor(stage, RayUse::Light);
	REQUIRE(light != nullptr);
	CHECK(light->PlantsGrown == 0);
	CHECK(light->Geometry.InstanceCount() < 10);
	for (int frame = 0; frame < 250; ++frame)
		stage.Draw();
	CHECK(SceneFor(stage, RayUse::Reference) == nullptr);

	// A felled grove is gone from the next one.
	stage.View.Foliage = {};
	CHECK(DisplayError(TracedTruth(stage, 256, 4), empty) < 0.02f);
}

TEST_CASE(
	"the reference paints a plant and lets light through its leaves", "[render][gpu][raytrace][foliage][.]"
) {
	Stage stage(160, 80);
	stage.View.Lighting.Direct = {2.0f, 2.0f, 2.0f};
	stage.View.Camera.FieldOfViewRadians = 0.6f;
	stage.View.CameraFrame.Position = {0.0f, 0.5f, 4.0f};
	const core::Name leaf("ray-plants.leaf"), bark("ray-plants.bark");
	REQUIRE(stage.Fixture.Render.AddMesh(leaf, Square(1.0f, {0.5f, 0.5f, 0.25f})));
	REQUIRE(stage.Fixture.Render.AddMesh(bark, Square(0.0f, {0.5f, 0.5f, 0.25f})));
	// The left square and the right one, seen from the front with the sun at `towards`.
	const auto seen = [&](float translucency, float towards) {
		Wood leaves(leaf), wood(bark);
		leaves.Look().Translucency = wood.Look().Translucency = translucency;
		const core::Color3 red{1.0f, 0.2f, 0.2f};
		leaves.Plant({scene::MakeFoliageInstance(core::CFrame(core::Vector3(-0.7f, 0, 0)), 1.0f, red)});
		wood.Plant({scene::MakeFoliageInstance(core::CFrame(core::Vector3(0.7f, 0, 0)), 1.0f, red)});
		leaves.Show(stage);
		wood.Show(stage);
		std::vector<FoliageFieldView> both = leaves.Views;
		both.insert(both.end(), wood.Views.begin(), wood.Views.end());
		both.back().Source.Id = both.front().Source.Id + 1;
		both.back().Revision += 1000 + uint64_t(translucency * 100.0f);
		stage.View.Foliage = both;
		stage.View.Lighting.Direction = {0.0f, 0.0f, towards};
		const HdrImage image = TracedTruth(stage, 64, 2);
		image.Save(
			"plants-leaf-" + std::to_string(int(translucency * 10)) + (towards < 0 ? "-front" : "-behind")
		);
		return std::pair(image.At(52, 40), image.At(108, 40));
	};
	const auto [front, frontBark] = seen(0.5f, -1.0f);
	const auto [behind, behindBark] = seen(0.5f, 1.0f);
	const auto [closed, closedBark] = seen(0.0f, 1.0f);
	INFO("front " << front.r << " " << front.g << " " << front.b << ", behind " << behind.r);
	// Paint on both, the plant's tint on what is leaf.
	CHECK(front.r > 0.5f);
	CHECK(front.g < 0.35f * front.r);
	CHECK(frontBark.g > 0.95f * frontBark.r);
	CHECK(frontBark.b < 0.65f * frontBark.r);
	// 0.8 of the translucency comes out behind, of leaves alone.
	CHECK(behind.r > 0.36f * front.r);
	CHECK(behind.r < 0.44f * front.r);
	CHECK(behindBark.r < 0.01f);
	CHECK(closed.r < 0.01f);
	CHECK(closedBark.r < 0.01f);

	// A leaf of an image with holes is not there where they are.
	assets::TextureData holes;
	holes.Width = 2;
	holes.Height = 1;
	holes.Format = assets::TextureFormat::RGBA8;
	holes.Pixels.assign(8, std::byte{255});
	holes.Pixels[7] = std::byte{0};
	REQUIRE(stage.Fixture.Render.AddTexture(core::Name("ray-plants.holes"), holes));
	assets::MeshData cut = Square(1.0f, {1.0f, 1.0f, 1.0f});
	assets::Submesh &run = cut.Submeshes.emplace_back();
	run.IndexCount = uint32_t(cut.Indices.size());
	run.Texture = "ray-plants.holes";
	const core::Name card("ray-plants.card");
	REQUIRE(stage.Fixture.Render.AddMesh(card, cut));
	Wood cards(card);
	cards.Plant({scene::MakeFoliageInstance(core::CFrame(core::Vector3(0, 0, 0)))});
	cards.Show(stage);
	stage.View.Lighting.Direction = {0.0f, 0.0f, -1.0f};
	const HdrImage image = TracedTruth(stage, 64, 2);
	image.Save("plants-card");
	CHECK(image.At(68, 40).r > 0.5f);
	CHECK(image.At(92, 40).r < 0.05f);
}

TEST_CASE("a wood past the reference's room is haze from there on", "[render][gpu][raytrace][foliage][.]") {
	Stage stage(160, 90);
	Daylight(stage);
	stage.View.Camera.FarPlane = 4000.0f;
	const core::Name mesh("ray-plants.weed");
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, Square(1.0f, {0.3f, 0.6f, 0.2f})));
	Wood wood(mesh);
	// Rows of 64 m across the view, each a full batch, further than a scene has room for.
	constexpr size_t ROWS = 16, EACH = scene::MAX_FOLIAGE_BATCH_INSTANCES;
	std::vector<scene::FoliageInstance> plants;
	plants.reserve(ROWS * EACH);
	for (size_t row = 0; row < ROWS; ++row)
		for (size_t plant = 0; plant < EACH; ++plant) {
			const float x = float(plant % 128) * 0.49f + 0.5f, z = float(plant / 128) * 0.49f + 0.5f;
			plants.push_back(
				scene::MakeFoliageInstance(core::CFrame(core::Vector3(x, 0.0f, z - 64.0f * float(row + 1))))
			);
		}
	wood.Plant(std::move(plants));
	wood.Show(stage);
	REQUIRE(wood.Views.front().Batches.size() == ROWS);
	const auto look = [&](float z, const char *shot) {
		stage.View.CameraFrame = core::CFrame::Angles(0.0f, z < -500.0f ? 3.1415927f : 0.0f, 0.0f);
		stage.View.CameraFrame.Position = {32.0f, 1.2f, z};
		TracedTruth(stage, 16, 2).Save(shot);
		return SceneFor(stage, RayUse::Reference);
	};
	// The room is for three quarters of the instances a scene has.
	constexpr size_t ROOM = MAXIMUM_SCENE_INSTANCES / 4 * 3 / EACH;
	const auto rests = [&](const RayScene &scene, float z) {
		CHECK(scene.PlantsGrown == ROOM * EACH);
		CHECK(scene.PlantsRefused == (ROWS - ROOM) * EACH);
		CHECK(scene.Geometry.InstanceCount() < ROOM * EACH + 32);
		// Whether a ray down the middle of a row meets a plant or a box.
		const auto nearest = [&](size_t row) {
			const float middle = -64.0f * (float(row) + 0.5f);
			const GeometryHit leaf = scene.Geometry.Closest(
				{{32.0f, 0.5f, middle + 40.0f}, {0.0f, 0.0f, -1.0f}}, ray_mask::CAMERA
			);
			return leaf.Found && leaf.Distance < 10.0f;
		};
		INFO("from " << z);
		CHECK(nearest(z > -500.0f ? 0 : ROWS - 1));
		CHECK_FALSE(nearest(z > -500.0f ? ROWS - 1 : 0));
	};
	const RayScene *scene = look(1.0f, "plants-room-front");
	REQUIRE(scene != nullptr);
	rests(*scene, 1.0f);
	// From the other end the others are the near ones.
	scene = look(-1025.0f, "plants-room-back");
	REQUIRE(scene != nullptr);
	rests(*scene, -1025.0f);
}
