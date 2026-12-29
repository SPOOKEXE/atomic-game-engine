// The mesh a script builds a triangle at a time, and the arithmetic that
// keeps its ids meaning what they said they would.
//
// **What is pinned here is the storage `client::UpdateEditableMeshes` reads
// to build an `assets::MeshData` from - that half is L12 and this is what it
// consumes.** A vertex id survives every edit but `Clear`; a triangle id
// survives every edit except removing an earlier one, which is what
// `RemoveTriangle`'s swap-and-pop test exists to make explicit rather than
// discovered.

#include <engine/core/Base64.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.editablemesh")

using Catch::Approx;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Vector2;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::AddTriangle;
using engine::scene::AddVertex;
using engine::scene::ClearEditableMesh;
using engine::scene::EditableMesh;
using engine::scene::EditableMeshClass;
using engine::scene::EditableMeshCommit;
using engine::scene::EditableMeshContentName;
using engine::scene::EditableMeshGeometry;
using engine::scene::PrepareEditableMesh;
using engine::scene::RemoveTriangle;
using engine::scene::ReplaceEditableMesh;
using engine::scene::SetVertexColor;
using engine::scene::SetVertexNormal;
using engine::scene::SetVertexPosition;
using engine::scene::SetVertexUV;

namespace {
	Entity MakeEditableMesh(Store &store) {
		return store.CreateInstance(EditableMeshClass(), "Mesh");
	}
	EditableMeshGeometry BatchTriangle(float height) {
		EditableMeshGeometry geometry;
		geometry.Positions = {Vector3{0, height, 0}, Vector3{1, height, 0}, Vector3{0, height, 1}};
		geometry.Normals.assign(3, Vector3{0, 1, 0});
		geometry.UVs.assign(3, Vector2{});
		geometry.Colours.assign(3, Color3{1, 1, 1});
		geometry.Alphas.assign(3, 1);
		geometry.Indices = {0, 2, 1};
		return geometry;
	}
}

TEST_CASE(
	"a script builds, edits and clears a mesh with ids that keep their meaning", "[scene][editablemesh]"
) {
	Store store("editablemesh.authoring");
	const Entity mesh = MakeEditableMesh(store);

	const auto first = AddVertex(store, mesh, Vector3{0.0f, 0.0f, 0.0f});
	REQUIRE(first.has_value());
	CHECK(*first == 0);
	const auto second =
		AddVertex(store, mesh, Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 1.0f}, Vector2{0.5f, 0.5f});
	REQUIRE(second.has_value());
	CHECK(*second == 1);
	const EditableMesh *held = store.Get<EditableMesh>(mesh);
	REQUIRE(held != nullptr);
	CHECK(held->Normals[0].Y == Approx(1.0f)); // The default: straight up.
	CHECK(held->Normals[1].Z == Approx(1.0f));
	CHECK(held->UVs[1].X == Approx(0.5f));
	CHECK(held->Revision == 2);

	// A triangle needs three vertices that already exist.
	CHECK_FALSE(AddTriangle(store, mesh, 0, 1, 2).has_value());
	(void)AddVertex(store, mesh, Vector3{2.0f, 0.0f, 0.0f});
	(void)AddVertex(store, mesh, Vector3{3.0f, 0.0f, 0.0f});

	// Three triangles told apart by their indices, so the swap-and-pop is
	// visible: removing the first moves the last into its place.
	REQUIRE(AddTriangle(store, mesh, 0, 1, 2) == 0u);
	REQUIRE(AddTriangle(store, mesh, 1, 2, 3) == 1u);
	REQUIRE(AddTriangle(store, mesh, 2, 3, 0) == 2u);
	REQUIRE(RemoveTriangle(store, mesh, 0));
	CHECK(store.Get<EditableMesh>(mesh)->Indices == std::vector<uint32_t>{2, 3, 0, 1, 2, 3});
	CHECK_FALSE(RemoveTriangle(store, mesh, 5));

	// Removing the last one needs no swap and still shrinks.
	REQUIRE(RemoveTriangle(store, mesh, 1));
	CHECK(store.Get<EditableMesh>(mesh)->Indices == std::vector<uint32_t>{2, 3, 0});

	// Each attribute is set alone, and a vertex id past the end is refused.
	REQUIRE(SetVertexPosition(store, mesh, 0, Vector3{9.0f, 8.0f, 7.0f}));
	REQUIRE(SetVertexNormal(store, mesh, 0, Vector3{1.0f, 0.0f, 0.0f}));
	REQUIRE(SetVertexUV(store, mesh, 0, Vector2{0.25f, 0.75f}));
	REQUIRE(SetVertexColor(store, mesh, 0, Color3{0.1f, 0.2f, 0.3f}, 0.4f));
	CHECK_FALSE(SetVertexPosition(store, mesh, 4, Vector3{}));
	CHECK_FALSE(SetVertexNormal(store, mesh, 4, Vector3{}));
	CHECK_FALSE(SetVertexUV(store, mesh, 4, Vector2{}));
	CHECK_FALSE(SetVertexColor(store, mesh, 4, Color3{}, 0.0f));
	held = store.Get<EditableMesh>(mesh);
	CHECK(held->Positions[0].X == Approx(9.0f));
	CHECK(held->Normals[0].X == Approx(1.0f));
	CHECK(held->UVs[0].Y == Approx(0.75f));
	CHECK(held->Colours[0].B == Approx(0.3f));
	CHECK(held->Alphas[0] == Approx(0.4f));

	// Writing what is already there does not move the revision, so it does not
	// invalidate resident GPU and collision data.
	const uint32_t revision = held->Revision;
	CHECK(SetVertexPosition(store, mesh, 0, Vector3{9.0f, 8.0f, 7.0f}));
	CHECK(SetVertexNormal(store, mesh, 0, Vector3{1.0f, 0.0f, 0.0f}));
	CHECK(SetVertexUV(store, mesh, 0, Vector2{0.25f, 0.75f}));
	CHECK(SetVertexColor(store, mesh, 0, Color3{0.1f, 0.2f, 0.3f}, 0.4f));
	CHECK(store.Get<EditableMesh>(mesh)->Revision == revision);

	// Clear empties every array and bumps the revision once.
	REQUIRE(ClearEditableMesh(store, mesh));
	held = store.Get<EditableMesh>(mesh);
	CHECK(held->Positions.empty());
	CHECK(held->Indices.empty());
	CHECK(held->Revision == revision + 1);
}

