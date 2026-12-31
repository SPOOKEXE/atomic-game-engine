// Soft bodies over a real world: a soft copy of a mesh settles near its Mesh
// and holds its volume, a part pressed into it dents it, a softer layer gives
// way more, poking moves it, a hard enough poke tears it open and Mend closes
// it, a vertex can be pinned and dragged, a reset puts it back, and only a
// presenting step draws it and applies PreviewMode.

#include "HeavyCloth.hpp"

#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/PosedMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

TEST_SUITE_ID("engine.deform.softbody")
TEST_DEPENDS("engine.deform.particles")

using namespace engine;
using Catch::Approx;
using core::Vector3;

namespace {
	// A closed octahedron of radius 1 on a MeshPart at (0, 5, 0), and a soft
	// body made of it with no gravity.
	struct World {
		ecs::Store Store{"soft"};
		ecs::Entity Part, Body;

		World() {
			scene::EnsureClassTree();
			scene::RegisterSceneClasses();
			const ecs::Entity mesh = Store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
			scene::EditableMeshGeometry geometry;
			geometry.Positions = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
			geometry.Normals = geometry.Positions;
			geometry.UVs.assign(6, core::Vector2());
			geometry.Colours.assign(6, core::Color3(1, 1, 1));
			geometry.Alphas.assign(6, 1.0f);
			geometry.Indices = {0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5};
			REQUIRE(scene::ReplaceEditableMesh(Store, mesh, geometry) == scene::EditableMeshCommit::Applied);
			Part = Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
			Store.GetMutable<scene::Visual>(Part)->Mesh = scene::EditableMeshContentName(Store, mesh);
			Store.GetMutable<scene::Transform>(Part)->Frame = core::CFrame(Vector3(0, 5, 0));
			Store.GetMutable<scene::Bounds>(Part)->HalfExtent = Vector3(1, 1, 1);
			// The source part itself must not shove its own soft copy.
			Store.GetMutable<scene::Collider>(Part)->Trigger = true;
			Body = engine::deform::test::MakeHeavy(Store, scene::SoftBodyClass());
			auto *body = Store.GetMutable<scene::SoftBody>(Body);
			body->Mesh = Part;
			body->Gravity = Vector3();
		}

		void Run(int ticks, bool present = false) {
			for (int i = 0; i < ticks; ++i)
				deform::StepSoftBodies(Store, 1.0f / 60.0f, present);
		}

		float MaxGive() {
			const auto give = deform::Displacements(Store, Body);
			REQUIRE(give);
			return *std::max_element(give->begin(), give->end());
		}
	};
}

TEST_CASE("an undisturbed soft body rests on its mesh", "[deform]") {
	World world;
	world.Run(60);
	const auto vertices = deform::DeformedVertices(world.Store, world.Body);
	REQUIRE(vertices);
	CHECK(vertices->size() == 6);
	CHECK(world.MaxGive() < 1e-3f);
}

TEST_CASE("a part pressed into a soft body dents it and it springs back", "[deform]") {
	World world;
	world.Run(1);
	const ecs::Entity press = world.Store.CreateInstance(scene::PartClass());
	world.Store.GetMutable<scene::Transform>(press)->Frame = core::CFrame(Vector3(1.2f, 5, 0));
	world.Store.GetMutable<scene::Bounds>(press)->HalfExtent = Vector3(0.5f, 0.5f, 0.5f);
	world.Store.GetMutable<scene::Collider>(press)->Extent = Vector3(0.5f, 0.5f, 0.5f);
	world.Run(30);
	CHECK(world.MaxGive() > 0.2f);
	world.Store.Destroy(press);
	world.Run(240);
	CHECK(world.MaxGive() < 0.05f);
}

TEST_CASE("a softer layer gives way further to the same push", "[deform]") {
	auto give = [](float softness) {
		World world;
		const ecs::Entity layer = world.Store.CreateInstance(scene::SoftBodyLayerClass());
		world.Store.SetParent(layer, world.Body);
		auto *row = world.Store.GetMutable<scene::SoftBodyLayer>(layer);
		row->Center = Vector3(1, 0, 0);
		row->Radius = 1.0f;
		row->Softness = softness;
		world.Run(1);
		deform::Poke(world.Store, world.Body, Vector3(1, 5, 0), 0.5f, Vector3(-10, 0, 0));
		world.Run(5);
		return world.MaxGive();
	};
	CHECK(give(0.9f) > give(0.0f));
}

TEST_CASE("only a presenting step draws the body and hides its rest mesh", "[deform]") {
	World world;
	world.Run(1);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Body)->Positions.empty());
	world.Run(1, true);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Body)->Positions.size() == 6);
	CHECK(world.Store.Get<scene::LocalTransparency>(world.Part)->Value == 1.0f);
	world.Store.GetMutable<scene::SoftBody>(world.Body)->PreviewMode = scene::SoftBodyPreview::Both;
	world.Run(1, true);
	CHECK(world.Store.Get<scene::LocalTransparency>(world.Part)->Value == Approx(0.75f));
}

TEST_CASE("a poke past TearStretch tears edges and stops drawing their triangles", "[deform]") {
	auto drawn = [](float tear) {
		World world;
		auto *body = world.Store.GetMutable<scene::SoftBody>(world.Body);
		body->TearStretch = tear;
		// Jelly, so the edges give before they pull the tip back.
		body->Stiffness = 0.0f;
		body->Pressure = 0.0f;
		world.Run(1, true);
		// Fling one tip straight out, far faster than the edges can follow.
		deform::Poke(world.Store, world.Body, Vector3(1, 5, 0), 0.5f, Vector3(4000, 0, 0));
		world.Run(20, true);
		return world.Store.Get<scene::EditableMesh>(world.Body)->Indices.size() / 3;
	};
	CHECK(drawn(0.0f) == 8);
	CHECK(drawn(1.3f) < 8);
}

TEST_CASE("a torn soft body mends, a pinned vertex is dragged, and a reset rebuilds it", "[deform]") {
	World world;
	auto *body = world.Store.GetMutable<scene::SoftBody>(world.Body);
	body->TearStretch = 1.3f;
	body->Stiffness = 0.0f;
	body->Pressure = 0.0f;
	world.Run(1, true);
	CHECK(deform::VolumeRatio(world.Store, world.Body).value() == Approx(1).margin(1e-3));

	// The +X tip is vertex 0.
	const auto nearest = deform::FindNearestVertex(world.Store, world.Body, Vector3(1.2f, 5, 0));
	REQUIRE(nearest);
	CHECK(nearest->Vertex == 0);
	REQUIRE(deform::PinVertex(world.Store, world.Body, 0, true));
	REQUIRE(deform::PlaceVertex(world.Store, world.Body, 0, Vector3(6, 5, 0)));
	world.Run(10, true);
	CHECK((*deform::DeformedVertices(world.Store, world.Body))[0].X == Approx(6).margin(1e-4));
	CHECK(deform::TornEdges(world.Store, world.Body) > 0);
	CHECK(deform::VolumeRatio(world.Store, world.Body).value() != Approx(1).margin(1e-2));

	REQUIRE(deform::PinVertex(world.Store, world.Body, 0, false));
	CHECK(deform::MendSoftBody(world.Store, world.Body) > 0);
	CHECK(deform::TornEdges(world.Store, world.Body) == 0);

	REQUIRE(deform::ResetSoftBody(world.Store, world.Body));
	world.Run(1, true);
	CHECK(world.MaxGive() < 1e-3f);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Body)->Indices.size() == 24);
}

TEST_CASE("in place, a soft body dents its Mesh's own EditableMesh and gives the shape back", "[deform]") {
	World world;
	auto *body = world.Store.GetMutable<scene::SoftBody>(world.Body);
	body->DeformInPlace = true;
	body->KeepVolume = false;
	// The EditableMesh the part draws.
	ecs::Entity editable = ecs::NULL_ENTITY;
	world.Store.Query<const scene::EditableMesh>().Each([&](ecs::Entity e, const scene::EditableMesh &) {
		if (e != world.Body) editable = e;
	});
	REQUIRE(editable != ecs::NULL_ENTITY);
	const std::vector<Vector3> original = world.Store.Get<scene::EditableMesh>(editable)->Positions;
	world.Run(2, true);
	CHECK(world.Store.Get<scene::EditableMeshFit>(editable) != nullptr);

	const ecs::Entity press = world.Store.CreateInstance(scene::PartClass());
	world.Store.GetMutable<scene::Transform>(press)->Frame = core::CFrame(Vector3(1.2f, 5, 0));
	world.Store.GetMutable<scene::Bounds>(press)->HalfExtent = Vector3(0.5f, 0.5f, 0.5f);
	world.Store.GetMutable<scene::Collider>(press)->Extent = Vector3(0.5f, 0.5f, 0.5f);
	world.Run(30, true);
	const auto &dented = world.Store.Get<scene::EditableMesh>(editable)->Positions;
	// The +X tip is pushed in, in the mesh's own positions.
	CHECK(dented[0].X < original[0].X - 0.1f);
	// Nothing drawn by the body itself.
	CHECK(world.Store.Get<scene::EditableMesh>(world.Body)->Positions.empty());

	world.Store.Destroy(world.Body);
	world.Run(1, true);
	CHECK(world.Store.Get<scene::EditableMesh>(editable)->Positions == original);
	CHECK(world.Store.Get<scene::EditableMeshFit>(editable) == nullptr);
}

