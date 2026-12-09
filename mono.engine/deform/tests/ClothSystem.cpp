// The cloth system over a real world: a group with an anchored lattice hangs
// from its anchor, follows a moving target part, draws as its own mesh when
// presenting and writes nothing when not, rebuilds when an authored row
// changes, and answers a script's grabs, pins, tears, mends and resets.

#include <engine/deform/ClothSystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

TEST_SUITE_ID("engine.deform.clothsystem")
TEST_DEPENDS("engine.deform.lattice")

using namespace engine;
using Catch::Approx;

namespace {
	struct Scene {
		ecs::Store Store{"cloth"};
		ecs::Entity Group, Lattice, Anchor, Pole;

		Scene() {
			scene::EnsureClassTree();
			Group = Store.CreateInstance(scene::ClothGroupClass());
			Lattice = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(Lattice, Group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Lattice);
			lattice->Columns = lattice->Rows = 6;
			lattice->Width = lattice->Height = 2;
			lattice->Origin = core::CFrame(core::Vector3(0, 10, 0));
			Store.GetMutable<scene::ClothGroup>(Group)->CollideWithParts = false;
			Pole = Store.CreateInstance(scene::PartClass());
			Store.GetMutable<scene::Transform>(Pole)->Frame = core::CFrame(core::Vector3(0, 11, 0));
			Anchor = Store.CreateInstance(scene::ClothAnchorClass());
			Store.SetParent(Anchor, Lattice);
			Store.GetMutable<scene::ClothAnchor>(Anchor)->Target = Pole;
		}

		void Run(int ticks, bool present) {
			for (int i = 0; i < ticks; ++i)
				deform::StepCloth(Store, 1.0f / 60.0f, present);
		}
	};
}

TEST_CASE("an anchored lattice hangs from its top edge and follows its target", "[deform]") {
	Scene world;
	world.Store.GetMutable<scene::ClothGroup>(world.Group)->Solver =
		GENERATE(scene::ClothSolver::XPBD, scene::ClothSolver::VBD);
	world.Run(120, false);
	auto particles = deform::ParticlesOf(world.Store, world.Lattice);
	REQUIRE(particles);
	CHECK(particles->Columns == 6);
	// The top row stays on its anchor; the bottom row hangs below it.
	CHECK(particles->Positions[5 * 6 + 2].Y == Approx(11).margin(1e-3));
	CHECK(particles->Positions[2].Y < 9.5f);

	world.Store.GetMutable<scene::Transform>(world.Pole)->Frame = core::CFrame(core::Vector3(5, 11, 0));
	world.Run(1, false);
	particles = deform::ParticlesOf(world.Store, world.Lattice);
	CHECK(particles->Positions[5 * 6].X == Approx(4).margin(1e-3));
}

TEST_CASE("only a presenting step writes the lattice's mesh and bounds", "[deform]") {
	Scene world;
	world.Run(2, false);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Lattice)->Positions.empty());
	world.Run(2, true);
	const auto *mesh = world.Store.Get<scene::EditableMesh>(world.Lattice);
	CHECK(mesh->Positions.size() == 72);
	CHECK(mesh->Indices.size() == 5 * 5 * 2 * 3 * 2);
	CHECK(
		world.Store.Get<scene::Visual>(world.Lattice)->Mesh ==
		scene::EditableMeshContentName(world.Store, world.Lattice)
	);
	CHECK(world.Store.Get<scene::Transform>(world.Lattice)->Frame.Position.Y < 11.0f);
}

TEST_CASE("changing an authored row rebuilds the lattice", "[deform]") {
	Scene world;
	world.Run(1, false);
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->Columns = 9;
	world.Run(1, false);
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Columns == 9);
	CHECK(deform::Place(world.Store, world.Lattice, 0, 0, core::Vector3(1, 2, 3)));
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Positions[0].Z == 3.0f);
	CHECK_FALSE(deform::Place(world.Store, world.Lattice, 99, 0, core::Vector3()));
}

