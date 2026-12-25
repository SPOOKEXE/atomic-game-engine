// What a lamp behind a round crown mirrors off its leaves, wherever plants are drawn: as a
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
#include <cmath>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.lamponleaves")

using namespace engine;
using namespace engine::render;

namespace {
	// Leaves on a ball, each with the ball's own direction as its normal, as a grown crown has.
	assets::MeshData RoundCrown() {
		constexpr int LEAVES = 1500;
		constexpr float RADIUS = 1.2f, HALF = 0.07f;
		assets::MeshData mesh;
		for (int leaf = 0; leaf < LEAVES; ++leaf) {
			const float height = 1.0f - 2.0f * (float(leaf) + 0.5f) / LEAVES, turn = float(leaf) * 2.3999632f;
			const float round = std::sqrt(1.0f - height * height);
			const core::Vector3 out{round * std::cos(turn), height, round * std::sin(turn)};
			const core::Vector3 across = core::Vector3{std::sin(turn), 0.0f, -std::cos(turn)} * HALF;
			const core::Vector3 along = out.Cross(across);
			const core::Vector3 middle = out * RADIUS + core::Vector3{0.0f, 2.0f, 0.0f};
			const auto base = uint32_t(mesh.Vertices.size());
			for (const core::Vector3 &corner :
				 {middle - across - along,
				  middle + across - along,
				  middle + across + along,
				  middle - across + along}) {
				mesh.Vertices.push_back(
					{{corner.X, corner.Y, corner.Z}, {out.X, out.Y, out.Z}, {0.0f, 0.0f}}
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
