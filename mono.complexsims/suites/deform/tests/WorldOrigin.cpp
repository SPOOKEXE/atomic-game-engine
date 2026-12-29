// Cloth, soft bodies and strands across a move of the world's origin. Each
// runs twice, once with the origin moved in the middle, and no particle may
// tell the difference.

#include "HeavyCloth.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <vector>

TEST_SUITE_ID("engine.deform.worldorigin")
TEST_DEPENDS("engine.deform.clothsystem")

using namespace engine;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace {
	// Every particle of the cloth, the soft body and the strand, in the world.
	struct Places {
		std::vector<Vector3> Cloth, Soft, Strand;
	};

	float Apart(const std::vector<Vector3> &a, const std::vector<Vector3> &b) {
		REQUIRE(a.size() == b.size());
		REQUIRE_FALSE(a.empty());
		float most = 0.0f;
		for (size_t index = 0; index < a.size(); index++)
			most = std::max(most, (a[index] - b[index]).Magnitude());
		return most;
	}

	Places Hang(bool moves) {
		ecs::Store store("deform.origin");
		ecs::Scheduler systems;
		scene::RegisterSceneComponents();
		scene::RegisterSceneClasses();
		deform::RegisterClothSystem(systems, false);
		deform::RegisterSoftBodySystem(systems, false);
		deform::RegisterStrandSystem(systems, false);
		world::WorldOrigin origin;
		origin.Step = 16.0f;
		store.SetResource(origin);

		// A sheet held by one corner to nothing, so to a place in the world.
		const Entity group = engine::deform::test::MakeHeavy(store, scene::ClothGroupClass());
		const Entity lattice = store.CreateInstance(scene::ClothLatticeClass());
		REQUIRE(store.SetParent(lattice, group));
		auto *sheet = store.GetMutable<scene::ClothLattice>(lattice);
		sheet->Columns = sheet->Rows = 6;
		sheet->Width = sheet->Height = 2.0f;
		sheet->Origin = CFrame(Vector3{0.0f, 10.0f, 0.0f});
		const Entity anchor = store.CreateInstance(scene::ClothAnchorClass());
		REQUIRE(store.SetParent(anchor, lattice));
		store.GetMutable<scene::ClothAnchor>(anchor)->Region = scene::ClothAnchorRegion::Corner;

		// A ball softened in place, and a strand hanging from a swinging part.
		const auto part = [&](const Vector3 &at) {
			scene::PartDesc desc;
			desc.Frame = CFrame(at);
			desc.Size = {2.0f, 2.0f, 2.0f};
			const Entity made = scene::MakePart(store, desc);
			store.GetMutable<scene::Collider>(made)->Trigger = true;
			return made;
		};
		const Entity lump = part({6.0f, 5.0f, 0.0f});
		const Entity soft = store.CreateInstance(scene::MeshSoftBodyClass());
		REQUIRE(store.SetParent(soft, lump));
		store.GetMutable<scene::MeshSoftBody>(soft)->Gravity = {0.0f, -20.0f, 0.0f};
		const Entity model = store.CreateInstance(ecs::Classes::Find(core::Name("Model")));
		const Entity holder = part({-6.0f, 8.0f, 0.0f});
		REQUIRE(store.SetParent(holder, model));
		const Entity strand = engine::deform::test::MakeHeavy(store, scene::ClothStrandClass());
		REQUIRE(store.SetParent(strand, holder));
		const std::vector<Vector3> points{{}, {0.0f, -0.5f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, -1.5f, 0.0f}};
		REQUIRE(scene::SetStrandPoints(store, strand, points));

		for (int tick = 0; tick < 40; tick++) {
			if (moves && tick == 20) REQUIRE(world::ShiftWorldOrigin(store, {3, 0, -2}));
			for (const Entity swung : {holder, lump}) {
				Vector3 &at = store.GetMutable<scene::Transform>(swung)->Frame.Position;
				at = at + Vector3{0.05f, 0.0f, 0.02f};
			}
			systems.Tick(store, 1.0f / 60.0f);
		}

		const world::WorldPoint zero = world::WorldPointOf(store, {});
		const Vector3 out{static_cast<float>(zero.X), static_cast<float>(zero.Y), static_cast<float>(zero.Z)};
		const auto placed = [&](auto &&span) {
			std::vector<Vector3> places;
			for (const Vector3 &point : span)
				places.push_back(point + out);
			return places;
		};
		const auto cloth = deform::ParticlesOf(store, lattice);
		const auto lumpy = deform::DeformedVertices(store, soft);
		const auto thread = deform::StrandParticlesOf(store, strand);
		REQUIRE(cloth);
		REQUIRE(lumpy);
		REQUIRE(thread);
		return {placed(cloth->Positions), placed(*lumpy), placed(*thread)};
	}
}

TEST_CASE("cloth, soft bodies and strands move with the origin and feel nothing", "[deform][world-origin]") {
	const Places still = Hang(false);
	const Places moved = Hang(true);
	// The sheet has fallen from where it was built, so a rebuild would show.
	const auto lowest =
		std::min_element(still.Cloth.begin(), still.Cloth.end(), [](auto &a, auto &b) { return a.Y < b.Y; });
	CHECK(lowest->Y < 8.5f);
	CHECK(Apart(still.Cloth, moved.Cloth) < 0.02f);
	CHECK(Apart(still.Soft, moved.Soft) < 0.02f);
	CHECK(Apart(still.Strand, moved.Strand) < 0.02f);
}