TEST_CASE("in place, the particles of a body are moved and look as if drawn anew", "[deform]") {
	World moved, built;
	for (World *world : {&moved, &built}) {
		auto *body = world->Store.GetMutable<scene::SoftBody>(world->Body);
		body->DeformInPlace = true;
		body->ShowParticles = true;
	}
	const uint32_t *triangles = nullptr;
	for (int tick = 0; tick < 12; ++tick) {
		if (tick == 2)
			for (World *world : {&moved, &built})
				deform::Poke(world->Store, world->Body, Vector3(1, 5, 0), 0.5f, Vector3(-30, 0, 0));
		moved.Run(1, true);
		built.Run(1, tick == 11);
		const auto &held = moved.Store.Get<scene::EditableMesh>(moved.Body)->Indices.Read();
		if (tick == 0) triangles = held.data();
		CHECK(held.data() == triangles);
	}
	const auto &left = *moved.Store.Get<scene::EditableMesh>(moved.Body);
	const auto &right = *built.Store.Get<scene::EditableMesh>(built.Body);
	REQUIRE_FALSE(left.Positions.empty());
	CHECK(left.Positions == right.Positions);
	CHECK(left.Normals == right.Normals);
	CHECK(left.Indices == right.Indices);
	CHECK(
		moved.Store.Get<scene::Bounds>(moved.Body)->HalfExtent ==
		built.Store.Get<scene::Bounds>(built.Body)->HalfExtent
	);

	// Drawn as a copy again, it is no longer only its particles.
	moved.Store.GetMutable<scene::SoftBody>(moved.Body)->DeformInPlace = false;
	moved.Run(1, true);
	const size_t copy = moved.Store.Get<scene::EditableMesh>(moved.Body)->Positions.size();
	CHECK(copy > right.Positions.size());
}

TEST_CASE("turning DeformInPlace off writes the rest shape back", "[deform]") {
	World world;
	world.Store.GetMutable<scene::SoftBody>(world.Body)->DeformInPlace = true;
	ecs::Entity editable = ecs::NULL_ENTITY;
	world.Store.Query<const scene::EditableMesh>().Each([&](ecs::Entity e, const scene::EditableMesh &) {
		if (e != world.Body) editable = e;
	});
	const std::vector<Vector3> original = world.Store.Get<scene::EditableMesh>(editable)->Positions;
	world.Run(1, true);
	deform::Poke(world.Store, world.Body, Vector3(1, 5, 0), 0.5f, Vector3(-30, 0, 0));
	world.Run(3, true);
	CHECK(world.Store.Get<scene::EditableMesh>(editable)->Positions != original);
	world.Store.GetMutable<scene::SoftBody>(world.Body)->DeformInPlace = false;
	world.Run(1, true);
	CHECK(world.Store.Get<scene::EditableMesh>(editable)->Positions == original);
}

TEST_CASE("in place on a skinned mesh, a turned bone leaves the rest positions alone", "[deform]") {
	ecs::Store store("soft.skinned");
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry geometry;
	geometry.Positions = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
	geometry.Normals = geometry.Positions;
	geometry.UVs.assign(6, core::Vector2());
	geometry.Colours.assign(6, core::Color3(1, 1, 1));
	geometry.Alphas.assign(6, 1.0f);
	geometry.Indices = {0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5};
	geometry.Joints.assign(6, scene::EditableJoints{0, 0, 0, 0});
	geometry.Weights.assign(6, scene::EditableWeights{1, 0, 0, 0});
	REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, mesh);
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 5, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(2, 2, 2);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	store.Set<scene::Skeleton>(part, scene::Skeleton{core::Name("rig"), 1});
	const ecs::Entity bone = store.CreateInstance(scene::BoneClass());
	store.SetParent(bone, part);
	const ecs::Entity soft = engine::deform::test::MakeHeavy(store, scene::SoftBodyClass());
	auto *row = store.GetMutable<scene::SoftBody>(soft);
	row->Mesh = part;
	row->Gravity = Vector3();
	row->ShapeRetention = 1.0f;
	row->DeformInPlace = true;
	row->KeepVolume = false;
	auto run = [&](int ticks) {
		for (int i = 0; i < ticks; ++i)
			deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	};
	run(2);
	// A quarter turn and a lift: every vertex is pinned to its posed rest
	// place, so the written local positions must come back to the rest ones.
	store.GetMutable<scene::Bone>(bone)->Transform =
		core::CFrame(Vector3(0, 1, 0)) * core::CFrame::Angles(0, 0, 1.5707963f);
	run(3);
	const auto &written = store.Get<scene::EditableMesh>(mesh)->Positions;
	for (size_t v = 0; v < written.size(); ++v) {
		CHECK(written[v].X == Approx(geometry.Positions[v].X).margin(1e-3));
		CHECK(written[v].Y == Approx(geometry.Positions[v].Y).margin(1e-3));
		CHECK(written[v].Z == Approx(geometry.Positions[v].Z).margin(1e-3));
	}
	// And a vertex pulled out along world +X lands, once posed, where it was pulled.
	row = store.GetMutable<scene::SoftBody>(soft);
	row->ShapeRetention = 0.0f;
	run(1);
	const auto deformedBefore = deform::DeformedVertices(store, soft);
	REQUIRE(deformedBefore);
	REQUIRE(deform::PinVertex(store, soft, 4, true));
	const Vector3 target = (*deformedBefore)[4] + Vector3(0.5f, 0, 0);
	REQUIRE(deform::PlaceVertex(store, soft, 4, target));
	run(1);
	std::vector<Vector3> posed;
	REQUIRE(scene::PoseMesh(store, part, posed));
	CHECK(posed[4].X == Approx(target.X).margin(1e-3));
	CHECK(posed[4].Y == Approx(target.Y).margin(1e-3));
	CHECK(posed[4].Z == Approx(target.Z).margin(1e-3));
}

TEST_CASE("a MeshSoftBody under a plain part draws a split copy of the cube and dents", "[deform]") {
	ecs::Store store("meshsoft.part");
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const ecs::Entity part = store.CreateInstance(scene::PartClass());
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 5, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(1, 1, 1);
	store.GetMutable<scene::Visual>(part)->Tint = core::Color3(0.2f, 0.4f, 0.9f);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	const ecs::Entity soft = store.CreateInstance(scene::MeshSoftBodyClass());
	store.SetParent(soft, part);
	store.GetMutable<scene::MeshSoftBody>(soft)->Recovery = 0.05f;
	auto run = [&](int ticks) {
		for (int i = 0; i < ticks; ++i)
			deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	};
	run(2);
	const auto *drawn = store.Get<scene::EditableMesh>(soft);
	// Twelve triangles split in four twice.
	CHECK(drawn->Indices.size() == 12 * 16 * 3);
	CHECK(store.Get<scene::Visual>(soft)->Tint.B == Approx(0.9f));
	const auto rest = deform::DeformedVertices(store, soft);
	REQUIRE(rest);

	const ecs::Entity press = store.CreateInstance(scene::PartClass());
	store.GetMutable<scene::Transform>(press)->Frame = core::CFrame(Vector3(0, 6.3f, 0));
	store.GetMutable<scene::Bounds>(press)->HalfExtent = Vector3(0.4f, 0.4f, 0.4f);
	store.GetMutable<scene::Collider>(press)->Extent = Vector3(0.4f, 0.4f, 0.4f);
	run(30);
	float lowestTop = 100.0f;
	const auto settled = deform::DeformedVertices(store, soft);
	for (const Vector3 &p : *settled)
		if (std::abs(p.X) < 0.2f && std::abs(p.Z) < 0.2f && p.Y > 5.0f) lowestTop = std::min(lowestTop, p.Y);
	// The top face's middle is pushed below where it was (6).
	CHECK(lowestTop < 5.95f);
}

TEST_CASE("a drawn soft body wears its part's Material on its first frame", "[deform]") {
	ecs::Store store("meshsoft.material");
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const ecs::Entity material = store.CreateInstance(scene::MaterialClass());
	store.GetMutable<scene::MaterialRef>(material)->ColourMap = core::Name("brick");
	const ecs::Entity part = store.CreateInstance(scene::PartClass());
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 5, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(1, 1, 1);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	store.Set(part, scene::MaterialBinding{material});
	const ecs::Entity soft = store.CreateInstance(scene::MeshSoftBodyClass());
	store.SetParent(soft, part);
	const auto worn = [&] { return store.Get<scene::SurfaceAppearance>(soft)->ColourMap; };

	// A server steps and draws nothing, so it resolves nothing it would send.
	deform::StepSoftBodies(store, 1.0f / 60.0f, false);
	CHECK_FALSE(store.Get<scene::SurfaceAppearance>(part)->ColourMap.IsValid());

	deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	CHECK(worn() == core::Name("brick"));
	const uint64_t settled = store.ComponentChangeVersion<scene::SurfaceAppearance>();
	deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	CHECK(store.ComponentChangeVersion<scene::SurfaceAppearance>() == settled);

	store.Remove<scene::MaterialBinding>(part);
	deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	CHECK_FALSE(worn().IsValid());
}

