// Islands fall asleep whole and wake whole, in the step that disturbs them.

#include "fixtures/ConstraintWorld.hpp"

#include <engine/physics/BodyMotion.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.physics.sleep")

using namespace engine;
using Catch::Approx;
using physics::testing::ConstraintWorld;
using physics::testing::RATES;

namespace {
	const core::Vector3 HALF{0.5f, 0.5f, 0.5f};

	struct Yard : ConstraintWorld {
		ecs::Entity Floor;

		explicit Yard(float rate) : ConstraintWorld(rate) {
			Floor = Box({0, -0.5f, 0}, {20, 0.5f, 20}, 0.0f);
		}

		std::vector<ecs::Entity> Column(float x, int height) {
			std::vector<ecs::Entity> boxes;
			for (int at = 0; at < height; at++)
				boxes.push_back(Box({x, 0.5f + static_cast<float>(at), 0}, HALF, 1.0f));
			return boxes;
		}

		size_t Awake(const std::vector<ecs::Entity> &boxes) const {
			size_t count = 0;
			for (const ecs::Entity box : boxes)
				count += Physics().Sleeping(box) ? 0 : 1;
			return count;
		}

		// Steps until everything sleeps.
		void Settle() {
			for (float spent = 0.0f; spent < 6.0f && Store.Query<const scene::Motion>().Count() > 0;
				 spent += Delta)
				Step(10.0f);
			REQUIRE(Store.Query<const scene::Motion>().Count() == 0);
		}
	};
}

TEST_CASE("a column sleeps as one and a blow wakes all of it at once", "[physics][sleep]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		Yard yard(rate);
		const std::vector<ecs::Entity> struck = yard.Column(0.0f, 6);
		const std::vector<ecs::Entity> other = yard.Column(8.0f, 6);
		yard.Settle();
		CHECK(yard.Physics().Counters().SleepingIslands == 2);

		const ecs::Entity ball = yard.Box({-3, 2.5f, 0}, {0.25f, 0.25f, 0.25f}, 1.0f);
		yard.Store.Set(ball, scene::Motion{{8, 0, 0}, {}});
		size_t awake = 0;
		for (float spent = 0.0f; spent < 1.0f && awake == 0; spent += yard.Delta) {
			yard.Step(0.0f);
			awake = yard.Awake(struck);
		}
		CHECK(awake == struck.size());
		CHECK(yard.Awake(other) == 0);
		CHECK(yard.Physics().Counters().SleepingIslands == 1);
		// What the ball lost, the column and the floor's friction have.
		float carried = yard.Velocity(ball).X;
		for (const ecs::Entity box : struck)
			carried += yard.Velocity(box).X;
		CHECK(carried > 7.0f);
		CHECK(carried < 8.01f);
	}
}

TEST_CASE("a woken column that nothing pushes stays where it was", "[physics][sleep]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		Yard yard(rate);
		const std::vector<ecs::Entity> boxes = yard.Column(0.0f, 8);
		yard.Settle();
		std::vector<core::Vector3> before;
		for (const ecs::Entity box : boxes)
			before.push_back(yard.Frame(box).Position);

		REQUIRE(physics::SetSleeping(yard.Store, boxes[3], false));
		yard.Step(10.0f);
		CHECK(yard.Awake(boxes) == boxes.size());
		float fastest = 0.0f;
		for (int step = 0; step < 10; step++) {
			yard.Step(10.0f);
			for (const ecs::Entity box : boxes)
				fastest = std::max(fastest, yard.Velocity(box).Magnitude());
		}
		CHECK(fastest < 0.05f);
		yard.Settle();
		for (size_t at = 0; at < boxes.size(); at++)
			CHECK((yard.Frame(boxes[at]).Position - before[at]).Magnitude() < 2e-3f);
		CHECK(yard.Physics().Counters().SleepingIslands == 1);
	}
}

TEST_CASE("what a sleeper leans on wakes it by leaving", "[physics][sleep]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		// A box taken from the middle of a column.
		Yard yard(rate);
		const std::vector<ecs::Entity> boxes = yard.Column(0.0f, 5);
		// A chain hung from a beam, at rest from the start.
		const ecs::Entity beam = yard.Box({6, 9, 0}, HALF, 0.0f);
		std::vector<ecs::Entity> chain;
		ecs::Entity above = beam;
		for (int at = 0; at < 4; at++) {
			const ecs::Entity link = yard.Box({6, 7.5f - 1.5f * static_cast<float>(at), 0}, HALF, 1.0f);
			yard.Join(
				"BallSocketConstraint",
				yard.Attach(above, core::CFrame({0, -0.75f, 0})),
				yard.Attach(link, core::CFrame({0, 0.75f, 0})),
				[](scene::Constraint &) {}
			);
			chain.push_back(link);
			above = link;
		}
		yard.Settle();
		CHECK(yard.Physics().Counters().SleepingIslands == 2);

		yard.Store.Destroy(boxes[2]);
		yard.Run(0.75f, 10.0f);
		CHECK(yard.Frame(boxes[4]).Position.Y == Approx(3.5f).margin(0.02));
		CHECK(yard.Awake(chain) == 0);

		// A change to one link's joint wakes the whole chain.
		const ecs::Entity last = chain.back();
		REQUIRE(physics::ApplyImpulse(yard.Store, last, {0, 0, 2}));
		yard.Step(10.0f);
		CHECK(yard.Awake(chain) == chain.size());
	}
}