TEST_CASE(
	"bulk geometry is validated and committed as one revision, or refused whole", "[scene][editablemesh]"
) {
	Store store("editablemesh.bulk");
	const Entity mesh = MakeEditableMesh(store);

	EditableMeshGeometry geometry;
	geometry.Positions = {Vector3{}, Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 1.0f}};
	geometry.Normals.assign(3, Vector3{0.0f, 1.0f, 0.0f});
	geometry.UVs.assign(3, Vector2{});
	geometry.Colours.assign(3, Color3{0.2f, 0.4f, 0.6f});
	geometry.Alphas.assign(3, 0.25f);
	geometry.Indices = {0, 2, 1};

	CHECK(ReplaceEditableMesh(store, mesh, geometry) == EditableMeshCommit::Applied);
	const EditableMesh *held = store.Get<EditableMesh>(mesh);
	REQUIRE(held != nullptr);
	CHECK(held->Revision == 1);
	CHECK(held->Signature != 0);
	CHECK(held->Positions == geometry.Positions);
	CHECK(held->Indices == geometry.Indices);

	// Exact content is not a change. This is what prevents a repeated graph
	// result from invalidating resident GPU and collision data.
	CHECK(ReplaceEditableMesh(store, mesh, geometry) == EditableMeshCommit::Unchanged);
	CHECK(store.Get<EditableMesh>(mesh)->Revision == 1);

	geometry.Positions[0].Y = 3.0f;
	CHECK(ReplaceEditableMesh(store, mesh, geometry) == EditableMeshCommit::Applied);
	CHECK(store.Get<EditableMesh>(mesh)->Revision == 2);

	// A malformed transaction is refused at preparation, and one prepared
	// against a revision that has since moved is refused at commit.
	const Entity other = MakeEditableMesh(store);

	EditableMeshGeometry malformed;
	malformed.Positions.assign(3, Vector3{});
	malformed.Normals.assign(2, Vector3{});
	malformed.UVs.assign(3, Vector2{});
	malformed.Colours.assign(3, Color3{});
	malformed.Alphas.assign(3, 0.0f);
	malformed.Indices = {0, 1, 9};
	CHECK_FALSE(PrepareEditableMesh(std::move(malformed)).Valid);

	EditableMeshGeometry fresh;
	fresh.Positions.assign(3, Vector3{});
	fresh.Normals.assign(3, Vector3{0.0f, 1.0f, 0.0f});
	fresh.UVs.assign(3, Vector2{});
	fresh.Colours.assign(3, Color3{1.0f, 1.0f, 1.0f});
	fresh.Alphas.assign(3, 0.0f);
	fresh.Indices = {0, 1, 2};
	auto prepared = PrepareEditableMesh(std::move(fresh));
	REQUIRE(prepared.Valid);

	REQUIRE(AddVertex(store, other, Vector3{}).has_value());
	CHECK(
		engine::scene::CommitEditableMesh(store, other, std::move(prepared), 0) == EditableMeshCommit::Stale
	);
	CHECK(store.Get<EditableMesh>(other)->Positions.size() == 1);
}

TEST_CASE("mesh batch preflights every target before changing an earlier geometry", "[scene][editablemesh]") {
	Store store("editablemesh.batch");
	const Entity first = MakeEditableMesh(store);
	const Entity second = MakeEditableMesh(store);
	REQUIRE(ReplaceEditableMesh(store, first, BatchTriangle(1)) == EditableMeshCommit::Applied);
	REQUIRE(ReplaceEditableMesh(store, second, BatchTriangle(2)) == EditableMeshCommit::Applied);
	std::array<engine::scene::EditableMeshUpdate, 2> updates{
		{{first, 1, PrepareEditableMesh(BatchTriangle(3))},
		 {second, 0, PrepareEditableMesh(BatchTriangle(4))}}
	};
	CHECK(engine::scene::CommitEditableMeshBatch(store, updates) == EditableMeshCommit::Stale);
	CHECK(store.Get<EditableMesh>(first)->Positions[0].Y == 1);
	CHECK(store.Get<EditableMesh>(first)->Revision == 1);
	CHECK(updates[0].Prepared.Valid);
	updates[1].ExpectedRevision = 1;
	REQUIRE(engine::scene::CommitEditableMeshBatch(store, updates) == EditableMeshCommit::Applied);
	CHECK(store.Get<EditableMesh>(first)->Positions[0].Y == 3);
	CHECK(store.Get<EditableMesh>(second)->Positions[0].Y == 4);
	CHECK(store.Get<EditableMesh>(first)->Revision == 2);
	CHECK(store.Get<EditableMesh>(second)->Revision == 2);
	CHECK_FALSE(updates[0].Prepared.Valid);
	CHECK_FALSE(updates[1].Prepared.Valid);
	updates = {
		{{first, 2, PrepareEditableMesh(BatchTriangle(3))},
		 {second, 2, PrepareEditableMesh(BatchTriangle(4))}}
	};
	CHECK(engine::scene::CommitEditableMeshBatch(store, updates) == EditableMeshCommit::Unchanged);
	CHECK(store.Get<EditableMesh>(first)->Revision == 2);
}

