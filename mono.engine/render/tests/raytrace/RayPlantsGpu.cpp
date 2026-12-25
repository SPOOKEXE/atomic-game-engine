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
	Stage stage(120, 80);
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

// Leaves with holes, of plants and of a part, on ground eight kilometres from the world's
// origin, where a place in a float steps by half a millimetre, and the same at the origin.
TEST_CASE(
	"leaves with holes far from the world's origin take the light they take at it",
	"[render][gpu][raytrace][foliage][.]"
) {
	// Smaller, the edges of the holes are most of what is left to compare.
	Stage stage(160, 100);
	Daylight(stage);
	stage.View.Camera.FarPlane = 500.0f;
	stage.View.Camera.FieldOfViewRadians = 0.9f;
	assets::TextureData holes;
	holes.Width = holes.Height = 8;
	holes.Format = assets::TextureFormat::RGBA8;
	for (uint32_t texel = 0; texel < 64; ++texel) {
		const bool hole = (texel % 8 / 2 + texel / 16) % 2 == 0;
		for (const uint8_t value : {255, 255, 255, hole ? 0 : 255})
			holes.Pixels.push_back(std::byte{value});
	}
	const core::Name cut("ray-plants.holes"), mesh("ray-plants.cut-bush");
	REQUIRE(stage.Fixture.Render.AddTexture(cut, holes));
	// Three sheets through one another, each with a face to either side.
	FoliageShape bush;
	for (int face = 0; face < 6; ++face) {
		const float turn = float(face) * 1.0471976f;
		const core::Vector3 out{0.5f * std::cos(turn), 0.0f, 0.5f * std::sin(turn)}, up{0.0f, 1.0f, 0.0f};
		const core::Vector3 off = out.Cross(up) * 0.01f;
		bush.Quad({off - out, off + out, off + out + up, off - out + up}, {0.2f, 0.5f, 0.1f}, true);
	}
	constexpr float CORNERS[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
	for (size_t vertex = 0; vertex < bush.Mesh.Vertices.size(); ++vertex) {
		// The back of a sheet has its holes where the front has them.
		const float across = CORNERS[vertex % 4][0];
		bush.Mesh.Vertices[vertex].TexCoord[0] = vertex < 12 ? across : 1.0f - across;
		bush.Mesh.Vertices[vertex].TexCoord[1] = CORNERS[vertex % 4][1];
	}
	assets::Submesh &run = bush.Mesh.Submeshes.emplace_back();
	run.IndexCount = uint32_t(bush.Mesh.Indices.size());
	run.Texture = cut.Text();
	bush.Mesh.ComputeBounds();
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, bush.Mesh));

	Wood wood(mesh);
	wood.Look().AlphaCutoff = 0.5f;
	wood.Look().WindStrength = wood.Look().WindFlutter = 0.0f;
	std::vector<scene::FoliageInstance> plants;
	for (int plant = 0; plant < 5; ++plant) {
		core::CFrame frame = core::CFrame::Angles(0.0f, float(plant) * 0.9f, 0.0f);
		frame.Position = {float(plant) * 1.1f - 1.4f, 0.0f, plant % 2 == 0 ? -5.0f : -6.2f};
		plants.push_back(scene::MakeFoliageInstance(frame, 1.4f));
	}
	wood.Plant(plants);
	stage.Add({0, 0, -10}, UPWARDS, {60, 60}, {0.6f, 0.6f, 0.6f});
	scene::DrawInstance &board = stage.Add(
		{-2.6f, 1.0f, -5.5f}, glm::angleAxis(0.5f, glm::vec3(0, 1, 0)), {1.6f, 2.0f}, {0.7f, 0.2f, 0.1f}
	);
	board.Texture = cut;
	board.Alpha = scene::AlphaMode::Transparency;
	board.AlphaCutoff = 0.5f;
	const std::vector<scene::DrawInstance> rows = stage.Rows;

	struct Seen {
		HdrImage Truth;
		std::vector<HdrImage> Traced;
	};
	const std::array presets{"Ray Traced Performance", "Ray Traced Quality", "Path Traced"};
	const auto look = [&](const core::Vector3 &origin, const std::string &name) {
		for (size_t row = 0; row < rows.size(); ++row)
			stage.Rows[row].Frame.Position = rows[row].Frame.Position + origin;
		stage.View.CameraFrame = core::CFrame::Angles(-0.2f, 0.0f, 0.0f);
		stage.View.CameraFrame.Position = core::Vector3{0.0f, 2.0f, 0.0f} + origin;
		wood.Store.Set(wood.Field, scene::Transform{core::CFrame(origin)});
		wood.Show(stage);
		Seen seen{TracedTruth(stage, 64, 4), {}};
		seen.Truth.Save("far-leaves-reference-" + name);
		for (const char *preset : presets) {
			++stage.View.Slot;
			stage.Use(Preset(preset));
			for (int frame = 0; frame < 48; ++frame)
				stage.Draw();
			seen.Traced.push_back(stage.Capture("image-export"));
			seen.Traced.back().Save("far-leaves-" + std::string(preset) + "-" + name);
		}
		return seen;
	};
	const Seen near = look({}, "near"), far = look({5800.0f, 0.0f, -5600.0f}, "far");
	// What is leaf: green, or red on the board.
	const auto leaf = [&](uint32_t x, uint32_t y) {
		const glm::vec3 light = near.Truth.At(x, y);
		return light.g > 1.6f * light.b || light.r > 1.6f * light.b;
	};
	const auto ground = [&](uint32_t x, uint32_t y) { return y > 55 && !leaf(x, y); };
	CHECK(DisplayError(far.Truth, near.Truth, leaf) < 0.02f);
	for (size_t index = 0; index < presets.size(); ++index) {
		INFO(presets[index]);
		// The edges of shadows alone are off, by a pixel.
		CHECK(DisplayError(far.Traced[index], near.Traced[index]) < 0.025f);
		// Without the holes, or with leaves in their own shade, 0.15 and more.
		CHECK(DisplayError(near.Traced[index], near.Truth, leaf) < 0.09f);
		CHECK(DisplayError(far.Traced[index], far.Truth, leaf) < 0.09f);
		CHECK(DisplayError(near.Traced[index], near.Truth, ground) < 0.08f);
		CHECK(DisplayError(far.Traced[index], far.Truth, ground) < 0.08f);
	}
}

