// What a lamp or a low sun behind leaves mirrors off them, wherever plants are drawn: as a
// mesh, as an impostor and in a mirror. `LampSize.cpp` holds how much that is, without a card.

#include "../PictureScenes.hpp"
#include "../StageFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.lamponleaves")

using namespace engine;
using namespace engine::render;

namespace {
	// Leaves on a ball, each with the ball's own direction as its normal, as a grown crown has.
	// Normals that `lean` point up to that far beside it, so many in one pixel do not agree.
	assets::MeshData RoundCrown(int leaves = 1500, float half = 0.07f, float lean = 0.0f) {
		constexpr float RADIUS = 1.2f;
		assets::MeshData mesh;
		for (int leaf = 0; leaf < leaves; ++leaf) {
			const float height = 1.0f - 2.0f * (float(leaf) + 0.5f) / float(leaves),
						turn = float(leaf) * 2.3999632f;
			const float round = std::sqrt(1.0f - height * height);
			const core::Vector3 out{round * std::cos(turn), height, round * std::sin(turn)};
			const core::Vector3 across = core::Vector3{std::sin(turn), 0.0f, -std::cos(turn)} * half;
			const core::Vector3 along = out.Cross(across);
			const core::Vector3 middle = out * RADIUS + core::Vector3{0.0f, 2.0f, 0.0f};
			const core::Vector3 beside =
				(across * std::cos(turn * 7.0f) + along * std::sin(turn * 7.0f)) * (lean / half);
			const core::Vector3 normal = (out + beside).Unit();
			const auto base = uint32_t(mesh.Vertices.size());
			for (const core::Vector3 &corner :
				 {middle - across - along,
				  middle + across - along,
				  middle + across + along,
				  middle - across + along}) {
				mesh.Vertices.push_back(
					{{corner.X, corner.Y, corner.Z}, {normal.X, normal.Y, normal.Z}, {0.0f, 0.0f}}
				);
				mesh.Attributes[0].push_back({1.0f, 1.0f, 1.0f, 1.0f});
				mesh.Attributes[1].push_back({0.0f, 0.0f, 0.0f, 1.0f});
			}
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
				mesh.Indices.push_back(base + index);
		}
		mesh.ComputeBounds();
		return mesh;
	}
}

// The leaves are black, so all the light there is comes off their shine. A crown that lets no
// light through is no leaf to the shaders and has the glare of one smooth ball.
TEST_CASE("a lamp behind leaves does not frost them", "[render][foliage][impostor][lamp][gpu]") {
	test::Stage stage(256, 192);
	stage.Use(test::Raster());
	const core::Name crown("lamp-on-leaves.crown");
	REQUIRE(stage.Fixture.Render.AddMesh(crown, RoundCrown()));
	scene::RegisterSceneClasses();
	ecs::Store store("lamp-on-leaves");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Crown");
	store.SetParent(species, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = crown;
		look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
		look.Roughness = 0.68f;
	}
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 6.0f}, {0.0f, 2.0f, 0.0f});
	stage.View.Camera.FieldOfViewRadians = 0.7f;
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Range = 40.0f;
	lamp.Colour = {60.0f, 60.0f, 60.0f};
	auto &state = *RendererAccess::State(stage.Fixture.Render);
	std::vector<FoliageFieldView> fields;

	// All the light in the picture of a crown at `place` that lets `through` pass.
	const auto light =
		[&](const core::Vector3 &place, float through, bool impostor, const std::string &name) {
			auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
			look.Translucency = through;
			look.ImpostorDistance = impostor ? 0.5f : -1.0f;
			REQUIRE(scene::SetFoliageBatches(store, field, {}));
			const std::vector<scene::FoliageInstance> plants{
				scene::MakeFoliageInstance(core::CFrame(place), 1.0f, core::Color3{0.0f, 0.0f, 0.0f})
			};
			REQUIRE(scene::AddFoliage(store, field, core::Name("Crown"), plants));
			CollectFoliage(store, fields);
			stage.View.Foliage = fields;
			// Until its atlas is made and drawn from. A mirror draws at least every fourth frame.
			for (int still = 0, frame = 0; still < 5; ++frame) {
				REQUIRE(frame < 600);
				stage.Draw();
				const auto &counts = state.Foliage->Counts();
				const bool done = state.Impostors->WorkSignature() == 0 &&
								  (!impostor || counts.Impostors + counts.PictureImpostors > 0);
				still = done ? still + 1 : 0;
				if (!done) SDL_Delay(1);
			}
			const test::HdrImage image = stage.Capture("image-export");
			image.Save("lamp-on-leaves-" + name + (through > 0.0f ? "-leaves" : "-solid"));
			double sum = 0.0;
			for (const glm::vec4 &pixel : image.Pixels)
				sum += pixel.g;
			return sum;
		};
	const auto check = [&](const core::Vector3 &place, bool impostor, const std::string &name) {
		const double solid = light(place, 0.0f, impostor, name), leaves = light(place, 0.5f, impostor, name);
		INFO(name << ": light of the leaves " << leaves << ", of the same crown as a solid " << solid);
		CHECK(solid > 1.0);
		CHECK(leaves < 0.4 * solid);
		// They still shine.
		CHECK(leaves > 0.005 * solid);
	};
	// Behind the crown and above it, as the eye sees it.
	lamp.Position = {0.0f, 5.0f, -4.0f};
	check({0.0f, 0.0f, 0.0f}, false, "mesh");
	check({0.0f, 0.0f, 0.0f}, true, "impostor");

	// The same behind the camera, which sees it in a mirror alone.
	const test::MirrorScene mirror(stage.View.CameraFrame, {0.0f, 2.0f, 0.0f}, 3.0f, 2.0f, 256, 170);
	stage.View.Surfaces = {&mirror.Surface, 1};
	stage.Rows.push_back(mirror.Part);
	lamp.Position = {0.0f, 5.0f, 14.0f};
	check({0.0f, 0.0f, 10.0f}, false, "mirror");
	check({0.0f, 0.0f, 10.0f}, true, "mirror-impostor");
}

