// Anchored parts moved every tick, as replicated parts are on a replica.
//
// Twenty thousand anchored boxes on a grid half a metre apart, with 200 of them
// or all of them swinging a quarter metre each tick, and 500 bodies resting on
// them. One step is `SyncBroadphase`, `BroadPhase` and 500 downward rays, so
// the figure covers the index upkeep, the pair queries and the scene queries
// that read the static half.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/testing/Bench.hpp>

#include <vector>

TEST_SUITE_ID("engine.physics.bench.anchored-movers")

namespace anchored_movers_bench {
	using engine::core::CFrame;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	constexpr size_t PARTS = 20000;
	constexpr size_t BODIES = 500;

	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(0);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	};
	const Pool Workers;

	Vector3 Home(size_t index, float offset) {
		return Vector3{
			(static_cast<float>(index % 200) - 99.5f) * 0.55f + offset,
			0.0f,
			(static_cast<float>(index / 200) - 49.5f) * 0.55f
		};
	}

	struct Scene {
		Store World{"anchored-movers"};
		std::vector<Entity> Parts;
		size_t Moving = 0;
		uint64_t Tick = 0;

		explicit Scene(size_t moving) : Moving(moving) {
			engine::physics::PreparePhysicsWorld(World);
			engine::scene::Collider collider;
			collider.Shape = engine::scene::ShapeKind::Box;
			collider.Extent = Vector3{0.25f, 0.25f, 0.25f};
			for (size_t index = 0; index < PARTS; index++) {
				const Entity part = World.Create();
				World.Set<engine::scene::Transform>(part, {CFrame(Home(index, 0.0f))});
				World.Set<engine::scene::Collider>(part, collider);
				Parts.push_back(part);
			}
			for (size_t index = 0; index < BODIES; index++) {
				const Entity body = World.Create();
				World.Set<engine::scene::Transform>(
					body, {CFrame(Home(index * 40, 0.0f) + Vector3{0, 0.6f, 0})}
				);
				World.Set<engine::scene::Collider>(body, collider);
				World.Set<engine::scene::Motion>(body, engine::scene::Motion{});
			}
			for (int warm = 0; warm < 8; warm++)
				Step();
		}

		void Step() {
			++Tick;
			World.ClearChanges();
			const float offset = (Tick % 2 == 0 ? 1.0f : -1.0f) * 0.25f;
			const size_t stride = PARTS / Moving;
			for (size_t index = 0; index < PARTS; index += stride)
				World.Set<engine::scene::Transform>(Parts[index], {CFrame(Home(index, offset))});
			engine::physics::SyncBroadphase(World);
			engine::physics::BroadPhase(World);
			for (size_t index = 0; index < BODIES; index++) {
				const auto hit = engine::physics::Raycast(
					World,
					engine::core::Ray{Home(index * 40, 0.0f) + Vector3{0, 5, 0}, Vector3{0, -1, 0}},
					20.0f
				);
				engine::testing::Consume(hit.has_value());
			}
			engine::testing::Consume(World.Resource<engine::physics::PhysicsWorld>()->Pairs().size());
		}
	};
}

using anchored_movers_bench::PARTS;
using anchored_movers_bench::Scene;

BENCH("20k anchored parts, 200 moving: sync, broadphase and 500 rays", 8) {
	static Scene scene(200);
	for (int step = 0; step < 8; step++)
		scene.Step();
}

BENCH("20k anchored parts, all moving: sync, broadphase and 500 rays", 4) {
	static Scene scene(PARTS);
	for (int step = 0; step < 4; step++)
		scene.Step();
}