TEST_CASE("a MeshSoftBody under an EditableMesh part deforms it in place and springs back", "[deform]") {
	World world;
	world.Store.Destroy(world.Body);
	const ecs::Entity soft = world.Store.CreateInstance(scene::MeshSoftBodyClass());
	world.Store.SetParent(soft, world.Part);
	auto *mesh = world.Store.GetMutable<scene::MeshSoftBody>(soft);
	mesh->Recovery = 0.3f;
	mesh->KeepVolume = false;
	ecs::Entity editable = ecs::NULL_ENTITY;
	world.Store.Query<const scene::EditableMesh>().Each([&](ecs::Entity e, const scene::EditableMesh &) {
		if (e != soft) editable = e;
	});
	const std::vector<Vector3> original = world.Store.Get<scene::EditableMesh>(editable)->Positions;
	auto run = [&](int ticks) {
		for (int i = 0; i < ticks; ++i)
			deform::StepSoftBodies(world.Store, 1.0f / 60.0f, true);
	};
	run(2);
	deform::Poke(world.Store, soft, Vector3(1, 5, 0), 0.5f, Vector3(-60, 0, 0));
	run(1);
	CHECK(world.Store.Get<scene::EditableMesh>(editable)->Positions[0].X < original[0].X - 0.02f);
	// Nothing drawn by the soft body itself.
	CHECK(world.Store.Get<scene::EditableMesh>(soft)->Positions.empty());
	run(240);
	CHECK(
		world.Store.Get<scene::EditableMesh>(editable)->Positions[0].X == Approx(original[0].X).margin(0.02f)
	);
}

namespace {
	// A flat 9 x 9 sheet in its part's XZ plane, 4 across, on an EditableMesh
	// part at (0, 10, 0), with a MeshCloth under the part and a small pin on
	// each vertex of the row at z = 2.
	struct Sheet {
		ecs::Store Store{"meshcloth"};
		ecs::Entity Mesh, Part, Cloth;

		Sheet() {
			scene::EnsureClassTree();
			scene::RegisterSceneClasses();
			Mesh = Store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
			scene::EditableMeshGeometry geometry;
			for (int y = 0; y < 9; ++y)
				for (int x = 0; x < 9; ++x)
					geometry.Positions.push_back(Vector3(-2 + x * 0.5f, 0, -2 + y * 0.5f));
			for (int y = 0; y < 8; ++y)
				for (int x = 0; x < 8; ++x) {
					const uint32_t a = uint32_t(y * 9 + x);
					geometry.Indices.insert(geometry.Indices.end(), {a, a + 1, a + 9, a + 1, a + 10, a + 9});
				}
			geometry.Normals.assign(81, Vector3(0, 1, 0));
			geometry.UVs.assign(81, core::Vector2());
			geometry.Colours.assign(81, core::Color3(1, 1, 1));
			geometry.Alphas.assign(81, 1.0f);
			REQUIRE(scene::ReplaceEditableMesh(Store, Mesh, geometry) == scene::EditableMeshCommit::Applied);
			Part = Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
			Store.GetMutable<scene::Visual>(Part)->Mesh = scene::EditableMeshContentName(Store, Mesh);
			Store.GetMutable<scene::Transform>(Part)->Frame = core::CFrame(Vector3(0, 10, 0));
			Store.GetMutable<scene::Bounds>(Part)->HalfExtent = Vector3(2, 0.01f, 2);
			Store.GetMutable<scene::Collider>(Part)->Trigger = true;
			Cloth = engine::deform::test::MakeHeavy(Store, scene::MeshClothClass());
			Store.SetParent(Cloth, Part);
			for (int x = 0; x < 9; ++x) {
				const ecs::Entity pin = Store.CreateInstance(scene::ClothPinClass());
				Store.SetParent(pin, Cloth);
				auto *row = Store.GetMutable<scene::ClothPin>(pin);
				row->Center = Vector3(-2 + x * 0.5f, 0, 2);
				row->Radius = 0.1f;
			}
		}

		void Run(int ticks) {
			for (int i = 0; i < ticks; ++i)
				deform::StepSoftBodies(Store, 1.0f / 60.0f, true);
		}

		// Steps the cloth with each solver in turn (a case that calls this
		// runs once under each).
		scene::ClothSolver EachSolver() {
			const scene::ClothSolver solver = GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
			Store.GetMutable<scene::MeshCloth>(Cloth)->Solver = solver;
			return solver;
		}
	};
}

TEST_CASE("a MeshCloth hangs from its pins and they follow the part", "[deform]") {
	Sheet sheet;
	sheet.EachSolver();
	const std::vector<Vector3> rest = sheet.Store.Get<scene::EditableMesh>(sheet.Mesh)->Positions;
	sheet.Run(90);
	const auto hung = deform::DeformedVertices(sheet.Store, sheet.Cloth);
	REQUIRE(hung);
	// The pinned row stays at y = 10; the far edge swings down below it.
	CHECK((*hung)[8 * 9 + 4].Y == Approx(10).margin(1e-3));
	CHECK((*hung)[4].Y < 8.0f);
	// And it is written into the mesh's own positions.
	CHECK(sheet.Store.Get<scene::EditableMesh>(sheet.Mesh)->Positions[4].Y < rest[4].Y - 1.0f);

	sheet.Store.GetMutable<scene::Transform>(sheet.Part)->Frame = core::CFrame(Vector3(3, 10, 0));
	sheet.Run(1);
	CHECK((*deform::DeformedVertices(sheet.Store, sheet.Cloth))[8 * 9 + 4].X == Approx(3).margin(1e-3));
}

TEST_CASE("a MeshCloth with no pins falls, and on a primitive draws a split copy", "[deform]") {
	ecs::Store store("meshcloth.part");
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const ecs::Entity part = store.CreateInstance(scene::PartClass());
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 5, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(1, 1, 1);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	const ecs::Entity cloth = engine::deform::test::MakeHeavy(store, scene::MeshClothClass());
	store.SetParent(cloth, part);
	store.GetMutable<scene::MeshCloth>(cloth)->Resolution = 1;
	for (int i = 0; i < 30; ++i)
		deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	CHECK(store.Get<scene::EditableMesh>(cloth)->Indices.size() == 12 * 4 * 3);
	float highest = -100.0f;
	const auto settled = deform::DeformedVertices(store, cloth);
	for (const Vector3 &p : *settled)
		highest = std::max(highest, p.Y);
	CHECK(highest < 5.5f);
}

TEST_CASE("a SoftTissue region lags behind its bone and settles, the rest follows", "[deform]") {
	ecs::Store store("tissue");
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry geometry;
	geometry.Positions = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
	geometry.Normals = geometry.Positions;
	geometry.UVs.assign(6, core::Vector2());
	geometry.Colours.assign(6, core::Color3(1, 1, 1));
	geometry.Alphas.assign(6, 1.0f);
	geometry.Indices = {0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5};
	geometry.Joints.assign(6, scene::EditableJoints{0, 0, 0, 0});
	geometry.Weights.assign(6, scene::EditableWeights{1, 0, 0, 0});
	REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, mesh);
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(1, 1, 1);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	store.Set<scene::Skeleton>(part, scene::Skeleton{core::Name("rig"), 1});
	const ecs::Entity bone = store.CreateInstance(scene::BoneClass());
	store.SetParent(bone, part);
	const ecs::Entity tissue = engine::deform::test::MakeHeavy(store, scene::SoftTissueClass());
	store.SetParent(tissue, part);
	store.GetMutable<scene::SoftTissue>(tissue)->Gravity = Vector3();
	const ecs::Entity region = store.CreateInstance(scene::SoftTissueRegionClass());
	store.SetParent(region, tissue);
	auto *row = store.GetMutable<scene::SoftTissueRegion>(region);
	row->Center = Vector3(1, 0, 0);
	row->Radius = 0.6f;
	row->Softness = 0.95f;
	auto run = [&](int ticks) {
		for (int i = 0; i < ticks; ++i)
			deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	};
	run(2);
	// The bone jumps up by 2: the posed shape is there at once.
	store.GetMutable<scene::Bone>(bone)->Transform = core::CFrame(Vector3(0, 2, 0));
	run(1);
	const auto give = deform::Displacements(store, tissue);
	REQUIRE(give);
	// The +X tip (in the region) lags far more than the -X tip (outside it).
	CHECK((*give)[0] > (*give)[1] * 2.0f);
	CHECK((*give)[0] > 0.3f);
	run(300);
	CHECK((*deform::Displacements(store, tissue))[0] < 0.05f);
}

TEST_CASE("a MeshCloth with a Body drapes over that body's surface instead of falling through", "[deform]") {
	Sheet sheet;
	sheet.EachSolver();
	// No pins: the sheet falls.
	std::vector<ecs::Entity> pins;
	sheet.Store.EachChild(sheet.Cloth, [&](ecs::Entity e) { pins.push_back(e); });
	for (const ecs::Entity pin : pins)
		sheet.Store.Destroy(pin);
	// A ball of radius 1.5 under the sheet's middle, colliding by nothing but its surface.
	const ecs::Entity ball = sheet.Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	sheet.Store.GetMutable<scene::Visual>(ball)->Mesh = core::Name("engine.Sphere");
	sheet.Store.GetMutable<scene::Transform>(ball)->Frame = core::CFrame(Vector3(0, 7, 0));
	sheet.Store.GetMutable<scene::Bounds>(ball)->HalfExtent = Vector3(1.5f, 1.5f, 1.5f);
	sheet.Store.GetMutable<scene::Collider>(ball)->Trigger = true;
	sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth)->Body = ball;
	// Cloth on skin grips: full friction, so the centred sheet stays put.
	sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth)->Friction = 1.0f;
	sheet.Run(120);
	const auto draped = deform::DeformedVertices(sheet.Store, sheet.Cloth);
	REQUIRE(draped);
	// The middle vertex rests on the ball's top (8.5), not through it.
	CHECK((*draped)[4 * 9 + 4].Y > 8.3f);
	// The corners hang down past it.
	CHECK((*draped)[0].Y < 8.0f);
}