TEST_CASE(
	"mesh batch refuses duplicate missing invalid and exhausted targets without partial output",
	"[scene][editablemesh]"
) {
	Store store("editablemesh.batch.refuse");
	const Entity first = MakeEditableMesh(store);
	const Entity second = MakeEditableMesh(store);
	std::array<engine::scene::EditableMeshUpdate, 2> updates{
		{{first, 0, PrepareEditableMesh(BatchTriangle(1))}, {first, 0, PrepareEditableMesh(BatchTriangle(2))}}
	};
	CHECK(engine::scene::CommitEditableMeshBatch(store, updates) == EditableMeshCommit::Invalid);
	CHECK(store.Get<EditableMesh>(first)->Revision == 0);
	updates[1].Instance = NULL_ENTITY;
	CHECK(engine::scene::CommitEditableMeshBatch(store, updates) == EditableMeshCommit::Missing);
	CHECK(store.Get<EditableMesh>(first)->Positions.empty());
	updates[1].Instance = second;
	updates[1].Prepared.Valid = false;
	CHECK(engine::scene::CommitEditableMeshBatch(store, updates) == EditableMeshCommit::Invalid);
	CHECK(store.Get<EditableMesh>(first)->Positions.empty());
	updates[1].Prepared = PrepareEditableMesh(BatchTriangle(2));
	store.GetMutable<EditableMesh>(second)->Revision = std::numeric_limits<uint32_t>::max();
	updates[1].ExpectedRevision = std::numeric_limits<uint32_t>::max();
	CHECK(engine::scene::CommitEditableMeshBatch(store, updates) == EditableMeshCommit::Invalid);
	CHECK(store.Get<EditableMesh>(first)->Revision == 0);
	CHECK(engine::scene::CommitEditableMeshBatch(store, {}) == EditableMeshCommit::Unchanged);
}

TEST_CASE("every door refuses an instance that is not an EditableMesh", "[scene][editablemesh]") {
	// **The registration first, because this is the one case here that never
	// makes a mesh.** Every other case opens with `MakeEditableMesh`, which
	// reaches `EnsureClassTree` and registers `scene.EditableMesh` under its
	// explicit name. This one only ever asks whether an entity *has* the
	// component - and `Store::Get<T>` mints the id under the compiler's
	// spelling as a side effect of looking, so running it first left
	// `engine::scene::EditableMesh` registered and aborted the next case to
	// reach the explicit name with "a type has one name".
	//
	// It fired on about one seed in forty, in whichever case the shuffle put
	// after this one, which is what made it read as a flake in an unrelated
	// suite. Reproduce it with:
	//
	//     test_scene "[editablemesh]" --order rand --rng-seed 3221043763
	engine::scene::RegisterSceneComponents();

	Store store("editablemesh.wrongtype");
	const Entity notAMesh = store.Create();

	CHECK_FALSE(AddVertex(store, notAMesh, Vector3{}).has_value());
	CHECK_FALSE(AddTriangle(store, notAMesh, 0, 0, 0).has_value());
	CHECK_FALSE(RemoveTriangle(store, notAMesh, 0));
	CHECK_FALSE(SetVertexPosition(store, notAMesh, 0, Vector3{}));
	CHECK_FALSE(ClearEditableMesh(store, notAMesh));
	CHECK_FALSE(EditableMeshContentName(store, notAMesh).IsValid());
	CHECK_FALSE(EditableMeshContentName(store, NULL_ENTITY).IsValid());
}

TEST_CASE(
	"a picture drawn into a mesh leaves its content key where an edit put it", "[scene][editablemesh]"
) {
	Store store("editablemesh.contentkey");
	engine::scene::RegisterSceneComponents();
	const Entity mesh = MakeEditableMesh(store);
	REQUIRE(ReplaceEditableMesh(store, mesh, BatchTriangle(0)) == EditableMeshCommit::Applied);
	const auto key = [&] { return engine::scene::EditableMeshContentKey(*store.Get<EditableMesh>(mesh)); };
	// As a soft body draws in place: read the key, write, note the picture.
	const auto draw = [&](float lift) {
		const uint64_t held = key();
		const std::array<Vector3, 3> moved{Vector3{0, lift, 0}, Vector3{1, lift, 0}, Vector3{0, lift, 1}};
		REQUIRE(
			engine::scene::SetEditableVertexStream(
				store, mesh, engine::scene::EditableVertexStream::Position, std::as_bytes(std::span(moved))
			)
		);
		engine::scene::NotePresentedEdit(store, mesh, held);
	};

	const uint64_t authored = key();
	draw(1);
	draw(2);
	CHECK(key() == authored);
	CHECK(store.Get<EditableMesh>(mesh)->Positions[0].Y == 2);

	// An author's edit moves it, and the pictures after hold the new key.
	REQUIRE(SetVertexPosition(store, mesh, 0, Vector3{5, 0, 0}));
	const uint64_t edited = key();
	CHECK(edited != authored);
	draw(3);
	CHECK(key() == edited);

	// So does a whole replacement, whatever the pictures before it.
	REQUIRE(ReplaceEditableMesh(store, mesh, BatchTriangle(4)) == EditableMeshCommit::Applied);
	CHECK(key() != edited);
}

TEST_CASE("the content name is stable and distinct per instance", "[scene][editablemesh]") {
	Store store("editablemesh.contentname");
	const Entity a = MakeEditableMesh(store);
	const Entity b = MakeEditableMesh(store);

	const Name nameA = EditableMeshContentName(store, a);
	const Name nameB = EditableMeshContentName(store, b);
	REQUIRE(nameA.IsValid());
	REQUIRE(nameB.IsValid());
	CHECK(nameA != nameB);

	// Asking twice for the same instance answers the same name - a script
	// re-reading `ContentId` after a reload must get back what it wrote to
	// `MeshId` the first time.
	CHECK(EditableMeshContentName(store, a) == nameA);
}

// --- collision ---------------------------------------------------------------
//
// A script-built mesh has to be touchable as well as visible, so a collider
// naming one is given a shape in `CollisionShapes` rather than colliding as its
// own bound.

