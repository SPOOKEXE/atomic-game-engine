#include "../StageFixture.hpp"
#include "../raytrace/Truth.hpp"
#include "FoliageShapes.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.foliageownworld");

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	const core::Name MESH("editable-mesh://901"), PICTURE("editable-image://902");

	// A block a metre across that wears `picture`.
	assets::MeshData Leaf(const core::Name &picture) {
		FoliageShape shape;
		shape.Box({-0.5f, 0.0f, -0.5f}, {0.5f, 1.0f, 0.5f}, {1.0f, 1.0f, 1.0f});
		assets::MeshData mesh = shape.Mesh;
		assets::Submesh whole;
		whole.IndexCount = uint32_t(mesh.Indices.size());
		whole.Texture = std::string(picture.Text());
		mesh.Submeshes.push_back(whole);
		mesh.ComputeBounds();
		return mesh;
	}

	// Studio shows a player the parts of the world the server has and the plants of the
	// player's own. A script's meshes and pictures are named by entity, so two worlds can
	// each have one of the same name.
	struct OwnPlants {
		Stage Scene{160, 100};
		ecs::Store Store{"foliage-own-world"};
		std::vector<FoliageFieldView> Fields;

		OwnPlants() {
			// Red to Ada, blue to Grace, and Sam has only what the server made, which is green.
			Make(core::Name("world:ada"), {255, 0, 0});
			Make(core::Name("world:grace"), {0, 0, 255});
			Make(Scene.View.WorldName, {0, 255, 0});
			scene::RegisterSceneClasses();
			const ecs::Entity field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(field, scene::Transform{});
			const ecs::Entity species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Leaf");
			REQUIRE(Store.SetParent(species, field));
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(species);
			look.Meshes[0] = MESH;
			look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
			look.ImpostorDistance = -1.0f;
			std::vector<scene::FoliageInstance> plants{
				scene::MakeFoliageInstance(core::CFrame({0.0f, 0.0f, -3.0f}, glm::quat(1, 0, 0, 0)), 2.0f)
			};
			REQUIRE(scene::AddFoliage(Store, field, core::Name("Leaf"), std::move(plants)));
			CollectFoliage(Store, Fields);
			Scene.View.Foliage = Fields;
			Scene.View.Lighting.Ambient = Scene.View.Lighting.OutdoorAmbient = {0.8f, 0.8f, 0.8f};
			Scene.View.CameraFrame.Position = {0.0f, 1.0f, 1.0f};
		}

		void Make(const core::Name &world, const std::array<int, 3> &colour) {
			assets::TextureData texel;
			texel.Width = texel.Height = 1;
			texel.Format = assets::TextureFormat::RGBA8;
			for (const int channel : colour)
				texel.Pixels.push_back(std::byte(channel));
			texel.Pixels.push_back(std::byte{255});
			REQUIRE(Scene.Fixture.Render.AddTexture(PICTURE, texel, world));
			REQUIRE(Scene.Fixture.Render.AddMesh(MESH, Leaf(PICTURE), world));
		}

		// Which channel the plant shows to a player, where it stands before the eye.
		template <typename Take> int ColourTo(uint64_t world, const char *name, Take take) {
			Scene.View.ParticleWorld = world;
			Scene.View.ParticleWorldName = world != 0 ? core::Name(name) : core::Name();
			const HdrImage image = take(Scene);
			const glm::vec3 seen = image.At(80, 50);
			INFO(name << " sees " << seen.r << " " << seen.g << " " << seen.b);
			int most = 0;
			for (int channel = 1; channel < 3; ++channel)
				if (seen[channel] > seen[most]) most = channel;
			CHECK(seen[most] > 0.1f);
			CHECK(seen[most] > 4.0f * seen[(most + 1) % 3]);
			return most;
		}

		template <typename Take> void Check(Take take) {
			CHECK(ColourTo(801, "world:ada", take) == 0);
			CHECK(ColourTo(802, "world:grace", take) == 2);
			CHECK(ColourTo(803, "world:sam", take) == 1);
			CHECK(ColourTo(0, "the server", take) == 1);
			// And back, as the panels of two players take turns.
			CHECK(ColourTo(801, "world:ada", take) == 0);
		}
	};
}

TEST_CASE("plants wear what the world they are from has made", "[render][foliage][gpu]") {
	OwnPlants plants;
	plants.Scene.Use(Raster());
	plants.Check([](Stage &stage) {
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		return stage.Capture("image-export");
	});
}

TEST_CASE("rays meet the plants the world they are from has made", "[render][foliage][gpu][raytrace][.]") {
	OwnPlants plants;
	plants.Check([](Stage &stage) { return TracedTruth(stage, 16, 2); });
}