TEST_CASE(
	"an in-place body takes a mesh rewritten elsewhere as its new rest, and leaves it on removal", "[deform]"
) {
	World world;
	world.Store.GetMutable<scene::SoftBody>(world.Body)->DeformInPlace = true;
	ecs::Entity editable = ecs::NULL_ENTITY;
	world.Store.Query<const scene::EditableMesh>().Each([&](ecs::Entity e, const scene::EditableMesh &) {
		if (e != world.Body) editable = e;
	});
	world.Run(3, true);
	// A new shape written by someone else: twice as wide along X.
	std::vector<Vector3> wide = world.Store.Get<scene::EditableMesh>(editable)->Positions;
	for (Vector3 &p : wide)
		p.X *= 2.0f;
	REQUIRE(
		scene::SetEditableVertexStream(
			world.Store, editable, scene::EditableVertexStream::Position, std::as_bytes(std::span(wide))
		)
	);
	world.Run(30, true);
	// The body settles on the new shape rather than writing the old one back.
	CHECK(world.Store.Get<scene::EditableMesh>(editable)->Positions[0].X == Approx(2.0f).margin(0.05f));
	// And removing it leaves a mesh someone else just rewrote alone.
	for (Vector3 &p : wide)
		p.Y += 0.5f;
	REQUIRE(
		scene::SetEditableVertexStream(
			world.Store, editable, scene::EditableVertexStream::Position, std::as_bytes(std::span(wide))
		)
	);
	world.Store.Destroy(world.Body);
	world.Run(1, true);
	CHECK(world.Store.Get<scene::EditableMesh>(editable)->Positions == wide);
}

TEST_CASE("a MeshCloth vertex no triangle uses stays with the part", "[deform]") {
	ecs::Store store("meshcloth.stray");
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry geometry;
	// One triangle, and a fourth vertex far off that no triangle names.
	geometry.Positions = {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {5, 5, 5}};
	geometry.Normals.assign(4, Vector3(0, 1, 0));
	geometry.UVs.assign(4, core::Vector2());
	geometry.Colours.assign(4, core::Color3(1, 1, 1));
	geometry.Alphas.assign(4, 1.0f);
	geometry.Indices = {0, 1, 2};
	REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, mesh);
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(2.5f, 2.5f, 2.5f);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	const ecs::Entity cloth = engine::deform::test::MakeHeavy(store, scene::MeshClothClass());
	store.SetParent(cloth, part);
	const auto before = [&] {
		std::vector<Vector3> posed;
		REQUIRE(scene::PoseMesh(store, part, posed));
		return posed[3];
	}();
	for (int i = 0; i < 30; ++i)
		deform::StepSoftBodies(store, 1.0f / 60.0f, false);
	const auto vertices = deform::DeformedVertices(store, cloth);
	REQUIRE(vertices);
	// The triangle falls; the stray vertex holds.
	CHECK((*vertices)[0].Y < before.Y - 6.0f);
	CHECK(std::sqrt(((*vertices)[3] - before).MagnitudeSquared()) < 1e-4f);
}

namespace {
	// The Sheet with no pins over a radius 1.5 ball at `height`, the ball's
	// surface the cloth's Body.
	ecs::Entity Unpinned(Sheet &sheet, float height) {
		std::vector<ecs::Entity> pins;
		sheet.Store.EachChild(sheet.Cloth, [&](ecs::Entity e) { pins.push_back(e); });
		for (const ecs::Entity pin : pins)
			sheet.Store.Destroy(pin);
		const ecs::Entity ball = sheet.Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
		sheet.Store.GetMutable<scene::Visual>(ball)->Mesh = core::Name("engine.Sphere");
		sheet.Store.GetMutable<scene::Transform>(ball)->Frame = core::CFrame(Vector3(0, height, 0));
		sheet.Store.GetMutable<scene::Bounds>(ball)->HalfExtent = Vector3(1.5f, 1.5f, 1.5f);
		sheet.Store.GetMutable<scene::Collider>(ball)->Trigger = true;
		sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth)->Body = ball;
		return ball;
	}
}

TEST_CASE("a MeshCloth particle pushed deep into its Body comes out; one built inside stays", "[deform]") {
	Sheet sheet;
	const scene::ClothSolver solver = sheet.EachSolver();
	Unpinned(sheet, 7.0f);
	auto *row = sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth);
	row->Gravity = Vector3();
	sheet.Run(2);
	// Pushed through the ball's top, well past the thickness.
	const float thickness = row->Thickness;
	REQUIRE(deform::PlaceVertex(sheet.Store, sheet.Cloth, 4 * 9 + 4, Vector3(0, 8.5f - 2.0f * thickness, 0)));
	REQUIRE(deform::PlaceVertex(sheet.Store, sheet.Cloth, 4 * 9 + 3, Vector3(-0.2f, 7.5f, 0)));
	sheet.Run(1);
	const auto lifted = deform::DeformedVertices(sheet.Store, sheet.Cloth);
	REQUIRE(lifted);
	CHECK(std::sqrt(((*lifted)[4 * 9 + 4] - Vector3(0, 7, 0)).MagnitudeSquared()) >= 1.5f - 0.01f);
	CHECK(std::sqrt(((*lifted)[4 * 9 + 3] - Vector3(0, 7, 0)).MagnitudeSquared()) >= 1.5f - 0.01f);

	// A sheet built through the middle of the ball: what started inside it
	// was sewn there and stays.
	Sheet through;
	through.Store.GetMutable<scene::MeshCloth>(through.Cloth)->Solver = solver;
	Unpinned(through, 10.0f);
	through.Store.GetMutable<scene::MeshCloth>(through.Cloth)->Gravity = Vector3();
	through.Run(10);
	const auto sewn = deform::DeformedVertices(through.Store, through.Cloth);
	REQUIRE(sewn);
	CHECK(std::sqrt(((*sewn)[4 * 9 + 4] - Vector3(0, 10, 0)).MagnitudeSquared()) < 0.2f);
}

TEST_CASE("a MeshCloth on its Body stays on a gentle slope and slides off a steep one", "[deform]") {
	// The sheet dropped centred over the ball with a little friction hangs
	// over its crown for good, as a lattice on a bar does.
	Sheet sheet;
	sheet.EachSolver();
	Unpinned(sheet, 7.0f);
	sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth)->Friction = 0.6f;
	sheet.Run(480);
	const auto draped = deform::DeformedVertices(sheet.Store, sheet.Cloth);
	REQUIRE(draped);
	CHECK((*draped)[4 * 9 + 4].Y > 8.4f);
	CHECK(std::abs((*draped)[4 * 9 + 4].X) < 0.3f);
}

TEST_CASE("a MeshCloth meets the DeformColliders of its group in its own model only", "[deform]") {
	// A ball collider of group "Legs" centred under the sheet, under a part
	// in the sheet's own model or in another one.
	auto run = [](bool sameModel) {
		Sheet sheet;
		std::vector<ecs::Entity> pins;
		sheet.Store.EachChild(sheet.Cloth, [&](ecs::Entity e) { pins.push_back(e); });
		for (const ecs::Entity pin : pins)
			sheet.Store.Destroy(pin);
		// Models sit under a root, as under Workspace.
		const ecs::Entity root = sheet.Store.CreateInstance(ecs::Classes::Find(core::Name("Folder")));
		const ecs::Entity model = sheet.Store.CreateInstance(ecs::Classes::Find(core::Name("Model")));
		const ecs::Entity other = sheet.Store.CreateInstance(ecs::Classes::Find(core::Name("Model")));
		sheet.Store.SetParent(model, root);
		sheet.Store.SetParent(other, root);
		sheet.Store.SetParent(sheet.Part, model);
		const ecs::Entity holder = sheet.Store.CreateInstance(ecs::Classes::Find(core::Name("Part")));
		sheet.Store.GetMutable<scene::Transform>(holder)->Frame = core::CFrame(Vector3(0, 8, 0));
		sheet.Store.GetMutable<scene::Collider>(holder)->Trigger = true;
		sheet.Store.SetParent(holder, sameModel ? model : other);
		const ecs::Entity collider = sheet.Store.CreateInstance(scene::DeformColliderClass());
		auto *row = sheet.Store.GetMutable<scene::DeformCollider>(collider);
		row->Shape = scene::DeformColliderShape::Sphere;
		row->Radius = 1.0f;
		row->Group = core::Name("Legs");
		sheet.Store.SetParent(collider, holder);
		sheet.Store.GetMutable<scene::DeformColliderGroup>(sheet.Cloth)->Group = core::Name("Legs");
		sheet.Run(90);
		const auto draped = deform::DeformedVertices(sheet.Store, sheet.Cloth);
		REQUIRE(draped);
		return (*draped)[4 * 9 + 4].Y;
	};
	// Resting on top of its own model's ball (top at 9).
	CHECK(run(true) > 8.9f);
	CHECK(run(false) < 8.0f);
}

