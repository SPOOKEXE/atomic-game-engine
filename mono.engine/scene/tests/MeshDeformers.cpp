// What presses a SkinContact: the DeformColliders of its ColliderGroup in its
// own model, each as the contactor shape the stage tests, in its parent's
// frame times Offset.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.meshdeformers")

using namespace engine;
using Catch::Approx;
using core::Vector3;

TEST_CASE(
	"A SkinContact meets the DeformColliders of its group in its own model only", "[meshdeform][contact]"
) {
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	ecs::Store store{"contactors"};
	const auto create = [&](const char *name, ecs::Entity parent) {
		const ecs::Entity entity = store.CreateInstance(ecs::Classes::Find(core::Name(name)));
		store.SetParent(entity, parent);
		return entity;
	};
	// Two models under a root, as under Workspace; the skin is a part of the first.
	const ecs::Entity root = store.CreateInstance(ecs::Classes::Find(core::Name("Folder")));
	const ecs::Entity model = create("Model", root);
	const ecs::Entity other = create("Model", root);
	const ecs::Entity skin = create("Part", model);
	const ecs::Entity contact = create("SkinContact", skin);
	store.GetMutable<scene::SkinContact>(contact)->CollideWithParts = false;
	store.GetMutable<scene::DeformColliderGroup>(contact)->Group = core::Name("Hands");

	const ecs::Entity holder = create("Part", model);
	store.GetMutable<scene::Transform>(holder)->Frame = core::CFrame(Vector3(0, 2, 0));
	const auto collider = [&](ecs::Entity parent, scene::DeformColliderShape shape, const char *group) {
		const ecs::Entity entity = store.CreateInstance(scene::DeformColliderClass());
		auto *row = store.GetMutable<scene::DeformCollider>(entity);
		row->Shape = shape;
		row->Group = core::Name(group);
		row->Radius = 0.25f;
		row->Length = 1.0f;
		row->Size = Vector3(1, 2, 3);
		row->Offset = core::CFrame(Vector3(1, 0, 0));
		store.SetParent(entity, parent);
		return entity;
	};
	const ecs::Entity capsule = collider(holder, scene::DeformColliderShape::Capsule, "Hands");
	const ecs::Entity box = collider(holder, scene::DeformColliderShape::Box, "Hands");
	collider(holder, scene::DeformColliderShape::Sphere, "Feet");
	collider(create("Part", other), scene::DeformColliderShape::Sphere, "Hands");
	store.GetMutable<scene::DeformCollider>(collider(holder, scene::DeformColliderShape::Plane, "Hands"))
		->Enabled = false;

	std::vector<scene::Contactor> found;
	std::vector<scene::ContactBrickRow> bricks;
	scene::GatherContactors(store, contact, found, bricks);
	REQUIRE(found.size() == 2);
	CHECK(found[0].Source == capsule.Id);
	CHECK(found[0].Shape == scene::ContactorShape::Capsule);
	CHECK(found[0].Radius == Approx(0.25f));
	CHECK(found[0].HalfLength == Approx(0.5f));
	CHECK(found[0].Frame.Position.X == Approx(1.0f));
	CHECK(found[0].Frame.Position.Y == Approx(2.0f));
	CHECK(found[1].Source == box.Id);
	CHECK(found[1].Shape == scene::ContactorShape::Box);
	CHECK(found[1].HalfExtent.Z == Approx(1.5f));

	store.GetMutable<scene::DeformColliderGroup>(contact)->Group = core::Name();
	scene::GatherContactors(store, contact, found, bricks);
	CHECK(found.empty());
}
