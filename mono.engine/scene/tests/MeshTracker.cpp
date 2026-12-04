// Mesh trackers over an EditableMesh drawn by a MeshPart: vertices land where
// the renderer draws them (the part's frame and Size), surface points lift
// along the face, casts and closest points find the right triangle, colour
// multiplies through, a bone moves a skinned vertex, and a destroyed mesh
// reads as invalid.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.scene.meshtracker")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;

namespace {
	float Distance(const Vector3 &a, const Vector3 &b) {
		return std::sqrt((a - b).MagnitudeSquared());
	}

	// One right triangle in the XY plane, its AABB centre at (1, 1, 0), on a
	// MeshPart at (10, 0, 0) whose Size matches the mesh in X and Y.
	struct World {
		ecs::Store Store{"tracker"};
		ecs::Entity Part, Mesh, Tracker;

		explicit World(bool skinned = false) {
			scene::EnsureClassTree();
			scene::RegisterSceneClasses();
			Mesh = Store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
			scene::EditableMeshGeometry geometry;
			geometry.Positions = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}};
			geometry.Normals.assign(3, Vector3(0, 0, 1));
			geometry.UVs.assign(3, core::Vector2());
			geometry.Colours.assign(3, core::Color3(1, 0, 0));
			geometry.Alphas.assign(3, 1.0f);
			geometry.Indices = {0, 1, 2};
			if (skinned) {
				geometry.Joints.assign(3, scene::EditableJoints{0, 0, 0, 0});
				geometry.Weights.assign(3, scene::EditableWeights{1, 0, 0, 0});
			}
			REQUIRE(scene::ReplaceEditableMesh(Store, Mesh, geometry) == scene::EditableMeshCommit::Applied);
			Part = Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
			Store.GetMutable<scene::Visual>(Part)->Mesh = scene::EditableMeshContentName(Store, Mesh);
			Store.GetMutable<scene::Visual>(Part)->Tint = core::Color3(1, 0.5f, 1);
			Store.GetMutable<scene::Transform>(Part)->Frame = CFrame(Vector3(10, 0, 0));
			Store.GetMutable<scene::Bounds>(Part)->HalfExtent = Vector3(1, 1, 0.5f);
			Tracker = Store.CreateInstance(scene::MeshTrackerClass());
			Store.GetMutable<scene::MeshTracker>(Tracker)->Mesh = Part;
		}

		ecs::Entity Vertex(int index) {
			const ecs::Entity e = Store.CreateInstance(scene::TrackedVertexClass());
			Store.GetMutable<scene::TrackedVertex>(e)->Vertex = index;
			Store.SetParent(e, Tracker);
			return e;
		}
	};
}

TEST_CASE("a tracked vertex sits where the part draws it", "[meshtracker]") {
	World world;
	CHECK(scene::MeshAlive(world.Store, world.Part));
	CHECK(scene::MeshVertexCount(world.Store, world.Part) == 3);
	const auto point = scene::EvaluateTracked(world.Store, world.Vertex(1));
	REQUIRE(point);
	CHECK(Distance(point->Position, Vector3(11, -1, 0)) < 1e-5f);
	CHECK(point->Normal.Z == Approx(1));
	// Vertex red, part tint (1, 0.5, 1): red stays red.
	CHECK(point->Color.R == Approx(1));
	CHECK(point->Color.G == Approx(0));

	world.Store.GetMutable<scene::Transform>(world.Part)->Frame =
		CFrame(Vector3(10, 0, 0), glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 0, 1)));
	const auto turned = scene::EvaluateTracked(world.Store, world.Vertex(1));
	CHECK(Distance(turned->Position, Vector3(11, 1, 0)) < 1e-5f);
	CHECK_FALSE(scene::EvaluateTracked(world.Store, world.Vertex(7)));
}

TEST_CASE("a tracked triangle lifts along its face and casts find it", "[meshtracker]") {
	World world;
	const auto lifted = scene::EvaluateMeshTriangle(world.Store, world.Part, 0, Vector3(1, 1, 1), 0.5f);
	REQUIRE(lifted);
	CHECK(lifted->Position.Z == Approx(0.5f));
	const auto hit =
		scene::RaycastMesh(world.Store, world.Part, Vector3(9.5f, -0.5f, 5), Vector3(0, 0, -1), INFINITY);
	REQUIRE(hit);
	CHECK(hit->Distance == Approx(5));
	CHECK(hit->Point.Position.X == Approx(9.5f));
	const auto closest = scene::ClosestOnMesh(world.Store, world.Part, Vector3(9.5f, -0.5f, 3));
	REQUIRE(closest);
	CHECK(closest->Distance == Approx(3));
	CHECK_FALSE(scene::RaycastMesh(world.Store, world.Part, Vector3(50, 0, 5), Vector3(0, 0, -1), INFINITY));
}

TEST_CASE("a bone moves the skinned vertex it weighs", "[meshtracker]") {
	World world(true);
	world.Store.Set<scene::Skeleton>(world.Part, scene::Skeleton{core::Name("rig"), 1});
	const ecs::Entity bone = world.Store.CreateInstance(scene::BoneClass());
	world.Store.SetParent(bone, world.Part);
	const auto before = scene::EvaluateMeshVertex(world.Store, world.Part, 1);
	world.Store.GetMutable<scene::Bone>(bone)->Transform = CFrame(Vector3(0, 3, 0));
	const auto after = scene::EvaluateMeshVertex(world.Store, world.Part, 1);
	REQUIRE(before);
	REQUIRE(after);
	CHECK(after->Position.Y == Approx(before->Position.Y + 3).margin(1e-4));
}

TEST_CASE("a destroyed mesh reads as gone", "[meshtracker]") {
	World world;
	const ecs::Entity vertex = world.Vertex(0);
	world.Store.Destroy(world.Part);
	CHECK_FALSE(scene::MeshAlive(world.Store, world.Part));
	CHECK_FALSE(scene::EvaluateTracked(world.Store, vertex));
}