namespace {
	// Each MeshCloth vertex in the frame of the sheet's part.
	std::vector<Vector3> InPartFrame(Sheet &sheet) {
		const auto vertices = deform::DeformedVertices(sheet.Store, sheet.Cloth);
		REQUIRE(vertices);
		const core::CFrame frame = sheet.Store.Get<scene::Transform>(sheet.Part)->Frame;
		std::vector<Vector3> out;
		for (const Vector3 &v : *vertices)
			out.push_back(frame.PointToObjectSpace(v));
		return out;
	}

	float Furthest(const std::vector<Vector3> &a, const std::vector<Vector3> &b) {
		float most = 0.0f;
		for (size_t i = 0; i < a.size() && i < b.size(); ++i)
			most = std::max(most, std::sqrt((a[i] - b[i]).MagnitudeSquared()));
		return most;
	}
}

TEST_CASE("with no world inertia a MeshCloth turns with its part and keeps its shape", "[deform]") {
	Sheet sheet;
	sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth)->Gravity = Vector3();
	sheet.Store.GetMutable<scene::DeformInertia>(sheet.Cloth)->WorldInertia = 0.0f;
	sheet.Run(2);
	const std::vector<Vector3> rest = InPartFrame(sheet);
	for (int i = 0; i < 600; ++i) {
		auto *transform = sheet.Store.GetMutable<scene::Transform>(sheet.Part);
		transform->Frame = core::CFrame(Vector3(0, 10, 0)) *
						   core::CFrame::FromAxisAngle(Vector3(0, 1, 0), 3.0f * float(i + 1) / 60.0f);
		sheet.Run(1);
	}
	CHECK(Furthest(InPartFrame(sheet), rest) < 1e-3f);
}

TEST_CASE("a teleport kept carries a MeshCloth along exactly, a felt one drags it", "[deform]") {
	// The same swinging sheet with its part left in place, and jumped 50 studs:
	// kept, it swings on exactly as the one left in place does.
	auto run = [](scene::DeformTeleportMode mode, bool jump) {
		Sheet sheet;
		auto *inertia = sheet.Store.GetMutable<scene::DeformInertia>(sheet.Cloth);
		inertia->TeleportDistance = 10.0f;
		inertia->TeleportMode = mode;
		sheet.Run(30);
		if (jump)
			sheet.Store.GetMutable<scene::Transform>(sheet.Part)->Frame = core::CFrame(Vector3(50, 10, 0));
		sheet.Run(5);
		return InPartFrame(sheet);
	};
	const std::vector<Vector3> stayed = run(scene::DeformTeleportMode::Keep, false);
	CHECK(Furthest(run(scene::DeformTeleportMode::Keep, true), stayed) < 1e-3f);
	CHECK(Furthest(run(scene::DeformTeleportMode::None, true), stayed) > 5.0f);
}

TEST_CASE("a world speed limit carries the motion past it", "[deform]") {
	Sheet sheet;
	sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth)->Gravity = Vector3();
	sheet.Store.GetMutable<scene::DeformInertia>(sheet.Cloth)->WorldSpeedLimit = 2.0f;
	sheet.Run(2);
	// The part runs off at 40 studs a second: the free cloth trails behind
	// it at no more than 2 studs a second, so after a second it is within
	// about 2 studs of where it hung.
	const std::vector<Vector3> rest = InPartFrame(sheet);
	for (int i = 0; i < 60; ++i) {
		sheet.Store.GetMutable<scene::Transform>(sheet.Part)->Frame =
			core::CFrame(Vector3(40.0f * float(i + 1) / 60.0f, 10, 0));
		sheet.Run(1);
	}
	CHECK(Furthest(InPartFrame(sheet), rest) < 2.2f);
}

TEST_CASE("max distance and a backstop hold MeshCloth vertices near their animated places", "[deform]") {
	Sheet sheet;
	auto *limits = sheet.Store.GetMutable<scene::ClothLimits>(sheet.Cloth);
	limits->MaxDistance = 0.5f;
	sheet.Run(120);
	// Gravity would hang the sheet 4 studs down; none goes further than 0.5
	// from where the part puts it.
	const std::vector<Vector3> hung = InPartFrame(sheet);
	Sheet flat;
	flat.Store.GetMutable<scene::MeshCloth>(flat.Cloth)->Enabled = false;
	float most = 0.0f;
	for (size_t v = 0; v < hung.size(); ++v) {
		const int x = int(v % 9), y = int(v / 9);
		const Vector3 place(-2 + x * 0.5f, 0, -2 + y * 0.5f);
		most = std::max(most, std::sqrt((hung[v] - place).MagnitudeSquared()));
	}
	CHECK(most <= 0.5f + 1e-3f);

	// A backstop sphere of radius 1 set 0.1 behind each place (behind is up:
	// the sheet's triangles face down): a vertex put inside its sphere is out
	// of it after one step.
	Sheet backed;
	backed.Store.GetMutable<scene::MeshCloth>(backed.Cloth)->Gravity = Vector3();
	auto *stop = backed.Store.GetMutable<scene::ClothLimits>(backed.Cloth);
	stop->BackstopRadius = 1.0f;
	stop->BackstopDistance = 0.1f;
	backed.Run(2);
	const Vector3 place(0, 10, 0), centre = place + Vector3(0, 1.1f, 0);
	REQUIRE(deform::PlaceVertex(backed.Store, backed.Cloth, 4 * 9 + 4, place + Vector3(0, 0.5f, 0)));
	backed.Run(1);
	const auto after = deform::DeformedVertices(backed.Store, backed.Cloth);
	REQUIRE(after);
	CHECK(std::sqrt(((*after)[4 * 9 + 4] - centre).MagnitudeSquared()) >= 1.0f - 1e-3f);
}

namespace {
	// Two 9 x 9 sheets over one ball, the outer 0.4 above the inner on layer
	// 1 with `mass` and `coupling`. Returns the closest the two sheets' middles
	// came after landing and the mean height of the inner sheet's middle since: the
	// sheets still bounce, so one tick's height says little.
	std::pair<float, float> Layered(
		float mass, float coupling, bool hammock = false, scene::ClothSolver solver = scene::ClothSolver::XPBD
	) {
		Sheet sheet;
		sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth)->Solver = solver;
		// As a hammock, the inner sheet hangs between two pinned rows with the
		// ball far below.
		const ecs::Entity ball = Unpinned(sheet, hammock ? 0.0f : 7.0f);
		if (hammock)
			for (const float z : {-2.0f, 2.0f})
				for (int x = 0; x < 9; ++x) {
					const ecs::Entity pin = sheet.Store.CreateInstance(scene::ClothPinClass());
					sheet.Store.SetParent(pin, sheet.Cloth);
					auto *held = sheet.Store.GetMutable<scene::ClothPin>(pin);
					held->Center = Vector3(-2 + x * 0.5f, 0, z);
					held->Radius = 0.1f;
				}
		auto *inner = sheet.Store.GetMutable<scene::MeshCloth>(sheet.Cloth);
		inner->Friction = 0.8f;
		inner->Thickness = 0.06f;
		inner->Substeps = 12;
		// The outer sheet: the same mesh on a second part 0.4 higher.
		const ecs::Entity part = sheet.Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
		sheet.Store.GetMutable<scene::Visual>(part)->Mesh = sheet.Store.Get<scene::Visual>(sheet.Part)->Mesh;
		sheet.Store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 10.4f, 0));
		sheet.Store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(2, 0.01f, 2);
		sheet.Store.GetMutable<scene::Collider>(part)->Trigger = true;
		const ecs::Entity outer = engine::deform::test::MakeHeavy(sheet.Store, scene::MeshClothClass());
		sheet.Store.SetParent(outer, part);
		auto *row = sheet.Store.GetMutable<scene::MeshCloth>(outer);
		row->Body = ball;
		row->Friction = 0.8f;
		row->Thickness = 0.06f;
		row->Mass = mass;
		row->Solver = solver;
		row->Substeps = 12;
		auto *limits = sheet.Store.GetMutable<scene::ClothLimits>(outer);
		limits->Layer = 1;
		limits->LayerCoupling = coupling;
		float closest = 1e9f, height = 0.0f;
		constexpr int LANDED = 60, TICKS = 240;
		for (int i = 0; i < TICKS; ++i) {
			sheet.Run(1);
			if (i < LANDED) continue;
			const auto a = deform::DeformedVertices(sheet.Store, sheet.Cloth);
			const auto b = deform::DeformedVertices(sheet.Store, outer);
			REQUIRE(a);
			REQUIRE(b);
			closest = std::min(closest, (*b)[4 * 9 + 4].Y - (*a)[4 * 9 + 4].Y);
			height += (*a)[4 * 9 + 4].Y;
		}
		return {closest, height / float(TICKS - LANDED)};
	}
}

TEST_CASE("a MeshCloth outer layer stays off the one under it, and coupling presses it down", "[deform]") {
	// Rests on the inner sheet, kept off by both thicknesses, rather than
	// passing through it onto the ball.
	CHECK(Layered(1.0f, 0.0f).first >= 0.9f * 0.12f);

	const float sagLoose = Layered(4.0f, 0.0f, true).second;
	const float sagCoupled = Layered(4.0f, 1.0f, true).second;
	// The hammock sags further under the weight it now carries. (A springy
	// layer with nothing under it can still let an outer one through between
	// substeps; VBD's offset contact is what closes that.)
	UNSCOPED_INFO("middle loose " << sagLoose << " coupled " << sagCoupled);
	CHECK(sagCoupled < sagLoose - 0.05f);
}

