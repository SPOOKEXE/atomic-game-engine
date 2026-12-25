// LOD policy on containers: which row reaches a drawable, and what a view does
// with the hide distance it inherited.

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/lod/InheritedLod.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.scene.inherited-lod")
TEST_DEPENDS("engine.scene.part")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;

namespace {
	template <class T> bool Write(Store &store, Entity instance, const char *property, const T &value) {
		return store.SetProperty(instance, Name(property), &value, sizeof(T));
	}

	template <class T> T Read(const Store &store, Entity instance, const char *property) {
		T value{};
		REQUIRE(store.GetProperty(instance, Name(property), &value, sizeof(T)));
		return value;
	}

	Entity Make(Store &store, const char *className, const char *name, Entity parent) {
		const Entity instance = store.CreateInstance(Classes::Find(Name(className)), name);
		REQUIRE(instance != NULL_ENTITY);
		if (parent != NULL_ENTITY) REQUIRE(store.SetParent(instance, parent));
		return instance;
	}

	DrawInstance RowAt(float x, float hideDistance) {
		DrawInstance row;
		row.Frame.Position = Vector3{x, 0.0f, 0.0f};
		row.LodHideDistance = hideDistance;
		return row;
	}
}

TEST_CASE("a container's LOD rows reach descendants until a nearer row overrides", "[scene][lod]") {
	Store store("inherited_lod");
	RegisterSceneClasses();
	const Entity model = Make(store, "Model", "Statues", NULL_ENTITY);
	const Entity folder = Make(store, "Folder", "Row", model);
	const Entity far = Make(store, "MeshPart", "Far", folder);
	const Entity near = Make(store, "MeshPart", "Near", folder);

	REQUIRE(Write(store, model, "AutoLodEnabled", true));
	REQUIRE(Write(store, model, "AutoLod1Ratio", 0.4f));
	REQUIRE(Write(store, model, "Lod1Distance", 10.0f));
	REQUIRE(Write(store, folder, "LODHideDistance", 300.0f));
	REQUIRE(Write(store, model, "AutoLodImpostorDistance", 900.0f));
	// The holder's own artifact names describe its mesh and must not leak down.
	store.GetMutable<LODAuto>(model)->Meshes[0] = Name("model-only.auto-lod");

	const InheritedLod inherited = ResolveInheritedLod(store, far);
	REQUIRE(inherited.Automatic);
	CHECK(inherited.Automatic->Ratios[0] == 0.4f);
	CHECK_FALSE(inherited.Automatic->Meshes[0].IsValid());
	REQUIRE(inherited.Settings == store.Get<LODSettings>(model));
	REQUIRE(inherited.Hider == store.Get<LODHider>(folder));
	REQUIRE(inherited.Impostor == store.Get<LODImpostor>(model));

	REQUIRE(Write(store, near, "AutoLod1Ratio", 0.2f));
	REQUIRE(Write(store, near, "LODHideDistance", 50.0f));
	const InheritedLod own = ResolveInheritedLod(store, near);
	REQUIRE(own.Automatic);
	CHECK(own.Automatic->Ratios[0] == 0.2f);
	CHECK(own.Hider == store.Get<LODHider>(near));
	REQUIRE(Write(store, near, "AutoLodImpostorDistance", -3.0f));
	CHECK(ResolveInheritedLod(store, near).Impostor == store.Get<LODImpostor>(near));
	CHECK(own.Settings == store.Get<LODSettings>(model));

	std::vector<std::pair<Entity, float>> visited;
	EachAutomaticLod(store, [&](Entity entity, const Visual &, const LODAuto &policy) {
		visited.emplace_back(entity, policy.Ratios[0]);
	});
	CHECK(visited.size() == 2);
	for (const auto &[entity, ratio] : visited) {
		CHECK(ratio == (entity == near ? 0.2f : 0.4f));
	}
}