namespace {
	// A unit quad on the ground plane, centred on the mesh's own origin.
	//
	// Centred, because a baked shape is used in the part's *object* space and is
	// not scaled to it - `physics::ShapeInstance` states that - so a mesh built
	// around the origin is one whose collider lands where its geometry is.
	Entity MakeQuad(Store &store) {
		const Entity mesh = MakeEditableMesh(store);
		(void)AddVertex(store, mesh, Vector3{-1.0f, 0.0f, -1.0f});
		(void)AddVertex(store, mesh, Vector3{1.0f, 0.0f, -1.0f});
		(void)AddVertex(store, mesh, Vector3{-1.0f, 0.0f, 1.0f});
		(void)AddVertex(store, mesh, Vector3{1.0f, 0.0f, 1.0f});
		(void)AddTriangle(store, mesh, 0, 2, 1);
		(void)AddTriangle(store, mesh, 1, 2, 3);
		return mesh;
	}

	Entity DemandMeshCollision(
		Store &store, Entity mesh, engine::scene::ShapeKind shape = engine::scene::ShapeKind::Mesh
	) {
		engine::scene::Collider collider;
		collider.Shape = shape;
		collider.Geometry = EditableMeshContentName(store, mesh);
		const Entity part = store.Create();
		store.Set(part, collider);
		return part;
	}
}

TEST_CASE("a run-time mesh's collision follows what its colliders ask for", "[scene][editablemesh]") {
	engine::scene::RegisterSceneComponents();

	Store store("editablemesh.collision.demand");
	const Entity mesh = MakeQuad(store);
	const Name name = EditableMeshContentName(store, mesh);

	// A MeshPart's MeshId is visual data and makes no collision request.
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);
	CHECK(engine::scene::CollisionShapesOf(store) == nullptr);

	// A collider naming it gets a soup and no hull, because nothing asked for
	// one: quickhull costs several times the soup and this runs on the tick a
	// script builds geometry.
	const Entity part = DemandMeshCollision(store, mesh);
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	const engine::scene::CollisionShapes *shapes = engine::scene::CollisionShapesOf(store);
	REQUIRE(shapes != nullptr);
	REQUIRE(shapes->FindMesh(name) != nullptr);
	CHECK(shapes->FindMesh(name)->TriangleCount() == 2);
	CHECK(shapes->FindHull(name) == nullptr);

	// CanCollide, CanTouch and CanQuery all off drops the shape; any one of
	// them back on asks for it again.
	auto *collider = store.GetMutable<engine::scene::Collider>(part);
	collider->Trigger = true;
	collider->TouchDisabled = true;
	collider->CanQuery = false;
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	CHECK(engine::scene::CollisionShapesOf(store)->FindMesh(name) == nullptr);
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);
	store.GetMutable<engine::scene::Collider>(part)->CanQuery = true;
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	CHECK(engine::scene::CollisionShapesOf(store)->FindMesh(name) != nullptr);

	// Changed to a box, the mesh demand and its resident soup go.
	collider = store.GetMutable<engine::scene::Collider>(part);
	collider->Shape = engine::scene::ShapeKind::Box;
	collider->Geometry = {};
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	CHECK(engine::scene::CollisionShapesOf(store)->FindMesh(name) == nullptr);
	CHECK(store.Resource<engine::scene::EditableMeshCollision>()->Rows.empty());

	// A hull demand rebuilds the soup and the hull, though the mesh revision
	// never moved: the question is "wanted and missing", not "changed". It is
	// not built again on the next tick.
	collider->Shape = engine::scene::ShapeKind::Hull;
	collider->Geometry = name;
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	shapes = engine::scene::CollisionShapesOf(store);
	REQUIRE(shapes->FindMesh(name) != nullptr);
	REQUIRE(shapes->FindHull(name) != nullptr);
	CHECK(shapes->FindHull(name)->Points.size() >= 3);
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);
}

TEST_CASE("worlds with one mesh hold its collision once until one edits it", "[scene][editablemesh]") {
	engine::scene::RegisterSceneComponents();

	Store server("editablemesh.collision.server"), client("editablemesh.collision.client");
	(void)client.Create();
	const auto shapeOf = [](Store &store, Entity mesh) {
		return engine::scene::CollisionShapesOf(store)->FindMesh(EditableMeshContentName(store, mesh));
	};
	const Entity first = MakeQuad(server), second = MakeQuad(client), third = MakeQuad(client);
	DemandMeshCollision(server, first, engine::scene::ShapeKind::Hull);
	DemandMeshCollision(client, second, engine::scene::ShapeKind::Hull);
	DemandMeshCollision(client, third);
	REQUIRE(engine::scene::RefreshEditableMeshCollision(server) == 1);
	REQUIRE(engine::scene::RefreshEditableMeshCollision(client) == 2);

	const auto *shared = shapeOf(server, first);
	REQUIRE(shared != nullptr);
	CHECK(shapeOf(client, second) == shared);
	CHECK(shapeOf(client, third) == shared);
	const auto hullOf = [](Store &store, Entity mesh) {
		return engine::scene::CollisionShapesOf(store)->FindHull(EditableMeshContentName(store, mesh));
	};
	REQUIRE(hullOf(server, first) != nullptr);
	CHECK(hullOf(client, second) == hullOf(server, first));
	CHECK(hullOf(client, third) == nullptr);

	// The shared shape is the one a build of the arrays gives.
	const EditableMesh *source = server.Get<EditableMesh>(first);
	const auto alone = engine::collision::BuildTriangleMesh(source->Positions, source->Indices);
	CHECK(shared->Vertices == alone.Vertices);
	CHECK(shared->Indices == alone.Indices);
	CHECK(shared->HierarchyTriangles == alone.HierarchyTriangles);

	// An edit is of one world only, and the next one is made in the same place.
	REQUIRE(SetVertexPosition(client, second, 0, Vector3{-9.0f, 0.0f, -9.0f}));
	REQUIRE(engine::scene::RefreshEditableMeshCollision(client) == 1);
	const auto *own = shapeOf(client, second);
	CHECK(own != shared);
	CHECK(own->Vertices[0].X == -9.0f);
	CHECK(shapeOf(server, first) == shared);
	CHECK(shared->Vertices[0].X != -9.0f);
	CHECK(shapeOf(client, third) == shared);
	REQUIRE(SetVertexPosition(client, second, 0, Vector3{-8.0f, 0.0f, -8.0f}));
	REQUIRE(engine::scene::RefreshEditableMeshCollision(client) == 1);
	CHECK(shapeOf(client, second) == own);
}