TEST_CASE("under VBD an outer layer never passes through a springy one under it", "[deform][slow]") {
	// An outer sheet on one over a ball rests kept off by both thicknesses.
	CHECK(Layered(1.0f, 0.0f, false, scene::ClothSolver::VBD).first >= 0.9f * 0.12f);
	// A heavy outer sheet landing on a springy hammock pressed down by its
	// coupling: XPBD's one-way push after each substep lets the outer one
	// through between substeps (it ends far below); VBD holds it as contact
	// inside its iterations and it stays on top.
	const float closest = Layered(4.0f, 1.0f, true, scene::ClothSolver::VBD).first;
	UNSCOPED_INFO("closest " << closest);
	CHECK(closest > 0.0f);
}

TEST_CASE("a MeshCloth with a proxy edge simulates fewer particles and draws its mesh on them", "[deform]") {
	// A 33 x 33 sheet (0.125 spacing) reduced to edges of at least 0.5: the
	// drawn mesh is exactly where it was at rest, and hanging it moves every
	// drawn vertex with the proxy.
	ecs::Store store{"proxy"};
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry geometry;
	const int side = 33;
	for (int y = 0; y < side; ++y)
		for (int x = 0; x < side; ++x)
			geometry.Positions.push_back(Vector3(-2 + x * 0.125f, 0, -2 + y * 0.125f));
	for (int y = 0; y + 1 < side; ++y)
		for (int x = 0; x + 1 < side; ++x) {
			const uint32_t a = uint32_t(y * side + x);
			geometry.Indices.insert(
				geometry.Indices.end(),
				{a, a + 1, a + uint32_t(side), a + 1, a + uint32_t(side) + 1, a + uint32_t(side)}
			);
		}
	const size_t count = geometry.Positions.size();
	geometry.Normals.assign(count, Vector3(0, 1, 0));
	geometry.UVs.assign(count, core::Vector2());
	geometry.Colours.assign(count, core::Color3(1, 1, 1));
	geometry.Alphas.assign(count, 1.0f);
	REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, mesh);
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 10, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(2, 0.01f, 2);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	const ecs::Entity cloth = engine::deform::test::MakeHeavy(store, scene::MeshClothClass());
	store.SetParent(cloth, part);
	store.GetMutable<scene::MeshCloth>(cloth)->Gravity = Vector3();
	store.GetMutable<scene::ClothLimits>(cloth)->ProxyEdge = 0.5f;
	const ecs::Entity pin = store.CreateInstance(scene::ClothPinClass());
	store.SetParent(pin, cloth);
	store.GetMutable<scene::ClothPin>(pin)->Center = Vector3(0, 0, 2);
	store.GetMutable<scene::ClothPin>(pin)->Radius = 0.3f;
	deform::StepSoftBodies(store, 1.0f / 60.0f, false);
	// 1089 drawn vertices; edges of 0.5 leave about a sixteenth of them, plus
	// the outline, which is kept.
	const auto particles = deform::ParticleCount(store, cloth);
	REQUIRE(particles);
	CHECK(*particles < 300);
	const auto rest = deform::DeformedVertices(store, cloth);
	REQUIRE(rest);
	float furthest = 0.0f;
	for (size_t v = 0; v < count; ++v)
		furthest = std::max(
			furthest, std::sqrt(((*rest)[v] - (geometry.Positions[v] + Vector3(0, 10, 0))).MagnitudeSquared())
		);
	CHECK(furthest < 1e-4f);
	// Now hang it: no drawn vertex stays put except near the pinned edge.
	store.GetMutable<scene::MeshCloth>(cloth)->Gravity = Vector3(0, -50, 0);
	for (int i = 0; i < 30; ++i)
		deform::StepSoftBodies(store, 1.0f / 60.0f, false);
	const auto hung = deform::DeformedVertices(store, cloth);
	REQUIRE(hung);
	// The far corner from the pin dropped.
	CHECK((*hung)[0].Y < 9.5f);
	// Vertices between proxy particles follow smoothly: neighbours stay close.
	float widest = 0.0f;
	for (int y = 0; y < side; ++y)
		for (int x = 0; x + 1 < side; ++x)
			widest = std::max(
				widest,
				std::sqrt(
					((*hung)[size_t(y * side + x + 1)] - (*hung)[size_t(y * side + x)]).MagnitudeSquared()
				)
			);
	CHECK(widest < 0.25f);
}

