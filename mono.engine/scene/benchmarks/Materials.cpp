// What giving parts their look costs a frame: 50,000 parts sharing 33 Materials.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Bench.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.bench.materials")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::testing::Consume;

namespace materials_bench {
	constexpr size_t PARTS = 50'000;

	// `shared` points every part at one of 33 Materials; otherwise each has a
	// child naming one of 33 assets.
	struct World {
		engine::ecs::Store Store{"bench.materials"};
		std::vector<Entity> Parts;
		std::vector<Entity> Materials;

		explicit World(bool shared) {
			engine::scene::RegisterSceneClasses();
			const auto klass = Classes::Find(Name("MeshPart"));
			for (size_t index = 0; index < 33; index++) {
				const std::string name = "bench/" + std::to_string(index);
				engine::scene::RecordMaterial(Store, Name(name + ".amat"), {.Colour = Name(name)});
				if (shared) Materials.push_back(Dress(index));
			}
			for (size_t index = 0; index < PARTS; index++) {
				const Entity part = Store.CreateInstance(klass, "Part");
				if (shared)
					Store.Set(part, engine::scene::MaterialBinding{Materials[index % 33]});
				else
					Store.SetParent(Dress(index % 33), part);
				Parts.push_back(part);
			}
			engine::scene::SyncMaterials(Store);
		}

		Entity Dress(size_t asset) {
			const Entity material = Store.CreateInstance(engine::scene::MaterialClass(), "Material");
			Store.GetMutable<engine::scene::MaterialRef>(material)->Asset =
				Name("bench/" + std::to_string(asset) + ".amat");
			return material;
		}
	};

	World &Shared() {
		static World world(true);
		return world;
	}

	World &Own() {
		static World world(false);
		return world;
	}
}

using namespace materials_bench;

BENCH("50k parts sharing 33 Materials, a still frame", 1024) {
	for (int call = 0; call < 1024; ++call) {
		Consume(engine::scene::SyncMaterials(Shared().Store));
	}
}

BENCH("50k parts sharing 33 Materials, resolved on demand", 4) {
	for (int call = 0; call < 4; ++call) {
		Consume(engine::scene::ResolveMaterials(Shared().Store));
	}
}

BENCH("50k parts sharing 33 Materials, one factor write", 4) {
	for (int call = 0; call < 4; ++call) {
		static float thickness = 0.0f;
		World &world = Shared();
		thickness = thickness == 1.0f ? 2.0f : 1.0f;
		world.Store.GetMutable<engine::scene::MaterialRef>(world.Materials[7])->Thickness = thickness;
		Consume(engine::scene::SyncMaterials(world.Store));
	}
}

BENCH("50k parts sharing 33 Materials, one part pointed elsewhere", 4) {
	for (int call = 0; call < 4; ++call) {
		static size_t next = 0;
		World &world = Shared();
		world.Store.Set(world.Parts[100], engine::scene::MaterialBinding{world.Materials[++next % 33]});
		Consume(engine::scene::SyncMaterials(world.Store));
	}
}

BENCH("50k parts with a Material each, a still frame", 1024) {
	for (int call = 0; call < 1024; ++call) {
		Consume(engine::scene::SyncMaterials(Own().Store));
	}
}

BENCH("50k parts with a Material each, resolved on demand", 4) {
	for (int call = 0; call < 4; ++call) {
		Consume(engine::scene::ResolveMaterials(Own().Store));
	}
}