TEST_CASE("a contact-only mesh collider is baked once a moving body comes near", "[scene][editablemesh]") {
	engine::scene::RegisterSceneComponents();

	Store store("editablemesh.collision");
	const Entity mesh = MakeQuad(store);
	const Name name = EditableMeshContentName(store, mesh);
	const Entity part = DemandMeshCollision(store, mesh);
	store.GetMutable<engine::scene::Collider>(part)->CanQuery = false;
	store.Set(part, engine::scene::Transform{});
	store.Set(part, engine::scene::Bounds{Vector3{1.0f, 0.1f, 1.0f}});

	// Nothing moves, so nothing can meet it yet.
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);
	CHECK(engine::scene::CollisionShapesOf(store) == nullptr);

	const Entity body = store.Create();
	store.Set(body, engine::scene::Collider{});
	engine::scene::Transform far;
	far.Frame.Position = Vector3{100.0f, 0.0f, 0.0f};
	store.Set(body, far);
	store.Set(body, engine::scene::Bounds{Vector3{0.5f, 0.5f, 0.5f}});
	store.Set(body, engine::scene::Motion{});
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);

	// Within the margin: baked before the first contact it could take part in.
	store.GetMutable<engine::scene::Transform>(body)->Frame.Position = Vector3{3.0f, 0.0f, 0.0f};
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	REQUIRE(engine::scene::CollisionShapesOf(store) != nullptr);
	CHECK(engine::scene::CollisionShapesOf(store)->FindMesh(name) != nullptr);
}

TEST_CASE(
	"a baked mesh is rebaked only when its revision moves or its shape went missing", "[scene][editablemesh]"
) {
	engine::scene::RegisterSceneComponents();

	Store store("editablemesh.collision.steady");
	const Entity mesh = MakeQuad(store);
	const Name name = EditableMeshContentName(store, mesh);
	DemandMeshCollision(store, mesh);
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);

	// The steady state is ledger lookups and no quickhull, which is what makes
	// this affordable in a world that builds a mesh a frame.
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);

	// A static neighbour in the same storage stays resident through a rebake.
	const Name staticName("editablemesh.static-neighbour");
	engine::collision::TriangleMesh staticMesh;
	staticMesh.Vertices = {Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 1.0f}};
	staticMesh.Indices = {0, 1, 2};
	store.ResourceMutable<engine::scene::CollisionShapes>()->SetMesh(staticName, std::move(staticMesh));
	const Vector3 *residentVertices =
		engine::scene::CollisionShapesOf(store)->FindMesh(staticName)->Vertices.data();

	// An edit moves the revision, so the shape is built again.
	CHECK(SetVertexPosition(store, mesh, 0, Vector3{-2.0f, 0.0f, -2.0f}));
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	const auto *neighbour = engine::scene::CollisionShapesOf(store)->FindMesh(staticName);
	REQUIRE(neighbour != nullptr);
	CHECK(neighbour->Vertices.data() == residentVertices);

	// The ledger describes what was baked, not what remains resident, so a
	// replaced shape resource rebakes at a matching revision.
	store.SetResource(engine::scene::CollisionShapes{});
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
	REQUIRE(engine::scene::CollisionShapesOf(store)->FindMesh(name) != nullptr);
	CHECK(engine::scene::CollisionShapesOf(store)->FindMesh(name)->TriangleCount() == 2);

	// Vertices and no triangle yet, as right after `Instance.new`, bake
	// nothing, and it is tried again rather than remembered as done.
	const Entity empty = MakeEditableMesh(store);
	DemandMeshCollision(store, empty);
	(void)AddVertex(store, empty, Vector3{0.0f, 0.0f, 0.0f});
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);
	(void)AddVertex(store, empty, Vector3{1.0f, 0.0f, 0.0f});
	(void)AddVertex(store, empty, Vector3{0.0f, 0.0f, 1.0f});
	(void)AddTriangle(store, empty, 0, 1, 2);
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);
}

TEST_CASE(
	"changed mesh collision is baked as one deterministic batch into a sorted ledger", "[scene][editablemesh]"
) {
	engine::scene::RegisterSceneComponents();

	Store store("editablemesh.collision.batch");
	const std::array meshes{MakeQuad(store), MakeQuad(store), MakeQuad(store)};
	for (const Entity mesh : meshes) {
		DemandMeshCollision(store, mesh);
	}

	CHECK(engine::scene::RefreshEditableMeshCollision(store) == meshes.size());
	const engine::scene::CollisionShapes *shapes = engine::scene::CollisionShapesOf(store);
	REQUIRE(shapes != nullptr);
	for (const Entity mesh : meshes) {
		const auto *shape = shapes->FindMesh(EditableMeshContentName(store, mesh));
		REQUIRE(shape != nullptr);
		CHECK(shape->TriangleCount() == 2);
	}

	// Worker results are published on the owner thread and the revision ledger
	// advances with them, so the next refresh has no work to repeat.
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);

	// Enough meshes that the ledger order matters.
	std::array<Entity, 61> more;
	for (Entity &mesh : more) {
		mesh = MakeQuad(store);
		DemandMeshCollision(store, mesh);
	}
	REQUIRE(engine::scene::RefreshEditableMeshCollision(store) == more.size());

	// A restored or inspection-tool ledger may not preserve the order this
	// refresher publishes. It must be repaired without rebuilding geometry.
	auto *ledger = store.ResourceMutable<engine::scene::EditableMeshCollision>();
	REQUIRE(ledger != nullptr);
	std::reverse(ledger->Rows.begin(), ledger->Rows.end());
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 0);
	REQUIRE(ledger->Rows.size() == meshes.size() + more.size());
	CHECK(std::is_sorted(ledger->Rows.begin(), ledger->Rows.end(), [](const auto &left, const auto &right) {
		return left.Instance < right.Instance;
	}));
}