TEST_CASE("cloth pinched in a fold of its Body lies on the middle of the fold", "[deform]") {
	// The Body: two unit spheres in one mesh, labelled 1 and 2 in attribute
	// 0's fourth component, closing from 0.4 apart to overlapping 0.1 (a
	// skinning crease). A sheet hangs between them. Pushed out of one sphere a
	// particle would land inside the other and back, each substep; in the
	// crease it lies on the middle instead.
	ecs::Store store{"pinch"};
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	const int columns = 24, rows = 12;
	auto spheres = [&](float gap) {
		std::vector<Vector3> positions;
		for (const float side : {-1.0f, 1.0f})
			for (int r = 0; r <= rows; ++r)
				for (int c = 0; c <= columns; ++c) {
					const float theta = 3.14159265f * float(r) / rows, phi = 6.2831853f * float(c) / columns;
					positions.push_back(
						Vector3(side * (1.0f + gap * 0.5f), 10, 0) +
						Vector3(
							std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)
						)
					);
				}
		return positions;
	};
	scene::EditableMeshGeometry geometry;
	geometry.Positions = spheres(0.4f);
	const uint32_t stride = uint32_t(columns + 1), half = uint32_t((rows + 1) * stride);
	for (uint32_t s = 0; s < 2; ++s)
		for (int r = 0; r < rows; ++r)
			for (int c = 0; c < columns; ++c) {
				const uint32_t a = s * half + uint32_t(r) * stride + uint32_t(c);
				geometry.Indices.insert(
					geometry.Indices.end(), {a, a + stride, a + 1, a + 1, a + stride, a + stride + 1}
				);
			}
	const size_t count = geometry.Positions.size();
	geometry.Normals.assign(count, Vector3(0, 1, 0));
	geometry.UVs.assign(count, core::Vector2());
	geometry.Colours.assign(count, core::Color3(1, 1, 1));
	geometry.Alphas.assign(count, 1.0f);
	geometry.Attributes[0].resize(count);
	for (size_t v = 0; v < count; ++v)
		geometry.Attributes[0][v] = {0, 0, 0, v < half ? 1.0f : 2.0f};
	const ecs::Entity bodyMesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	REQUIRE(scene::ReplaceEditableMesh(store, bodyMesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity body = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(body)->Mesh = scene::EditableMeshContentName(store, bodyMesh);
	store.GetMutable<scene::Collider>(body)->Trigger = true;
	// Fitted unscaled at the box's own centre, so its mesh positions are world
	// positions.
	store.Set(bodyMesh, scene::EditableMeshFit{Vector3(-3, 7, -3), Vector3(3, 13, 3)});
	store.GetMutable<scene::Transform>(body)->Frame = core::CFrame(Vector3(0, 10, 0));
	store.GetMutable<scene::Bounds>(body)->HalfExtent = Vector3(3, 3, 3);

	// A 0.8 square sheet in the YZ plane between the spheres.
	const ecs::Entity sheetMesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry sheet;
	for (int y = 0; y < 9; ++y)
		for (int z = 0; z < 9; ++z)
			sheet.Positions.push_back(Vector3(0, -0.4f + y * 0.1f, -0.4f + z * 0.1f));
	for (int y = 0; y < 8; ++y)
		for (int z = 0; z < 8; ++z) {
			const uint32_t a = uint32_t(y * 9 + z);
			sheet.Indices.insert(sheet.Indices.end(), {a, a + 1, a + 9, a + 1, a + 10, a + 9});
		}
	sheet.Normals.assign(81, Vector3(1, 0, 0));
	sheet.UVs.assign(81, core::Vector2());
	sheet.Colours.assign(81, core::Color3(1, 1, 1));
	sheet.Alphas.assign(81, 1.0f);
	REQUIRE(scene::ReplaceEditableMesh(store, sheetMesh, sheet) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, sheetMesh);
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 10, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(0.01f, 0.4f, 0.4f);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	const ecs::Entity cloth = engine::deform::test::MakeHeavy(store, scene::MeshClothClass());
	store.SetParent(cloth, part);
	auto *row = store.GetMutable<scene::MeshCloth>(cloth);
	row->Body = body;
	row->RegionAttribute = 0;
	row->Thickness = 0.02f;
	row->Gravity = Vector3();
	row->Substeps = 8;
	// Its top and bottom rows held, outside where the spheres meet.
	for (const float y : {-0.4f, 0.4f})
		for (int z = 0; z < 9; ++z) {
			const ecs::Entity pin = store.CreateInstance(scene::ClothPinClass());
			store.SetParent(pin, cloth);
			store.GetMutable<scene::ClothPin>(pin)->Center = Vector3(0, y, -0.4f + z * 0.1f);
			store.GetMutable<scene::ClothPin>(pin)->Radius = 0.03f;
		}

	float deepest = 0.0f, widest = 0.0f;
	for (int i = 0; i < 120; ++i) {
		const float gap = std::max(0.4f - 0.5f * float(i) / 60.0f, -0.1f);
		const std::vector<Vector3> moved = spheres(gap);
		REQUIRE(
			scene::SetEditableVertexStream(
				store, bodyMesh, scene::EditableVertexStream::Position, std::as_bytes(std::span(moved))
			)
		);
		deform::StepSoftBodies(store, 1.0f / 60.0f, false);
		if (i < 90) continue;
		const auto drawn = deform::DeformedVertices(store, cloth);
		REQUIRE(drawn);
		for (const Vector3 &p : *drawn) {
			widest = std::max(widest, std::abs(p.X));
			for (const float side : {-1.0f, 1.0f}) {
				const float depth =
					1.0f - std::sqrt((p - Vector3(side * (1.0f + gap * 0.5f), 10, 0)).MagnitudeSquared());
				deepest = std::max(deepest, depth);
			}
		}
	}
	// Overlapping 0.1, the middle is 0.05 inside each, and every particle is on it.
	CHECK(deepest <= 0.05f + 2e-3f);
	CHECK(widest <= 0.02f);
}

namespace {
	// A SoftTissue on an EditableMesh ellipsoid (radii 1, 2, 1) at (0, 5, 0),
	// one lattice region of `resolution` cells round its upper half, no gravity.
	struct Tissue {
		ecs::Store Store{"tissue"};
		ecs::Entity Part, Body, Region;
		std::vector<Vector3> Local;

		explicit Tissue(int resolution) {
			scene::EnsureClassTree();
			scene::RegisterSceneClasses();
			const ecs::Entity mesh = Store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
			scene::EditableMeshGeometry geometry;
			const int columns = 16, rows = 12;
			for (int r = 0; r <= rows; ++r)
				for (int c = 0; c <= columns; ++c) {
					const float theta = 3.14159265f * float(r) / rows, phi = 6.2831853f * float(c) / columns;
					geometry.Positions.push_back(Vector3(
						std::sin(theta) * std::cos(phi),
						2.0f * std::cos(theta),
						std::sin(theta) * std::sin(phi)
					));
				}
			const uint32_t stride = uint32_t(columns + 1);
			for (int r = 0; r < rows; ++r)
				for (int c = 0; c < columns; ++c) {
					const uint32_t a = uint32_t(r) * stride + uint32_t(c);
					geometry.Indices.insert(
						geometry.Indices.end(), {a, a + stride, a + 1, a + 1, a + stride, a + stride + 1}
					);
				}
			const size_t count = geometry.Positions.size();
			Local = geometry.Positions;
			geometry.Normals = geometry.Positions;
			geometry.UVs.assign(count, core::Vector2());
			geometry.Colours.assign(count, core::Color3(1, 1, 1));
			geometry.Alphas.assign(count, 1.0f);
			REQUIRE(scene::ReplaceEditableMesh(Store, mesh, geometry) == scene::EditableMeshCommit::Applied);
			Part = Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
			Store.GetMutable<scene::Visual>(Part)->Mesh = scene::EditableMeshContentName(Store, mesh);
			Store.GetMutable<scene::Transform>(Part)->Frame = core::CFrame(Vector3(0, 5, 0));
			Store.GetMutable<scene::Bounds>(Part)->HalfExtent = Vector3(1, 2, 1);
			Store.GetMutable<scene::Collider>(Part)->Trigger = true;
			Body = engine::deform::test::MakeHeavy(Store, scene::SoftTissueClass());
			Store.SetParent(Body, Part);
			Store.GetMutable<scene::SoftTissue>(Body)->Gravity = Vector3();
			Region = Store.CreateInstance(scene::SoftTissueRegionClass());
			Store.SetParent(Region, Body);
			auto *region = Store.GetMutable<scene::SoftTissueRegion>(Region);
			region->Center = Vector3(0, 1, 0);
			region->Radius = 1.3f;
			region->Resolution = resolution;
		}

		void Run(int ticks) {
			for (int i = 0; i < ticks; ++i)
				deform::StepSoftBodies(Store, 1.0f / 60.0f, false);
		}

		// The deformed vertices against where the part puts them now.
		float Furthest(bool insideOnly, bool outsideOnly) {
			const auto drawn = deform::DeformedVertices(Store, Body);
			REQUIRE(drawn);
			const core::CFrame frame = Store.Get<scene::Transform>(Part)->Frame;
			float most = 0.0f;
			for (size_t v = 0; v < Local.size(); ++v) {
				const bool inside = std::sqrt((Local[v] - Vector3(0, 1, 0)).MagnitudeSquared()) < 1.3f;
				if ((insideOnly && !inside) || (outsideOnly && inside)) continue;
				most = std::max(
					most, std::sqrt(((*drawn)[v] - frame.PointToWorldSpace(Local[v])).MagnitudeSquared())
				);
			}
			return most;
		}
	};
}

TEST_CASE("a lattice tissue simulates its region only and moves it as a lump", "[deform]") {
	Tissue tissue(6);
	tissue.Run(2);
	// Only lattice nodes are particles: far fewer than the 221 vertices.
	const auto particles = deform::ParticleCount(tissue.Store, tissue.Body);
	REQUIRE(particles);
	const auto nodes = deform::TissueLatticeNodes(tissue.Store, tissue.Body, 0);
	REQUIRE(nodes);
	CHECK(nodes->size() > 20);
	// Swung sideways fast and stopped, the region swings on past its place
	// while the rest stops exactly with the part.
	for (int i = 0; i < 10; ++i) {
		tissue.Store.GetMutable<scene::Transform>(tissue.Part)->Frame =
			core::CFrame(Vector3(0.3f * float(i + 1), 5, 0));
		tissue.Run(1);
	}
	tissue.Run(3);
	CHECK(tissue.Furthest(false, true) < 1e-4f);
	CHECK(tissue.Furthest(true, false) > 0.05f);
	// Turned a quarter turn in 0.2 s and left to settle, the lump comes back
	// to its place in the turned part: carried round, not left behind.
	for (int i = 0; i < 12; ++i) {
		tissue.Store.GetMutable<scene::Transform>(tissue.Part)->Frame =
			core::CFrame(Vector3(3, 5, 0)) *
			core::CFrame::FromAxisAngle(Vector3(0, 0, 1), 1.5707963f * float(i + 1) / 12.0f);
		tissue.Run(1);
	}
	tissue.Run(240);
	CHECK(tissue.Furthest(true, false) < 0.05f);
}

TEST_CASE("a lattice region with Volume keeps its volume when pressed", "[deform]") {
	Tissue tissue(6);
	tissue.Store.GetMutable<scene::SoftTissueRegion>(tissue.Region)->Volume = 1.0f;
	tissue.Store.GetMutable<scene::SoftTissueRegion>(tissue.Region)->Squash = 0.5f;
	tissue.Store.GetMutable<scene::SoftTissue>(tissue.Body)->CollideWithParts = true;
	tissue.Store.GetMutable<scene::SoftTissue>(tissue.Body)->Iterations = 2;
	// A ball pressed down into the region's top.
	const ecs::Entity ball = tissue.Store.CreateInstance(ecs::Classes::Find(core::Name("Part")));
	tissue.Store.GetMutable<scene::Collider>(ball)->Shape = scene::ShapeKind::Sphere;
	tissue.Store.GetMutable<scene::Collider>(ball)->Extent = Vector3(0.6f, 0.6f, 0.6f);
	tissue.Store.GetMutable<scene::Bounds>(ball)->HalfExtent = Vector3(0.6f, 0.6f, 0.6f);
	for (int i = 0; i < 120; ++i) {
		const float down = std::min(float(i) / 60.0f, 1.0f) * 0.5f;
		tissue.Store.GetMutable<scene::Transform>(ball)->Frame = core::CFrame(Vector3(0, 7.6f - down, 0));
		tissue.Run(1);
	}
	const auto ratio = deform::VolumeRatio(tissue.Store, tissue.Body);
	REQUIRE(ratio);
	CHECK(std::abs(*ratio - 1.0f) < 0.03f);
}

TEST_CASE("a lattice region's rest offset for straight-down gravity is where it rests", "[deform]") {
	Tissue tissue(5);
	tissue.Store.GetMutable<scene::SoftTissue>(tissue.Body)->Gravity = Vector3(0, -196.2f, 0);
	tissue.Store.GetMutable<scene::SoftTissue>(tissue.Body)->Recovery = 1.0f;
	tissue.Store.GetMutable<scene::SoftTissueRegion>(tissue.Region)->Softness = 0.0f;
	tissue.Run(1);
	const auto nodes = deform::TissueLatticeNodes(tissue.Store, tissue.Body, 0);
	REQUIRE(nodes);
	std::vector<Vector3> offsets(nodes->size(), Vector3(0, -0.2f, 0));
	REQUIRE(deform::SetTissueRestOffsets(tissue.Store, tissue.Body, 0, Vector3(0, -1, 0), offsets));
	tissue.Run(1);
	// Fully held at its rest place for gravity along -y: every node's target is
	// moved by the offset exactly, so the region's top vertex, 1 from the
	// region's centre of radius 1.3 (blended in by (1 - 1 / 1.3) x 3), sits
	// that share of 0.2 lower.
	const auto drawn = deform::DeformedVertices(tissue.Store, tissue.Body);
	REQUIRE(drawn);
	CHECK((*drawn)[0].Y == Approx(7.0f - 0.2f * (1.0f - 1.0f / 1.3f) * 3.0f).margin(1e-3));
}

TEST_CASE("a world with no soft body in it costs the soft body step nothing", "[deform][idle]") {
	World world;
	const auto step = [&] { world.Run(1); };
	CHECK(testing::CountWork(step)["deform.softbodies.step"].Changed == 1);
	world.Store.Destroy(world.Body);
	// The step after the last body forgets it, those after that have nothing to do.
	CHECK(testing::CountWork(step)["deform.softbodies.step"].Hits == 1);
	CHECK(testing::CountWork(step)["deform.softbodies.step"].Hits == 0);
	World again;
	CHECK(testing::CountWork([&] { again.Run(1); })["deform.softbodies.step"].Changed == 1);
}

namespace {
	// The turntable of the SoftBodies demo: a soft ball of radius 1.5 on an
	// anchored part, swung once every three seconds round a circle of radius 5
	// through four posts that stand in its way.
	struct Turntable {
		ecs::Store Store{"turntable"};
		ecs::Entity Part, Body;
		std::vector<ecs::Entity> Posts;
		std::vector<std::array<uint32_t, 2>> Edges;
		std::vector<Vector3> Rest;
		float Elapsed = 0.0f;
		// The worst seen: how much longer an edge was than at rest, and how far a
		// vertex was from its place on the part.
		float Longer = 0.0f, Away = 0.0f;

		explicit Turntable(float tear = 0.0f) {
			scene::EnsureClassTree();
			scene::RegisterSceneClasses();
			scene::EditableMeshGeometry geometry;
			constexpr uint32_t RINGS = 12, SIDES = 20;
			geometry.Positions.push_back({0, -1, 0});
			for (uint32_t ring = 1; ring < RINGS; ++ring)
				for (uint32_t side = 0; side < SIDES; ++side) {
					const float up = -1.5707963f + 3.1415927f * float(ring) / float(RINGS);
					const float round = 6.2831853f * float(side) / float(SIDES);
					geometry.Positions.push_back(
						{std::cos(up) * std::cos(round), std::sin(up), std::cos(up) * std::sin(round)}
					);
				}
			geometry.Positions.push_back({0, 1, 0});
			auto at = [](uint32_t ring, uint32_t side) { return 1 + (ring - 1) * SIDES + side % SIDES; };
			const uint32_t top = uint32_t(geometry.Positions.size()) - 1;
			auto face = [&](uint32_t a, uint32_t b, uint32_t c) {
				geometry.Indices.insert(geometry.Indices.end(), {a, b, c});
				Edges.push_back({a, b});
				Edges.push_back({b, c});
				Edges.push_back({c, a});
			};
			for (uint32_t side = 0; side < SIDES; ++side) {
				face(0, at(1, side), at(1, side + 1));
				face(top, at(RINGS - 1, side + 1), at(RINGS - 1, side));
				for (uint32_t ring = 1; ring + 1 < RINGS; ++ring) {
					face(at(ring, side), at(ring + 1, side), at(ring + 1, side + 1));
					face(at(ring, side), at(ring + 1, side + 1), at(ring, side + 1));
				}
			}
			const size_t count = geometry.Positions.size();
			geometry.Normals = geometry.Positions;
			geometry.UVs.assign(count, core::Vector2());
			geometry.Colours.assign(count, core::Color3(1, 1, 1));
			geometry.Alphas.assign(count, 1.0f);
			for (const Vector3 &p : geometry.Positions)
				Rest.push_back(p * 1.5f);
			const ecs::Entity mesh = Store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
			REQUIRE(scene::ReplaceEditableMesh(Store, mesh, geometry) == scene::EditableMeshCommit::Applied);
			Part = Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
			Store.GetMutable<scene::Visual>(Part)->Mesh = scene::EditableMeshContentName(Store, mesh);
			Store.GetMutable<scene::Bounds>(Part)->HalfExtent = Vector3(1.5f, 1.5f, 1.5f);
			Store.GetMutable<scene::Collider>(Part)->Trigger = true;
			Body = Store.CreateInstance(scene::SoftBodyClass());
			auto *body = Store.GetMutable<scene::SoftBody>(Body);
			body->Mesh = Part;
			body->Gravity = Vector3();
			body->Stiffness = 0.4f;
			body->ShapeRetention = 0.06f;
			body->Damping = 0.8f;
			body->TearStretch = tear;
			for (int k = 0; k < 4; ++k) {
				const float angle = (float(k) + 0.5f) * 1.5707963f;
				const ecs::Entity post = Store.CreateInstance(scene::PartClass());
				Posts.push_back(post);
				Store.GetMutable<scene::Transform>(post)->Frame =
					core::CFrame(Vector3(5 * std::cos(angle), 2, 5 * std::sin(angle)));
				Store.GetMutable<scene::Bounds>(post)->HalfExtent = Vector3(0.3f, 2, 0.3f);
				Store.GetMutable<scene::Collider>(post)->Extent = Vector3(0.3f, 2, 0.3f);
			}
			Place();
		}

		Vector3 Centre() const {
			const float angle = Elapsed * 6.2831853f / 3.0f;
			return Vector3(5 * std::cos(angle), 2, 5 * std::sin(angle));
		}

		void Place() {
			Store.GetMutable<scene::Transform>(Part)->Frame = core::CFrame(Centre());
		}

		void Tick(float dt) {
			Elapsed += dt;
			Place();
			deform::StepSoftBodies(Store, dt, false);
			const auto vertices = deform::DeformedVertices(Store, Body);
			REQUIRE(vertices);
			for (const auto &[a, b] : Edges)
				Longer = std::max(
					Longer,
					std::sqrt(((*vertices)[b] - (*vertices)[a]).MagnitudeSquared()) -
						std::sqrt((Rest[b] - Rest[a]).MagnitudeSquared())
				);
			for (size_t v = 0; v < Rest.size(); ++v)
				Away = std::max(Away, std::sqrt(((*vertices)[v] - Rest[v] - Centre()).MagnitudeSquared()));
		}
	};
}

TEST_CASE("a soft ball swung through posts keeps its size and comes with its part", "[deform]") {
	// At three tick rates, with a stall of 0.7 s on the way, whole and torn.
	const auto [rate, seconds] =
		GENERATE(table<float, float>({{30.0f, 9.0f}, {60.0f, 30.0f}, {144.0f, 6.0f}}));
	const float tear = GENERATE(0.0f, 1.8f);
	CAPTURE(rate, tear);
	Turntable world(tear);
	const int ticks = int(rate * seconds);
	for (int tick = 0; tick < ticks; ++tick)
		world.Tick(tick == ticks / 3 ? 0.7f : 1.0f / rate);
	// A fifth of its radius past the rest length: drawn over a post and off it.
	if (tear == 0.0f) CHECK(world.Longer < 0.32f);
	// Never further from its place than across the ball, scraps and all.
	CHECK(world.Away < 3.01f);
	if (tear > 0.0f) {
		CHECK(deform::TornEdges(world.Store, world.Body) > 0);
		CHECK(deform::MendSoftBody(world.Store, world.Body) > 0);
	}

	// With nothing in its way it is the ball it was.
	for (const ecs::Entity post : world.Posts)
		world.Store.Destroy(post);
	for (int tick = 0; tick < int(rate); ++tick)
		world.Tick(1.0f / rate);
	world.Longer = world.Away = 0.0f;
	world.Tick(1.0f / rate);
	CHECK(world.Longer < 0.05f);
	CHECK(world.Away < 1.0f);
}

TEST_CASE("a press goes as deep into a finely meshed soft body as it is pushed", "[deform]") {
	// The cylinder of the SoftBodies demo, with a block of 1.2 let 1.2 into its
	// lid: the lid goes down with the block and does not climb its sides.
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	ecs::Store store{"press"};
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = core::Name("engine.Cylinder");
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 1.5f, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(1.5f, 1.5f, 1.5f);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	const ecs::Entity body = store.CreateInstance(scene::MeshSoftBodyClass());
	store.SetParent(body, part);
	auto *soft = store.GetMutable<scene::MeshSoftBody>(body);
	soft->Stiffness = 0.3f;
	soft->Rigidity = 0.1f;
	soft->Recovery = 0.1f;
	soft->Damping = 0.6f;
	const ecs::Entity press = store.CreateInstance(scene::PartClass());
	store.GetMutable<scene::Bounds>(press)->HalfExtent = Vector3(0.6f, 0.6f, 0.6f);
	store.GetMutable<scene::Collider>(press)->Extent = Vector3(0.6f, 0.6f, 0.6f);
	float deepest = 0.0f, highest = 0.0f;
	for (int tick = 0; tick < 180; ++tick) {
		const float bottom = 3.1f - 1.3f * std::sin(float(tick) / 180.0f * 3.1415927f);
		store.GetMutable<scene::Transform>(press)->Frame = core::CFrame(Vector3(0, bottom + 0.6f, 0));
		deform::StepSoftBodies(store, 1.0f / 60.0f, false);
		const auto vertices = deform::DeformedVertices(store, body);
		REQUIRE(vertices);
		for (const Vector3 &p : *vertices) {
			highest = std::max(highest, p.Y);
			if (tick == 90 && std::abs(p.X) < 0.4f && std::abs(p.Z) < 0.4f && p.Y > 1.0f)
				deepest = std::max(deepest, 3.0f - p.Y);
		}
	}
	CHECK(deepest > 1.1f);
	CHECK(highest < 3.2f);
}
