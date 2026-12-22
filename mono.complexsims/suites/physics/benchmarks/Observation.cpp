// What the physics hook family costs while nobody records and while somebody
// does. Each pair of rows runs the same work, so their difference is the records.
//
// The first pair is the boundary by itself: "off" is the one branch a stage
// takes, "on" is one whole record. The tick is a small world on purpose, where
// the records are the largest share of a tick they can be.

#include "../tests/fixtures/SteppingScene.hpp"
// Private: a record is opened here without a stage around it.
#include "ObservationInternal.hpp"
#include "RootScope.hpp"

#include <engine/core/Hooks.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <memory>

TEST_SUITE_ID("engine.physics.bench.observation")

using engine::core::HookConsumer;
using engine::core::HookFamily;
using engine::core::HookMask;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Store;
using engine::physics::PhysicsWorld;
using engine::physics::testing::BuildScene;
using engine::physics::testing::Layout;
using engine::physics::testing::Tick;
using engine::testing::Consume;

namespace observation_bench {
	constexpr size_t RECORDS = 100000;
	constexpr size_t RAYS = 20000;
	constexpr size_t TICKS = 100;

	void Record(Store &store, bool on) {
		store.AskHooks(HookConsumer::Host, on ? HookMask{HookFamily::Physics} : HookMask{});
	}

	void Records(bool on) {
		static const std::unique_ptr<Store> store = [] {
			auto built = std::make_unique<Store>("physics.bench.observation.empty");
			engine::physics::PreparePhysicsWorld(*built, 4.0f);
			return built;
		}();
		Record(*store, on);
		const engine::physics::PhysicsScope scope = engine::physics::PrimaryScope(*store);
		for (size_t at = 0; at < RECORDS; at++) {
			engine::physics::StageRecord observed(
				*store, scope, engine::physics::PhysicsObservationBoundary::BroadPhase
			);
			Consume(static_cast<bool>(observed));
		}
	}

	// Each row steps its own copy of one scene, so both go through the same states.
	void Ticks(bool on) {
		static const std::unique_ptr<Store> scenes[2] = {
			BuildScene(Layout::Scattered, 64, 4.0f), BuildScene(Layout::Scattered, 64, 4.0f)
		};
		Store &store = *scenes[on ? 1 : 0];
		Record(store, on);
		for (size_t tick = 0; tick < TICKS; tick++)
			Tick(store);
		Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
	}

	void Rays(bool on) {
		static const std::unique_ptr<Store> store = [] {
			auto built = BuildScene(Layout::Scattered, 1000, 4.0f);
			Tick(*built);
			return built;
		}();
		Record(*store, on);
		size_t hits = 0;
		for (size_t at = 0; at < RAYS; at++) {
			const float x = static_cast<float>(at % 97) - 48.0f;
			const float z = static_cast<float>(at % 89) - 44.0f;
			const Ray down{Vector3{x, 20.0f, z}, Vector3{0.0f, -1.0f, 0.0f}};
			hits += engine::physics::Raycast(*store, down, 40.0f).has_value();
		}
		Consume(hits);
	}
}

using namespace observation_bench;

BENCH("Physics hooks off · one record", RECORDS) {
	Records(false);
}

BENCH("Physics hooks on · one record", RECORDS) {
	Records(true);
}

BENCH("Physics hooks off · tick of 64 bodies on a floor", TICKS) {
	Ticks(false);
}

BENCH("Physics hooks on · tick of 64 bodies on a floor", TICKS) {
	Ticks(true);
}

BENCH("Physics hooks off · one downward ray over 1000 bodies", RAYS) {
	Rays(false);
}

BENCH("Physics hooks on · one downward ray over 1000 bodies", RAYS) {
	Rays(true);
}
