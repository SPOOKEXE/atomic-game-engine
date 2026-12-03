// Soft bodies over a real world: a soft copy of a mesh settles near its Mesh
// and holds its volume, a part pressed into it dents it, a softer layer gives
// way more, poking moves it, a hard enough poke tears it open and Mend closes
// it, a vertex can be pinned and dragged, a reset puts it back, and only a
// presenting step draws it and applies PreviewMode.

#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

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
			Body = Store.CreateInstance(scene::SoftBodyClass());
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