TEST_CASE("an anchor on a tracked vertex follows the mesh", "[deform]") {
	Scene world;
	scene::RegisterSceneClasses();
	ecs::Store &store = world.Store;
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry geometry;
	geometry.Positions = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}};
	geometry.Normals.assign(3, core::Vector3(0, 0, 1));
	geometry.UVs.assign(3, core::Vector2());
	geometry.Colours.assign(3, core::Color3(1, 1, 1));
	geometry.Alphas.assign(3, 1.0f);
	geometry.Indices = {0, 1, 2};
	REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, mesh);
	store.GetMutable<scene::Bounds>(part)->HalfExtent = core::Vector3(1, 1, 0.5f);
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(core::Vector3(0, 11, 0));
	const ecs::Entity tracker = store.CreateInstance(scene::MeshTrackerClass());
	store.GetMutable<scene::MeshTracker>(tracker)->Mesh = part;
	const ecs::Entity vertex = store.CreateInstance(scene::TrackedVertexClass());
	store.SetParent(vertex, tracker);
	auto *anchor = store.GetMutable<scene::ClothAnchor>(world.Anchor);
	anchor->Target = vertex;
	anchor->Region = scene::ClothAnchorRegion::Corner;
	world.Run(1, false);
	// Vertex 0 starts at (-1, 10, 0); moving the part carries the corner with it.
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(core::Vector3(3, 11, 0));
	world.Run(1, false);
	const auto particles = deform::ParticlesOf(store, world.Lattice);
	CHECK(particles->Positions[5 * 6].X == Approx(2).margin(1e-3));
}

TEST_CASE("a pinned particle stays where it is placed, and a reset lets it go", "[deform]") {
	Scene world;
	world.Run(1, false);
	// The bottom-left corner, pinned and dragged out to the side.
	REQUIRE(deform::Pin(world.Store, world.Lattice, 0, 0, true));
	REQUIRE(deform::Place(world.Store, world.Lattice, 0, 0, core::Vector3(-3, 9, 0)));
	world.Run(60, false);
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Positions[0].X == Approx(-3).margin(1e-4));
	const auto nearest = deform::FindNearestParticle(world.Store, world.Lattice, core::Vector3(-3.1f, 9, 0));
	REQUIRE(nearest);
	CHECK((nearest->Column == 0 && nearest->Row == 0));
	CHECK(deform::ParticleVelocity(world.Store, world.Lattice, 0, 0)->MagnitudeSquared() < 1e-6f);

	REQUIRE(deform::ResetCloth(world.Store, world.Group));
	world.Run(60, false);
	CHECK(deform::ParticlesOf(world.Store, world.Lattice)->Positions[0].X > -1.5f);
}

TEST_CASE("a lattice pulled past TearStretch tears, and Mend rejoins it", "[deform]") {
	Scene world;
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 1.5f;
	world.Run(1, true);
	CHECK(deform::TornLinks(world.Store, world.Lattice) == 0);
	const core::Vector3 home = deform::ParticlesOf(world.Store, world.Lattice)->Positions[2];
	REQUIRE(deform::Pin(world.Store, world.Lattice, 2, 0, true));
	REQUIRE(deform::Place(world.Store, world.Lattice, 2, 0, core::Vector3(0, -10, 0)));
	world.Run(2, true);
	const size_t torn = deform::TornLinks(world.Store, world.Lattice);
	CHECK(torn > 0);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Lattice)->Indices.size() < 5 * 5 * 2 * 3 * 2);
	REQUIRE(deform::Place(world.Store, world.Lattice, 2, 0, home));
	REQUIRE(deform::Pin(world.Store, world.Lattice, 2, 0, false));
	CHECK(deform::Mend(world.Store, world.Lattice) == torn);
	CHECK(deform::TornLinks(world.Store, world.Lattice) == 0);
	// The neighbours it dragged are still far off, so stop tearing before
	// stepping, and the whole sheet draws again.
	world.Store.GetMutable<scene::ClothLattice>(world.Lattice)->TearStretch = 0.0f;
	world.Run(1, true);
	CHECK(world.Store.Get<scene::EditableMesh>(world.Lattice)->Indices.size() == 5 * 5 * 2 * 3 * 2);
}