// Far off, the sun's share of a pixel of many leaves goes into how much light it lets through.
// That is the sun's alone: what a lamp behind the tree adds by day is what it gives at night.
TEST_CASE(
	"a lamp behind a far tree is as bright by day as at night", "[render][foliage][impostor][lamp][gpu]"
) {
	test::Stage stage(192, 192);
	stage.Use(test::Raster());
	const core::Name crown("lamp-by-day.crown");
	REQUIRE(stage.Fixture.Render.AddMesh(crown, RoundCrown(6000, 0.035f, 1.2f)));
	scene::RegisterSceneClasses();
	ecs::Store store("lamp-by-day");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Crown");
	store.SetParent(species, field);
	auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
	look.Meshes[0] = crown;
	look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
	look.Translucency = 0.2f;
	look.ImpostorDistance = 0.5f;
	const std::vector<scene::FoliageInstance> plants{
		scene::MakeFoliageInstance(core::CFrame(core::Vector3{}), 1.0f, core::Color3{0.5f, 0.5f, 0.5f})
	};
	REQUIRE(scene::AddFoliage(store, field, core::Name("Crown"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 60.0f}, {0.0f, 2.0f, 0.0f});
	stage.View.Camera.FieldOfViewRadians = 0.06f;
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Range = 40.0f;
	lamp.Position = {0.0f, 5.0f, -4.0f};
	auto &state = *RendererAccess::State(stage.Fixture.Render);

	// The light of the picture under a sun of `sun` that shines along `way`.
	const auto light = [&](float sun, const core::Vector3 &way, float glow) {
		stage.View.Lighting.Direct = {sun, sun, sun};
		stage.View.Lighting.Direction = way.Unit();
		lamp.Colour = {glow, glow, glow};
		for (int still = 0, frame = 0; still < 3; ++frame) {
			REQUIRE(frame < 600);
			stage.Draw();
			const auto &counts = state.Foliage->Counts();
			const bool done =
				state.Impostors->WorkSignature() == 0 && counts.Impostors + counts.PictureImpostors > 0;
			still = done ? still + 1 : 0;
			if (!done) SDL_Delay(1);
		}
		double sum = 0.0;
		for (const glm::vec4 &pixel : stage.Capture("image-export").Pixels)
			sum += pixel.g;
		return sum;
	};
	const core::Vector3 toEye{0.0f, -0.7f, 0.7f}, fromEye{0.0f, -0.7f, -0.7f};
	const double night = light(0.0f, fromEye, 60.0f), sun = light(2.0f, toEye, 0.0f);
	const double day = light(2.0f, toEye, 60.0f), dusk = light(0.0f, toEye, 60.0f);
	INFO(
		"lamp alone " << night << ", with the sun's way turned " << dusk << ", sun " << sun << ", both "
					  << day
	);
	CHECK(night > 1.0);
	CHECK(sun > 1.0);
	CHECK(std::abs(dusk - night) < 0.002 * night);
	CHECK(std::abs(day - sun - night) < 0.01 * night);
}

// A low sun before the eye meets every leaf at a slant, where all things reflect white. A leaf
// shows its far side then, green with the light that comes through, and a petal its own colour.
TEST_CASE("leaves and petals before a low sun keep their colour", "[render][foliage][gpu]") {
	constexpr float LEAF = 1.0f, PETAL = 2.0f;
	test::Stage stage(192, 128);
	stage.Use(test::Raster());
	// One square metre and a bit that faces `normal`.
	const auto sheet =
		[&](const char *name, const core::Vector3 &normal, float tissue, const std::array<float, 4> &colour) {
			assets::MeshData mesh;
			const core::Vector3 across{0.6f, 0.0f, 0.0f}, along = normal.Cross(across);
			for (const core::Vector3 &corner :
				 {across * -1.0f - along, across - along, across + along, along - across}) {
				mesh.Vertices.push_back(
					{{corner.X, corner.Y + 2.0f, corner.Z}, {normal.X, normal.Y, normal.Z}, {0.0f, 0.0f}}
				);
				mesh.Attributes[0].push_back({colour[0], colour[1], colour[2], colour[3]});
				mesh.Attributes[1].push_back({0.0f, 0.0f, 0.0f, tissue});
			}
			mesh.Indices = {0, 1, 2, 0, 2, 3};
			mesh.ComputeBounds();
			REQUIRE(stage.Fixture.Render.AddMesh(core::Name(name), mesh));
		};
	sheet("low-sun.wall", {0.0f, 0.0f, 1.0f}, LEAF, {0.02f, 0.2f, 0.005f, 1.0f});
	sheet("low-sun.petal", {0.0f, 1.0f, 0.0f}, PETAL, {0.8f, 0.5f, 0.02f, 1.0f});
	scene::RegisterSceneClasses();
	ecs::Store store("low-sun");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Sheet");
	store.SetParent(species, field);
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 3.2f, 6.0f}, {0.0f, 2.0f, 0.0f});
	stage.View.Camera.FieldOfViewRadians = 0.4f;
	stage.View.Lighting.Direct = {2.0f, 2.0f, 2.0f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.0f, 0.0f, 0.0f};
	std::vector<FoliageFieldView> fields;

	struct Light {
		double Green = 0.0, Blue = 0.0;
	};
	// The light of a sheet at `frame`, which has next to no blue of its own, under a sun that
	// shines along `way`.
	const auto light =
		[&](const char *mesh, float rough, const core::CFrame &frame, const core::Vector3 &way) {
			auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
			look.Meshes[0] = core::Name(mesh);
			look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
			look.Translucency = 0.5f;
			look.Roughness = rough;
			look.ImpostorDistance = -1.0f;
			REQUIRE(scene::SetFoliageBatches(store, field, {}));
			const std::vector<scene::FoliageInstance> plants{
				scene::MakeFoliageInstance(frame, 1.0f, core::Color3{1.0f, 1.0f, 1.0f})
			};
			REQUIRE(scene::AddFoliage(store, field, core::Name("Sheet"), plants));
			CollectFoliage(store, fields);
			stage.View.Foliage = fields;
			stage.View.Lighting.Direction = way.Unit();
			// A mirror draws at least every fourth frame.
			for (int frames = 0; frames < 8; ++frames)
				stage.Draw();
			const test::HdrImage image = stage.Capture("image-export");
			image.Save(std::string(mesh) + (way.Z > 0.0f ? "-before" : "-behind"));
			Light sum;
			for (const glm::vec4 &pixel : image.Pixels)
				sum.Green += pixel.g, sum.Blue += pixel.b;
			return sum;
		};
	const auto check = [&](const core::CFrame &frame, const core::Vector3 &way, const std::string &where) {
		for (const auto &[mesh, rough] : {std::pair{"low-sun.wall", 0.65f}, {"low-sun.petal", 1.0f}}) {
			const Light seen = light(mesh, rough, frame, way);
			INFO(where << ", " << mesh << ": green " << seen.Green << ", blue " << seen.Blue);
			CHECK(seen.Green > 5.0);
			CHECK(seen.Blue < 0.15 * seen.Green);
		}
	};
	check(core::CFrame(), {0.0f, -0.17f, 0.98f}, "mesh");
	// Where the leaf faces the sun it still shines.
	const Light front = light("low-sun.wall", 0.65f, core::CFrame(), {0.0f, -0.17f, -0.98f});
	INFO("lit from the eye's side: green " << front.Green << ", blue " << front.Blue);
	CHECK(front.Blue > 0.035 * front.Green);

	// The same behind the camera, which sees it in a mirror alone.
	const test::MirrorScene mirror(stage.View.CameraFrame, {0.0f, 2.0f, 0.0f}, 3.0f, 2.0f, 192, 128);
	stage.View.Surfaces = {&mirror.Surface, 1};
	stage.Rows.push_back(mirror.Part);
	check(core::CFrame::LookAt({0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 11.0f}), {0.0f, -0.17f, -0.98f}, "mirror");
}
