// A `Compound` collider gets the hulls its mesh splits into, once, and only
// when something asks for them.
//
// How a mesh is split is `engine.collision.compoundhull`'s subject. This is the
// demand and the table: which names are split, when they are split again, and
// that a script-built mesh and a delivered one both are.

#include "../../collision/tests/fixtures/ConcaveMeshes.hpp"

#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.compoundshapes")
TEST_DEPENDS("engine.collision.compoundhull")
TEST_DEPENDS("engine.scene.editablemesh")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Collider;
using engine::scene::CollisionShapes;
using engine::scene::CollisionShapesOf;
using engine::scene::RefreshCompoundShapes;
using engine::scene::RefreshEditableMeshCollision;
using engine::scene::ShapeKind;

namespace {
	engine::collision::TriangleMesh Soup(const concave_fixture::Mesh &mesh) {
		return engine::collision::BuildTriangleMesh(mesh.Vertices, mesh.Indices);
	}

	Entity Ask(Store &store, Name geometry, ShapeKind shape = ShapeKind::Compound) {
		Collider collider;
		collider.Shape = shape;
		collider.Geometry = geometry;
		const Entity part = store.Create();
		store.Set(part, collider);
		return part;
	}

	Entity Built(Store &store, const concave_fixture::Mesh &mesh) {
		const Entity made = store.CreateInstance(engine::scene::EditableMeshClass(), "Mesh");
		for (const Vector3 &point : mesh.Vertices)
			(void)engine::scene::AddVertex(store, made, point);
		for (size_t at = 0; at + 2 < mesh.Indices.size(); at += 3)
			(void)engine::scene::AddTriangle(
				store, made, mesh.Indices[at], mesh.Indices[at + 1], mesh.Indices[at + 2]
			);
		return made;
	}
}

TEST_CASE("a delivered mesh is split when a collider asks for it", "[scene][compoundshapes]") {
	engine::scene::RegisterSceneComponents();
	Store store("compoundshapes.delivered");
	CHECK(RefreshCompoundShapes(store) == 0);

	const Name corner("compoundshapes.corner");
	const Name box("compoundshapes.box");
	CollisionShapes table;
	table.SetMesh(corner, Soup(concave_fixture::Corner(2.0f, 0.5f, 0.5f)));
	table.SetMesh(box, Soup(concave_fixture::Box({1, 1, 1})));
	store.SetResource(std::move(table));

	// A mesh nobody collides as hulls costs nothing.
	(void)Ask(store, corner, ShapeKind::Mesh);
	CHECK(RefreshCompoundShapes(store) == 0);

	// Two colliders on one mesh are one split, and the next call has none to
	// do. A name with no mesh behind it waits.
	const Name missing("compoundshapes.missing");
	(void)Ask(store, corner);
	(void)Ask(store, missing);
	(void)Ask(store, box);
	(void)Ask(store, corner);
	CHECK(RefreshCompoundShapes(store) == 2);
	CHECK(RefreshCompoundShapes(store) == 0);
	const CollisionShapes *held = CollisionShapesOf(store);
	REQUIRE(held->FindCompound(corner) != nullptr);
	CHECK(held->FindCompound(corner)->Hulls.size() == 2);
	REQUIRE(held->FindCompound(box) != nullptr);
	CHECK(held->FindCompound(box)->Hulls.size() == 1);
	CHECK(held->FindCompound(missing) == nullptr);

	// A new mesh under the name takes the old hulls with it.
	store.ResourceMutable<CollisionShapes>()->SetMesh(
		corner, Soup(concave_fixture::Box({1, 1, 1}))
	);
	CHECK(CollisionShapesOf(store)->FindCompound(corner) == nullptr);
	CHECK(RefreshCompoundShapes(store) == 1);
	CHECK(CollisionShapesOf(store)->FindCompound(corner)->Hulls.size() == 1);

	store.ResourceMutable<CollisionShapes>()->Forget(corner);
	CHECK(CollisionShapesOf(store)->CompoundCount() == 1);
}

TEST_CASE("a script-built mesh is split from its newest revision", "[scene][compoundshapes]") {
	engine::scene::RegisterSceneComponents();
	Store store("compoundshapes.built");
	const Entity mesh = Built(store, concave_fixture::Corner(2.0f, 0.5f, 0.5f));
	const Name name = engine::scene::EditableMeshContentName(store, mesh);
	const Entity part = Ask(store, name);

	// Held back by the work budget, it waits with the mesh it is split from.
	const std::vector<uint64_t> later{mesh.Id};
	CHECK(RefreshEditableMeshCollision(store, later) == 1);
	CHECK(RefreshCompoundShapes(store, later) == 0);

	CHECK(RefreshEditableMeshCollision(store) == 1);
	CHECK(RefreshCompoundShapes(store) == 1);
	const CollisionShapes *held = CollisionShapesOf(store);
	REQUIRE(held->FindCompound(name) != nullptr);
	CHECK(held->FindCompound(name)->Hulls.size() == 2);
	const float reach = held->FindCompound(name)->Bounds.Maximum.X;
	CHECK(RefreshEditableMeshCollision(store) == 0);
	CHECK(RefreshCompoundShapes(store) == 0);

	// An edit moves the hulls. Vertex one is the tip of the long arm.
	REQUIRE(engine::scene::SetVertexPosition(store, mesh, 1, Vector3{3.0f, 0.0f, 0.0f}));
	CHECK(RefreshEditableMeshCollision(store) == 1);
	CHECK(RefreshCompoundShapes(store) == 1);
	CHECK(CollisionShapesOf(store)->FindCompound(name)->Bounds.Maximum.X > reach + 0.5f);

	// Nothing names it any more, so nothing is kept.
	store.GetMutable<Collider>(part)->Shape = ShapeKind::Box;
	CHECK(RefreshEditableMeshCollision(store) == 1);
	CHECK(CollisionShapesOf(store)->FindCompound(name) == nullptr);
}

TEST_CASE("a part is asked for by Roblox's name", "[scene][compoundshapes]") {
	engine::scene::RegisterSceneClasses();
	Store store("compoundshapes.property");
	const Entity part = engine::scene::MakePart(store, engine::scene::PartDesc{});
	const Name chosen("PreciseConvexDecomposition");
	REQUIRE(store.SetProperty(part, Name("CollisionShape"), &chosen, sizeof chosen));
	CHECK(store.Get<Collider>(part)->Shape == ShapeKind::Compound);
	Name read;
	REQUIRE(store.GetProperty(part, Name("CollisionShape"), &read, sizeof read));
	CHECK(read == chosen);
}