TEST_CASE("a mesh that is gone takes its shapes with it", "[scene][editablemesh]") {
	engine::scene::RegisterSceneComponents();

	Store store("editablemesh.collision.forget");
	const Entity mesh = MakeQuad(store);
	const Name name = EditableMeshContentName(store, mesh);
	DemandMeshCollision(store, mesh);
	REQUIRE(engine::scene::RefreshEditableMeshCollision(store) == 1);
	REQUIRE(engine::scene::CollisionShapesOf(store)->FindMesh(name) != nullptr);

	// A streamed world creates and destroys a mesh per chunk, and the content
	// name carries the entity's generation, so nothing can name these again.
	// An incomplete replacement made in the same tick does not keep them.
	store.Destroy(mesh);
	const Entity incomplete = MakeEditableMesh(store);
	REQUIRE(AddVertex(store, incomplete, Vector3{}));
	CHECK(engine::scene::RefreshEditableMeshCollision(store) == 1);

	const engine::scene::CollisionShapes *shapes = engine::scene::CollisionShapesOf(store);
	REQUIRE(shapes != nullptr);
	CHECK(shapes->FindMesh(name) == nullptr);
	CHECK(shapes->FindHull(name) == nullptr);
	CHECK(shapes->MeshCount() == 0);
	CHECK(shapes->HullCount() == 0);
}

TEST_CASE("editable mesh packing changes use one validated authoring door", "[scene][editablemesh]") {
	engine::scene::RegisterSceneComponents();
	Store store("editablemesh.packing");
	const Entity mesh = MakeQuad(store);
	engine::scene::EditablePacking policy;
	policy.Attributes = static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Position);
	policy.Format = engine::scene::EditablePackingFormat::Unsigned8;
	const uint32_t before = store.Get<engine::scene::EditableMesh>(mesh)->Revision;
	REQUIRE(engine::scene::SetEditableMeshPacking(store, mesh, policy));
	const auto *changed = store.Get<engine::scene::EditableMesh>(mesh);
	REQUIRE(changed != nullptr);
	CHECK(changed->Revision == before + 1);
	CHECK(changed->Packing.Revision == 1);
	CHECK(engine::scene::SetEditableMeshPacking(store, mesh, policy));
	CHECK(store.Get<engine::scene::EditableMesh>(mesh)->Revision == before + 1);
	policy.Attributes = 0xff;
	CHECK_FALSE(engine::scene::SetEditableMeshPacking(store, mesh, policy));
}

TEST_CASE("saved geometry keeps alpha as transparency, opaque by default", "[scene][editablemesh]") {
	// `Alphas` holds transparency: 0 is opaque and is what the saved form
	// leaves out, 1 is invisible and must be written.
	Store store("editablemesh.saved-alpha");
	const Entity opaque = MakeEditableMesh(store);
	EditableMeshGeometry geometry = BatchTriangle(0.0f);
	geometry.Alphas.assign(3, 0.0f);
	REQUIRE(ReplaceEditableMesh(store, opaque, std::move(geometry)) == EditableMeshCommit::Applied);
	std::string saved;
	REQUIRE(store.GetProperty(opaque, Name("Geometry"), &saved, sizeof(saved)));

	const Entity copy = MakeEditableMesh(store);
	REQUIRE(store.SetProperty(copy, Name("Geometry"), &saved, sizeof(saved)));
	REQUIRE(store.Get<EditableMesh>(copy) != nullptr);
	CHECK(store.Get<EditableMesh>(copy)->Alphas == std::vector<float>(3, 0.0f));

	const Entity hidden = MakeEditableMesh(store);
	geometry = BatchTriangle(0.0f);
	geometry.Alphas.assign(3, 1.0f);
	REQUIRE(ReplaceEditableMesh(store, hidden, std::move(geometry)) == EditableMeshCommit::Applied);
	REQUIRE(store.GetProperty(hidden, Name("Geometry"), &saved, sizeof(saved)));
	const Entity hiddenCopy = MakeEditableMesh(store);
	REQUIRE(store.SetProperty(hiddenCopy, Name("Geometry"), &saved, sizeof(saved)));
	CHECK(store.Get<EditableMesh>(hiddenCopy)->Alphas == std::vector<float>(3, 1.0f));
}