// Rays meet boxes of haze where plants stand, which hold no leaf anybody could know. What
// has to be right is how light it is where a wood is and what is seen past it.
TEST_CASE("a wood is as light to rays as it stands", "[render][gpu][raytrace][foliage][.]") {
	constexpr uint32_t WIDTH = 160, HEIGHT = 90;
	Stage stage(WIDTH, HEIGHT);
	Daylight(stage);
	stage.View.Lighting.Direction = {0.35f, -0.62f, -0.7f};
	stage.View.Camera.FarPlane = 2000.0f;
	stage.View.Camera.FieldOfViewRadians = 1.1f;
	stage.Add({0, 0, 0}, UPWARDS, {2000, 2000}, {0.3f, 0.32f, 0.2f});
	const core::Name mesh("ray-plants.tree");
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, FoliageTreeShape(60).Mesh));
	Wood wood(mesh);
	wood.Look().Translucency = 0.5f;
	FoliageChance chance{5};
	// Tiles of twelve metres, a tree every three.
	for (int tile = 0; tile < 8 * 6; ++tile) {
		std::vector<scene::FoliageInstance> trees;
		for (int tree = 0; tree < 16; ++tree) {
			core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
			frame.Position = {
				float(tile % 8 * 4 + tree % 4 - 16) * 3.0f + chance(-1, 1),
				0.0f,
				6.5f + float(tile / 8 * 4 + tree / 4) * 3.0f + chance(-1, 1)
			};
			trees.push_back(scene::MakeFoliageInstance(frame, chance(0.8f, 1.6f)));
		}
		wood.Plant(std::move(trees));
	}
	wood.Show(stage);

	const auto shade = [](const HdrImage &of, uint32_t from, uint32_t to) {
		double sum = 0.0;
		for (uint32_t y = from; y < to; ++y)
			for (uint32_t x = 0; x < of.Width; ++x)
				sum += glm::dot(of.At(x, y), glm::vec3(1.0f / 3.0f));
		return float(sum / ((to - from) * of.Width));
	};
	const auto look = [&](const std::string &name) {
		stage.View.Slot = 2;
		// A path between leaves is dear, and under the trees only a mean is asked for.
		const HdrImage truth = TracedTruth(stage, name == "mirror" ? 16 : 8, 5);
		truth.Save("plants-" + name + "-reference");
		stage.View.Slot = stage.View.Slot + (name == "mirror" ? 1 : 2);
		stage.Use(Preset("Ray Traced Quality"));
		for (int frame = 0; frame < 32; ++frame)
			stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save("plants-" + name + "-haze");
		return std::pair(truth, image);
	};

	// Under the trees, where the sky and the sun come to a leaf past the rest of its own
	// crown. Haze is about four times as light as the wood there, and six without that.
	stage.View.CameraFrame = core::CFrame::Angles(0.0f, 3.14159265f, 0.0f);
	stage.View.CameraFrame.Position = {0.0f, 1.7f, 30.0f};
	{
		const auto [truth, image] = look("inside");
		const float real = shade(truth, 0, HEIGHT / 2), hazed = shade(image, 0, HEIGHT / 2);
		INFO("under the trees " << real << ", by haze " << hazed);
		CHECK(hazed < 5.3f * real);
	}
	// A path in there reads the most nodes, and `Ray Traced Performance` ends it early. The
	// wood stays as light as with whole paths.
	{
		const auto lit = [&](const std::string &steps) {
			++stage.View.Slot;
			stage.Use(
				Preset("Ray Traced Performance", "set \"bounce-steps\" \"" + steps + "\" \"ray-trace\"\n")
			);
			for (int frame = 0; frame < 48; ++frame)
				stage.Draw();
			return shade(stage.Capture("image-export"), 0, HEIGHT);
		};
		const float whole = lit("0"), ended = lit("384");
		INFO("whole paths " << whole << ", ended ones " << ended);
		CHECK(std::abs(ended - whole) < 0.05f * whole);
	}

	// And from outside, in a mirror as large as the view.
	stage.View.CameraFrame = core::CFrame::Angles(0.0f, 0.0f, 0.0f);
	stage.View.CameraFrame.Position = {0.0f, 1.7f, 3.5f};
	scene::DrawInstance &mirror = stage.Add({0, 2, 0}, glm::quat(1, 0, 0, 0), {8, 4}, {0.95f, 0.95f, 0.95f});
	mirror.RoughnessMap = core::Name("stage.black");
	mirror.MetalnessMap = core::Name("stage.white");
	mirror.SpecularFactor = 1.0f;
	const auto [truth, image] = look("mirror");
	const auto rows = [](uint32_t from, uint32_t to) {
		return [=](uint32_t, uint32_t y) { return y >= from && y < to; };
	};
	const float apart = DisplayError(image, truth, rows(0, HEIGHT * 3 / 4));
	// Between the crowns and the ground a wood is dark, and no way through to the sky.
	float slit = 0.0f, dark = 0.0f;
	for (uint32_t y = HEIGHT * 2 / 5; y < HEIGHT * 3 / 5; ++y) {
		slit = std::max(slit, shade(image, y, y + 1));
		dark = std::max(dark, shade(truth, y, y + 1));
	}
	const float sky = shade(truth, 0, HEIGHT / 10), seen = shade(image, 0, HEIGHT / 10);
	INFO(
		"mirrored: apart " << apart << ", lightest row " << slit << " for " << dark << ", sky " << seen
						   << " for " << sky
	);
	CHECK(apart < 0.165f);
	CHECK(slit < 2.0f * dark + 0.02f);
	CHECK(seen > 0.5f * sky);
}