TEST_CASE("AutoLodEnabled and LODHideDistance own their row's presence", "[scene][lod]") {
	Store store("lod_presence");
	RegisterSceneClasses();
	const Entity folder = Make(store, "Folder", "Props", NULL_ENTITY);

	for (const char *className : {"Folder", "Model", "Part", "MeshPart"}) {
		for (const auto &property : Classes::Describe(Classes::Find(Name(className))).Properties) {
			if (property.Name == Name("AutoLodEnabled") || property.Name == Name("LODHideDistance")) {
				INFO(className << "." << property.Spelling);
				CHECK(property.PropertiesTag == Name("LOD"));
			}
		}
	}

	CHECK_FALSE(Read<bool>(store, folder, "AutoLodEnabled"));
	REQUIRE(Write(store, folder, "AutoLodEnabled", true));
	REQUIRE(store.Get<LODAuto>(folder) != nullptr);
	CHECK(Read<bool>(store, folder, "AutoLodEnabled"));
	REQUIRE(Write(store, folder, "AutoLodEnabled", false));
	CHECK(store.Get<LODAuto>(folder) == nullptr);

	REQUIRE(Write(store, folder, "LODHideDistance", 80.0f));
	REQUIRE(store.Get<LODHider>(folder) != nullptr);
	CHECK(Read<float>(store, folder, "LODHideDistance") == 80.0f);
	REQUIRE(Write(store, folder, "LODHideDistance", -5.0f));
	CHECK(store.Get<LODHider>(folder) == nullptr);

	CHECK(Read<float>(store, folder, "AutoLodImpostorDistance") == 0.0f);
	REQUIRE(Write(store, folder, "AutoLodImpostorDistance", 400.0f));
	CHECK(Read<float>(store, folder, "AutoLodImpostorDistance") == 400.0f);
	REQUIRE(Write(store, folder, "AutoLodImpostorDistance", -7.0f));
	CHECK(Read<float>(store, folder, "AutoLodImpostorDistance") == -1.0f);
	REQUIRE(Write(store, folder, "AutoLodImpostorDistance", 0.0f));
	CHECK(store.Get<LODImpostor>(folder) == nullptr);
}

TEST_CASE("only automatic rows and rows with a distance end in an impostor", "[scene][lod]") {
	DrawInstance row;
	CHECK_FALSE(MayEndInImpostor(row));
	row.LodStrategyMode = LodStrategy::Decimated;
	CHECK(MayEndInImpostor(row));
	LODImpostor distance{-1.0f};
	ApplyDrawImpostor(row, &distance);
	CHECK_FALSE(MayEndInImpostor(row));
	row.LodStrategyMode = LodStrategy::Authored;
	ApplyDrawImpostor(row, nullptr);
	CHECK_FALSE(MayEndInImpostor(row));
	distance.Distance = 250.0f;
	ApplyDrawImpostor(row, &distance);
	CHECK(MayEndInImpostor(row));
}

TEST_CASE("HideByDistance drops rows past their distance from the view eye", "[scene][lod]") {
	const std::vector<DrawInstance> rows{
		RowAt(5.0f, 0.0f),
		RowAt(400.0f, 300.0f),
		RowAt(40.0f, 300.0f),
		RowAt(300.0f, 300.0f),
	};
	REQUIRE(AnyLodHider(rows));
	CHECK_FALSE(AnyLodHider(std::span(rows).first(1)));

	const std::vector<uint32_t> marked{1, 2};
	std::vector<DrawInstance> out;
	std::vector<uint32_t> retained;
	HideByDistance(rows, Vector3{}, out, marked, &retained);
	// The edge hides, as the LOD distance floors switch at their edge.
	REQUIRE(out.size() == 2);
	CHECK(out[0].Frame.Position.X == 5.0f);
	CHECK(out[1].Frame.Position.X == 40.0f);
	CHECK(retained == std::vector<uint32_t>{1});

	// Moving the eye is what moves the decision; the rows do not change.
	HideByDistance(rows, Vector3{400.0f, 0.0f, 0.0f}, out);
	REQUIRE(out.size() == 3);
	CHECK(out[1].Frame.Position.X == 400.0f);
}