TEST_CASE("a mesh row is the words of its arrays, whatever it is written in", "[scene][editablemesh]") {
	Store store("editablemesh.row");
	const Entity made = MakeEditableMesh(store);
	const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<EditableMesh>());

	// More vertices than one block holds, and not a whole number of blocks.
	constexpr uint32_t VERTICES = 700;
	EditableMesh mesh = *store.Get<EditableMesh>(made);
	for (uint32_t vertex = 0; vertex < VERTICES; vertex++) {
		const float at = static_cast<float>(vertex);
		mesh.Positions.push_back({at, at + 0.25f, -at});
		mesh.Normals.push_back({0.0f, at, 1.0f});
		mesh.UVs.push_back({at * 0.5f, 1.0f - at});
		mesh.Colours.push_back({at, 0.5f, 0.125f * at});
		mesh.Alphas.push_back(1.0f / (1.0f + at));
		mesh.Joints.push_back({1, 2, static_cast<uint16_t>(vertex), 4});
		mesh.Weights.push_back({0.5f, at, 0.25f, 0.0f});
		mesh.Attributes[1].push_back({at, 2.0f, 3.0f, -at});
		mesh.Welds.push_back(VERTICES - 1 - vertex);
		mesh.Indices.push_back((vertex * 7) % VERTICES);
	}
	mesh.Revision = 9;

	// The format, a word at a time.
	const auto words = [](const EditableMesh &from) {
		engine::core::ByteWriter out;
		const auto vertices = static_cast<uint32_t>(from.Positions.size());
		const bool whole = !from.Normals.empty();
		out.WriteUInt32(vertices);
		for (uint32_t vertex = 0; vertex < vertices; vertex++) {
			const Vector3 normal = whole ? from.Normals[vertex] : Vector3{0.0f, 1.0f, 0.0f};
			const Vector2 uv = whole ? from.UVs[vertex] : Vector2{};
			const Color3 colour = whole ? from.Colours[vertex] : Color3{1.0f, 1.0f, 1.0f};
			for (const float word :
				 {from.Positions[vertex].X,
				  from.Positions[vertex].Y,
				  from.Positions[vertex].Z,
				  normal.X,
				  normal.Y,
				  normal.Z,
				  uv.X,
				  uv.Y,
				  colour.R,
				  colour.G,
				  colour.B,
				  whole ? from.Alphas[vertex] : 0.0f})
				out.WriteFloat(word);
		}
		out.WriteUInt32(static_cast<uint32_t>(from.Indices.size()));
		for (const uint32_t index : from.Indices)
			out.WriteUInt32(index);
		out.WriteString(engine::scene::EditablePackingFormatName(from.Packing.Format));
		out.WriteUInt8(from.Packing.Attributes);
		out.WriteFloat(from.Packing.Minimum);
		out.WriteFloat(from.Packing.Maximum);
		out.WriteUInt32(from.Packing.Revision);
		out.WriteUInt32(from.Revision);
		out.WriteUInt32(static_cast<uint32_t>(from.Joints.size()));
		for (size_t vertex = 0; vertex < from.Joints.size(); vertex++) {
			for (const uint16_t joint : from.Joints[vertex])
				out.WriteUInt16(joint);
			for (const float weight : from.Weights[vertex])
				out.WriteFloat(weight);
		}
		for (const auto &channel : from.Attributes) {
			out.WriteUInt32(static_cast<uint32_t>(channel.size()));
			for (const auto &value : channel)
				for (const float component : value)
					out.WriteFloat(component);
		}
		out.WriteUInt32(static_cast<uint32_t>(from.Welds.size()));
		for (const uint32_t weld : from.Welds)
			out.WriteUInt32(weld);
		return out.TakeBytes();
	};

	engine::core::ByteWriter row;
	type.Write(row, &mesh, 1);
	const std::vector<std::byte> written = row.TakeBytes();
	REQUIRE(std::ranges::equal(written, words(mesh)));

	EditableMesh back;
	engine::core::ByteReader reader(written);
	type.Read(reader, &back, 1);
	REQUIRE_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	CHECK(words(back) == written);

	// A collision cell's mesh holds positions alone.
	EditableMesh bare;
	bare.Positions.assign(300, Vector3{1.0f, 2.0f, 3.0f});
	bare.Indices = {0, 299, 7};
	type.Write(row, &bare, 1);
	CHECK(std::ranges::equal(row.Bytes(), words(bare)));

	// An index or a weld past the last vertex is a corrupt row.
	for (const bool weld : {false, true}) {
		EditableMesh wrong = mesh;
		(weld ? wrong.Welds : wrong.Indices).Edit().back() = VERTICES;
		engine::core::ByteWriter bytes;
		type.Write(bytes, &wrong, 1);
		engine::core::ByteReader hostile(bytes.Bytes());
		type.Read(hostile, &back, 1);
		CHECK(hostile.Failed());
	}
}

TEST_CASE("worlds that commit one prepared mesh hold it once, each its own row", "[scene][editablemesh]") {
	Store first("editablemesh.shared-first"), second("editablemesh.shared-second");
	const Entity one = MakeEditableMesh(first), other = MakeEditableMesh(second);
	const engine::scene::PreparedEditableMesh prepared = PrepareEditableMesh(BatchTriangle(2.0f));
	REQUIRE(engine::scene::CommitEditableMesh(first, one, prepared, 0) == EditableMeshCommit::Applied);
	REQUIRE(engine::scene::CommitEditableMesh(second, other, prepared, 0) == EditableMeshCommit::Applied);
	const EditableMesh &left = *first.Get<EditableMesh>(one), &right = *second.Get<EditableMesh>(other);
	CHECK(left.Positions.SharesWith(right.Positions));
	CHECK(left.Colours.SharesWith(right.Colours));
	CHECK(left.Indices.SharesWith(right.Indices));

	// Every way to edit a mesh in place leaves the other world's as it was.
	const EditableMesh before = right;
	const std::array<float, 9> stream{9, 8, 7, 6, 5, 4, 3, 2, 1};
	REQUIRE(SetVertexPosition(first, one, 0, {5.0f, 6.0f, 7.0f}));
	REQUIRE(SetVertexNormal(first, one, 1, {1.0f, 0.0f, 0.0f}));
	REQUIRE(SetVertexUV(first, one, 2, {0.25f, 0.75f}));
	REQUIRE(SetVertexColor(first, one, 0, {0.5f, 0.5f, 0.5f}, 0.5f));
	REQUIRE(
		engine::scene::SetEditableVertexStream(
			first, one, engine::scene::EditableVertexStream::Position, std::as_bytes(std::span(stream)), 0, {}
		)
	);
	REQUIRE(AddVertex(first, one, {}, {}, {}).has_value());
	REQUIRE(AddTriangle(first, one, 0, 1, 3).has_value());
	REQUIRE(RemoveTriangle(first, one, 0));
	CHECK(left.Positions[0] == Vector3{9.0f, 8.0f, 7.0f});
	CHECK(left.Positions.size() == 4);
	CHECK(left.Indices == std::vector<uint32_t>{0, 1, 3});
	CHECK(right.Positions == before.Positions);
	CHECK(right.Normals == before.Normals);
	CHECK(right.UVs == before.UVs);
	CHECK(right.Colours == before.Colours);
	CHECK(right.Alphas == before.Alphas);
	CHECK(right.Indices == before.Indices);
	CHECK(right.Positions.SharesWith(prepared.Geometry.Positions));
	REQUIRE(ClearEditableMesh(second, other));
	CHECK(right.Positions.empty());
	CHECK(prepared.Geometry.Positions == before.Positions);
}

