// A pile of rings and bowls that collide as convex pieces, beside the same pile
// with each prop as one hull.
//
// Both piles start from the same poses. The hull pile is what the engine did
// with a moving concave mesh before compounds, so the difference between the two
// is what the hollows cost.
//
// Every row runs on one thread, so it is the work a pile costs and not how busy
// the machine was.

#include "../../collision/tests/fixtures/ConcaveMeshes.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/testing/Bench.hpp>

#include <array>
#include <cstddef>
#include <cstdio>
#include <memory>

TEST_SUITE_ID("engine.physics.bench.concave-pile")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::PhysicsWorld;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::ShapeKind;

namespace concave_pile_bench {
	constexpr int SIDE = 6;
	constexpr int LAYERS = 7;
	// Long enough for every layer to land on the one below.
	constexpr int SETTLE_TICKS = 60;
	constexpr float STEP = 1.0f / 60.0f;

	void Tick(Store &store) {
		store.Each<Motion>([](Entity, Motion &motion) { motion.Linear.Y -= 9.81f * STEP; });
		store.AdvanceTick(STEP);
		engine::physics::IntegrateMotion(store);
		engine::physics::SweepFastBodies(store);
		engine::physics::SyncBroadphase(store);
		engine::physics::BroadPhase(store);
		engine::physics::NarrowPhase(store);
		engine::physics::Solve(store);
		engine::physics::Publish(store);
	}

	engine::scene::CollisionShapes Shapes() {
		engine::scene::CollisionShapes shapes;
		const auto add = [&shapes](Name name, const concave_fixture::Mesh &mesh) {
			shapes.SetHull(name, engine::collision::BuildConvexHull(mesh.Vertices));
			shapes.SetMesh(name, engine::collision::BuildTriangleMesh(mesh.Vertices, mesh.Indices));
			shapes.SetCompound(name, engine::collision::BuildCompoundHull(mesh.Vertices, mesh.Indices));
		};
		add(Name("ring"), concave_fixture::Torus(1.0f, 0.25f));
		add(Name("bowl"), concave_fixture::Bowl(1.0f, 0.25f));
		return shapes;
	}

	std::unique_ptr<Store> Build(ShapeKind kind) {
		auto world = std::make_unique<Store>("physics.bench.concave-pile");
		Store &store = *world;
		engine::physics::PreparePhysicsWorld(store, 4.0f);
		store.SetResource(Shapes());

		const auto fixed = [&store](const Vector3 &centre, const Vector3 &half) {
			const Entity part = store.Create();
			store.Set<engine::scene::Transform>(part, engine::scene::Transform{CFrame{centre}});
			Collider collider;
			collider.Extent = half;
			store.Set<Collider>(part, collider);
		};
		// A pen, so both piles stay piles.
		const float half = float(SIDE) * 0.9f;
		fixed({0.0f, -1.0f, 0.0f}, {64.0f, 1.0f, 64.0f});
		for (const float side : {-1.0f, 1.0f}) {
			fixed({side * (half + 1.5f), 10.0f, 0.0f}, {0.5f, 12.0f, half + 2.0f});
			fixed({0.0f, 10.0f, side * (half + 1.5f)}, {half + 2.0f, 12.0f, 0.5f});
		}

		for (int index = 0; index < SIDE * SIDE * LAYERS; index++) {
			const int x = index % SIDE;
			const int z = index / SIDE % SIDE;
			const int layer = index / (SIDE * SIDE);
			const bool ring = index % 2 == 0;
			const Vector3 at{
				(float(x) - 0.5f * float(SIDE - 1)) * 1.8f + 0.1f * float(layer % 3),
				1.4f + float(layer) * 2.6f,
				(float(z) - 0.5f * float(SIDE - 1)) * 1.8f,
			};
			const CFrame turn = CFrame::Angles(0.31f * float(index), 0.7f * float(index), 0.0f);
			const Entity part = store.Create();
			store.Set<engine::scene::Transform>(part, engine::scene::Transform{CFrame{at} * turn});
			Collider collider;
			collider.Shape = kind;
			collider.Geometry = Name(ring ? "ring" : "bowl");
			collider.Extent = ring ? Vector3{1.25f, 0.25f, 1.25f} : Vector3{1.0f, 0.5f, 1.0f};
			store.Set<Collider>(part, collider);
			store.Set<Motion>(part, Motion{});
			store.Set<engine::scene::RigidBody>(part, engine::scene::RigidBody{});
			store.Set<engine::scene::Simulated>(part, engine::scene::Simulated{});
		}
		for (int tick = 0; tick < SETTLE_TICKS; tick++) {
			Tick(store);
		}

		const PhysicsWorld &physics = *store.Resource<PhysicsWorld>();
		std::fprintf(
			stderr,
			"concave-pile %s props=%d pairs=%zu manifolds=%zu\n",
			kind == ShapeKind::Compound ? "compound" : "hull",
			SIDE * SIDE * LAYERS,
			physics.Pairs().size(),
			physics.Manifolds().size()
		);
		return world;
	}

	Store &World(ShapeKind kind) {
		static std::array<std::unique_ptr<Store>, 2> worlds;
		if (engine::parallel::Jobs::WorkerCount() != 0) engine::parallel::Jobs::Stop();
		auto &world = worlds[kind == ShapeKind::Compound ? 1 : 0];
		if (world == nullptr) world = Build(kind);
		return *world;
	}

	void Narrow(ShapeKind kind) {
		engine::physics::NarrowPhase(World(kind));
		engine::testing::Consume(World(kind).Resource<PhysicsWorld>()->Manifolds().size());
	}
}

using namespace concave_pile_bench;

// The narrow rows first: the full ticks let the pile come to rest.
BENCH("Concave pile · one hull · NarrowPhase", 1) {
	Narrow(ShapeKind::Hull);
}

BENCH("Concave pile · convex pieces · NarrowPhase", 1) {
	Narrow(ShapeKind::Compound);
}

BENCH("Concave pile · one hull · full tick", 1) {
	Tick(World(ShapeKind::Hull));
}

BENCH("Concave pile · convex pieces · full tick", 1) {
	Tick(World(ShapeKind::Compound));
}