// A verge of twenty kinds costs a ray no more than one of a single kind, and looks no other.
TEST_CASE("twenty kinds of weed are one haze to rays", "[render][gpu][raytrace][foliage][.]") {
	constexpr uint32_t WIDTH = 320, HEIGHT = 180;
	constexpr int KINDS = 20, EACH = 200;
	Stage stage(WIDTH, HEIGHT);
	Daylight(stage);
	stage.View.Camera.FieldOfViewRadians = 1.1f;
	stage.View.CameraFrame.Position = {32.0f, 1.7f, 70.0f};
	stage.Add({32, 0, 32}, UPWARDS, {200, 200}, {0.3f, 0.3f, 0.3f});
	// A mirror across the back shows the weeds as rays have them.
	scene::DrawInstance &mirror =
		stage.Add({32, 4, -1}, glm::quat(1, 0, 0, 0), {80, 8}, {0.95f, 0.95f, 0.95f});
	mirror.RoughnessMap = core::Name("stage.black");
	mirror.MetalnessMap = core::Name("stage.white");
	mirror.SpecularFactor = 1.0f;
	for (int kind = 0; kind < KINDS; ++kind)
		REQUIRE(stage.Fixture.Render.AddMesh(
			core::Name("ray-plants.kind" + std::to_string(kind)), Square(1.0f, {0.3f, 0.6f, 0.2f})
		));
	const auto draw = [&](int kinds, size_t slot, const char *shot) {
		Wood wood(core::Name("ray-plants.kind0"));
		FoliageChance chance{9};
		for (int kind = 0; kind < KINDS; ++kind) {
			const core::Name name("Kind" + std::to_string(kind % kinds));
			if (kind < kinds) {
				const ecs::Entity species =
					wood.Store.CreateInstance(scene::FoliageSpeciesClass(), name.Text());
				REQUIRE(wood.Store.SetParent(species, wood.Field));
				scene::FoliageSpecies look = wood.Look();
				look.Meshes[0] = core::Name("ray-plants.kind" + std::to_string(kind));
				wood.Store.Set(species, look);
			}
			std::vector<scene::FoliageInstance> plants;
			for (int plant = 0; plant < EACH; ++plant) {
				core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
				frame.Position = {chance(1.0f, 63.0f), 0.0f, chance(1.0f, 63.0f)};
				plants.push_back(scene::MakeFoliageInstance(frame, chance(0.6f, 0.9f)));
			}
			REQUIRE(scene::AddFoliage(wood.Store, wood.Field, name, std::move(plants)));
		}
		wood.Show(stage);
		stage.View.Slot = slot;
		stage.Use(Preset("Ray Traced Performance"));
		for (int frame = 0; frame < 60; ++frame)
			stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save(shot);
		const RayScene *const scene = SceneFor(stage, RayUse::Light);
		REQUIRE(scene != nullptr);
		return std::pair(image, scene->Geometry.InstanceCount());
	};
	const auto [one, few] = draw(1, 2, "plants-one-kind");
	const auto [many, boxes] = draw(KINDS, 3, "plants-twenty-kinds");
	INFO(boxes << " things for twenty kinds, " << few << " for one");
	CHECK(boxes <= few);
	const float apart = DisplayError(many, one);
	INFO("apart " << apart);
	CHECK(apart < 0.02f);
}
