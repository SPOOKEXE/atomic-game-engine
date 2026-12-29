// A presenting world that withholds its pictures: its cloth steps as when
// shown and writes no drawn rows until it is shown again or its lease ends,
// and a soft body drawn before the withholding still gives its Mesh back.

#include "HeavyCloth.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/Presentation.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.deform.presentation")
TEST_DEPENDS("engine.deform.clothsystem")

using namespace engine;
using core::Vector3;

namespace {
	// A 6 x 6 lattice hanging from a part, stepped as a presenting system.
	struct Hanging {
		ecs::Store Store{"hanging"};
		ecs::Scheduler Systems;
		ecs::Entity Lattice;

		Hanging() {
			scene::EnsureClassTree();
			const ecs::Entity group = engine::deform::test::MakeHeavy(Store, scene::ClothGroupClass());
			Lattice = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(Lattice, group);
			auto *lattice = Store.GetMutable<scene::ClothLattice>(Lattice);
			lattice->Columns = lattice->Rows = 6;
			lattice->Width = lattice->Height = 2;
			lattice->Origin = core::CFrame(Vector3(0, 10, 0));
			Store.GetMutable<scene::ClothGroup>(group)->CollideWithParts = false;
			const ecs::Entity pole = Store.CreateInstance(scene::PartClass());
			Store.GetMutable<scene::Transform>(pole)->Frame = core::CFrame(Vector3(0, 11, 0));
			const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
			Store.SetParent(anchor, Lattice);
			Store.GetMutable<scene::ClothAnchor>(anchor)->Target = pole;
			deform::RegisterClothSystem(Systems, true);
		}

		const std::vector<Vector3> &Drawn() const {
			return Store.Get<scene::EditableMesh>(Lattice)->Positions;
		}
	};
}

TEST_CASE("a withheld world draws nothing until shown again or its lease ends", "[deform]") {
	// Two copies, one withheld at times: the cloth is the same to the bit, and
	// only the drawn rows differ.
	Hanging shown, withheld;
	auto tick = [&](uint64_t ticks) {
		for (uint64_t i = 0; i < ticks; ++i) {
			shown.Systems.Tick(shown.Store, 1.0f / 60.0f);
			withheld.Systems.Tick(withheld.Store, 1.0f / 60.0f);
		}
	};
	const core::CFrame placed = withheld.Store.Get<scene::Transform>(withheld.Lattice)->Frame;

	deform::WithholdPresentation(withheld.Store, true);
	tick(deform::PRESENTATION_LEASE_TICKS);
	CHECK(withheld.Drawn().empty());
	CHECK(withheld.Store.Get<scene::Transform>(withheld.Lattice)->Frame.Position == placed.Position);
	CHECK(shown.Drawn().size() == 72);

	// Not renewed, the lease ends and the next step draws.
	tick(1);
	CHECK(withheld.Drawn() == shown.Drawn());

	// Withheld again, the mesh stays as last drawn; shown again, it catches up.
	deform::WithholdPresentation(withheld.Store, true);
	const std::vector<Vector3> before = withheld.Drawn();
	tick(5);
	CHECK(withheld.Drawn() == before);
	CHECK(shown.Drawn() != before);
	deform::WithholdPresentation(withheld.Store, false);
	tick(1);
	CHECK(withheld.Drawn() == shown.Drawn());

	const auto a = deform::ParticlesOf(shown.Store, shown.Lattice);
	const auto b = deform::ParticlesOf(withheld.Store, withheld.Lattice);
	REQUIRE(a);
	REQUIRE(b);
	CHECK(std::ranges::equal(a->Positions, b->Positions));
	CHECK_FALSE(deform::Presents(withheld.Store, false));
}

TEST_CASE("a soft body drawn and then withheld gives its Mesh back when it goes", "[deform]") {
	scene::EnsureClassTree();
	scene::RegisterSceneClasses();
	ecs::Store store{"soft"};
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")));
	scene::EditableMeshGeometry geometry;
	geometry.Positions = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
	geometry.Normals = geometry.Positions;
	geometry.UVs.assign(6, core::Vector2());
	geometry.Colours.assign(6, core::Color3(1, 1, 1));
	geometry.Alphas.assign(6, 1.0f);
	geometry.Indices = {0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5};
	REQUIRE(scene::ReplaceEditableMesh(store, mesh, geometry) == scene::EditableMeshCommit::Applied);
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")));
	store.GetMutable<scene::Visual>(part)->Mesh = scene::EditableMeshContentName(store, mesh);
	store.GetMutable<scene::Transform>(part)->Frame = core::CFrame(Vector3(0, 5, 0));
	store.GetMutable<scene::Bounds>(part)->HalfExtent = Vector3(1, 1, 1);
	store.GetMutable<scene::Collider>(part)->Trigger = true;
	const ecs::Entity body = engine::deform::test::MakeHeavy(store, scene::SoftBodyClass());
	auto *row = store.GetMutable<scene::SoftBody>(body);
	row->Mesh = part;
	row->Gravity = Vector3();
	row->DeformInPlace = true;

	const std::vector<Vector3> original = store.Get<scene::EditableMesh>(mesh)->Positions;
	(void)deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	deform::Poke(store, body, Vector3(1, 5, 0), 0.5f, Vector3(-30, 0, 0));
	for (int i = 0; i < 3; ++i)
		(void)deform::StepSoftBodies(store, 1.0f / 60.0f, true);
	const std::vector<Vector3> dented = store.Get<scene::EditableMesh>(mesh)->Positions;
	CHECK(dented != original);

	// Withheld: the dent springs back in the body, not in the Mesh.
	(void)deform::StepSoftBodies(store, 1.0f / 60.0f, false);
	CHECK(store.Get<scene::EditableMesh>(mesh)->Positions == dented);
	store.Destroy(body);
	(void)deform::StepSoftBodies(store, 1.0f / 60.0f, false);
	CHECK(store.Get<scene::EditableMesh>(mesh)->Positions == original);
	CHECK(store.Get<scene::EditableMeshFit>(mesh) == nullptr);
}