TEST_CASE("a mesh row makes no room for more than it holds", "[scene][editablemesh][hostile]") {
	Store store("editablemesh.hostile-row");
	const Entity mesh = MakeEditableMesh(store);
	REQUIRE(ReplaceEditableMesh(store, mesh, BatchTriangle(2.0f)) == EditableMeshCommit::Applied);
	const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<EditableMesh>());
	engine::core::ByteWriter writer;
	type.Write(writer, store.Get<EditableMesh>(mesh), 1);

	const auto read = [&](std::vector<std::byte> row, EditableMesh &out) {
		engine::core::ByteReader reader(row);
		type.Read(reader, &out, 1);
		return !reader.Failed();
	};
	const std::vector<std::byte> sent = writer.TakeBytes();
	EditableMesh whole;
	REQUIRE(read(sent, whole));
	CHECK(whole.Positions == store.Get<EditableMesh>(mesh)->Positions);
	CHECK(whole.Indices == store.Get<EditableMesh>(mesh)->Indices);

	// Three vertices of twelve numbers stand between the two counts.
	constexpr size_t INDEX_COUNT_AT = 4 + 3 * 48;
	for (const size_t at : {size_t{0}, INDEX_COUNT_AT}) {
		std::vector<std::byte> row = sent;
		engine::core::ByteWriter count;
		count.WriteUInt32(1u << 20);
		std::ranges::copy(count.Bytes(), row.begin() + static_cast<std::ptrdiff_t>(at));
		EditableMesh out;
		CHECK_FALSE(read(row, out));
		CHECK(out.Positions.Read().capacity() <= 3);
		CHECK(out.Indices.Read().capacity() <= 3);
	}
}

namespace {
	// A zstd frame header declaring `size` content bytes, with no blocks
	// after it, so the declared size is all a reader can learn from it.
	std::vector<std::byte> FrameDeclaring(uint64_t size) {
		engine::core::ByteWriter writer;
		writer.WriteUInt32(0xFD2FB528u);
		// Single segment, eight-byte content size field.
		writer.WriteUInt8(0xE0);
		writer.WriteUInt64(size);
		return writer.TakeBytes();
	}
}

TEST_CASE(
	"saved geometry loads the raw form and refuses a corrupt or oversized packed one", "[scene][editablemesh]"
) {
	Store store("editablemesh.saved-forms");
	const Entity mesh = MakeEditableMesh(store);
	REQUIRE(ReplaceEditableMesh(store, mesh, BatchTriangle(2.0f)) == EditableMeshCommit::Applied);
	std::string saved;
	REQUIRE(store.GetProperty(mesh, Name("Geometry"), &saved, sizeof(saved)));
	CHECK(saved.starts_with("atomic-mesh-2:"));

	// The raw form files written before the packed one still carry: one
	// triangle, positions only.
	engine::core::ByteWriter raw;
	raw.WriteUInt32(3);
	raw.WriteUInt32(3);
	raw.WriteUInt8(0);
	for (const float component : {0.0f, 5.0f, 0.0f, 1.0f, 5.0f, 0.0f, 0.0f, 5.0f, 1.0f})
		raw.WriteFloat(component);
	for (const uint32_t index : {0u, 2u, 1u})
		raw.WriteUInt32(index);
	const Entity old = MakeEditableMesh(store);
	std::string text = "atomic-mesh-1:" + engine::core::EncodeBase64(raw.Bytes());
	REQUIRE(store.SetProperty(old, Name("Geometry"), &text, sizeof(text)));
	REQUIRE(store.Get<EditableMesh>(old) != nullptr);
	CHECK(store.Get<EditableMesh>(old)->Positions[2] == Vector3{0, 5, 1});
	CHECK(store.Get<EditableMesh>(old)->Indices == std::vector<uint32_t>{0, 2, 1});

	// Every refusal leaves the mesh it was written to as it was.
	const auto refused = [&](std::string hostile) {
		CHECK_FALSE(store.SetProperty(mesh, Name("Geometry"), &hostile, sizeof(hostile)));
		CHECK(store.Get<EditableMesh>(mesh)->Positions[0] == Vector3{0, 2, 0});
	};
	refused("atomic-mesh-3:" + saved.substr(14));
	refused("atomic-mesh-2:not base64!");
	refused("atomic-mesh-2:" + engine::core::EncodeBase64(raw.Bytes()));
	// A declared size above the largest mesh is refused before it is allocated.
	refused("atomic-mesh-2:" + engine::core::EncodeBase64(FrameDeclaring(uint64_t(1) << 40)));
	// A plausible size with no blocks behind it fails to decompress.
	refused("atomic-mesh-2:" + engine::core::EncodeBase64(FrameDeclaring(raw.Bytes().size())));
	// A frame that does not declare its size.
	engine::core::ByteWriter unsized;
	unsized.WriteUInt32(0xFD2FB528u);
	unsized.WriteUInt8(0x00);
	unsized.WriteUInt8(0x00);
	refused("atomic-mesh-2:" + engine::core::EncodeBase64(unsized.Bytes()));
}
