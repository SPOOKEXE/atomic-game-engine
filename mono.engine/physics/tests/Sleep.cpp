// Islands fall asleep whole and wake whole, in the step that disturbs them.

#include "RigidSolverState.hpp"
#include "fixtures/ConstraintWorld.hpp"

#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <random>
#include <set>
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

TEST_CASE("a crowd that has gone to sleep gives back the memory it moved in", "[physics][sleep][memory]") {
	Yard yard(60.0f);
	(void)yard.Box({200, -0.5f, 0}, {80, 0.5f, 80}, 0.0f);
	std::vector<ecs::Entity> boxes;
	for (int at = 0; at < 4900; at++)
		boxes.push_back(yard.Box(
			{130.0f + 2.0f * static_cast<float>(at % 70), 0.5f, -70.0f + 2.0f * static_cast<float>(at / 70)},
			HALF,
			1.0f
		));
	yard.Step(10.0f);
	yard.Step(10.0f);
	const size_t busy = yard.Physics().MemoryStats().Total().RetainedBytes;
	yard.Settle();
	// Spare memory is judged every 120 steps on the busiest of them, so by the
	// end of the second such window one has passed with everything asleep.
	for (int step = 0; step < 240; step++)
		yard.Step(10.0f);
	const physics::PhysicsMemoryBytes quiet = yard.Physics().MemoryStats().Total();
	CHECK(quiet.RetainedBytes < busy - busy / 5);
	CHECK(quiet.RetainedBytes < quiet.LiveBytes * 2);

	// And all of it wakes and lies down again as if nothing had been cut.
	for (const ecs::Entity box : boxes)
		REQUIRE(physics::SetSleeping(yard.Store, box, false));
	yard.Step(10.0f);
	CHECK(yard.Awake(boxes) == boxes.size());
	yard.Settle();
	CHECK(yard.Frame(boxes.back()).Position.Y == Approx(0.5f).margin(0.02f));
}

TEST_CASE("sleeping sets keep their bodies and contacts through joins and renumbering", "[physics][sleep]") {
	// The table against a plain one that names each set by one of its bodies.
	struct Plain {
		std::set<uint64_t> Bodies;
		std::multiset<float> Contacts;
	};
	physics::RigidSolverState state;
	physics::SleepGroups &sleep = state.Sleep;
	std::map<uint64_t, Plain> sets;
	std::mt19937 random(7);
	const auto pick = [&](size_t below) { return random() % below; };
	uint64_t next = 1;
	size_t renumbered = 0;
	for (int turn = 0; turn < 12000; turn++) {
		const size_t action = sets.size() < 8 ? 1 : pick(10);
		const size_t ids = sleep.Merged.size();
		auto chosen = sets.begin();
		if (!sets.empty()) std::advance(chosen, pick(sets.size()));
		const auto groupOf = [&](const Plain &set) {
			return sleep.Find(sleep.Sleeper(ecs::Entity{*set.Bodies.begin()})->Island);
		};
		if (action < 4) {
			// Some bodies fall asleep, now and then against a set that sleeps.
			Plain made;
			uint32_t group = sleep.Open(1.0f / 60.0f);
			if (action == 0 && !sets.empty()) {
				group = sleep.Join(group, groupOf(chosen->second));
				made = chosen->second;
				sets.erase(chosen);
			}
			for (size_t count = 1 + pick(4); count > 0; count--) {
				const ecs::Entity body{next++};
				physics::RestingBody row{body};
				row.Island = group;
				sleep.Lay(row);
				made.Bodies.insert(body.Id);
				physics::ContactManifold manifold;
				manifold.A = body;
				manifold.B = ecs::Entity{1'000'000};
				const uint32_t points = static_cast<uint32_t>(pick(5));
				const auto kept = sleep.Keep(group, manifold, points, {});
				for (physics::DormantPoint &point : kept) {
					point.Normal = static_cast<float>(random() % 1000);
					made.Contacts.insert(point.Normal);
				}
			}
			sets.emplace(*made.Bodies.begin(), made);
		} else if (action < 8) {
			// One wakes whole.
			const uint32_t group = groupOf(chosen->second);
			std::vector<physics::RestingBody> bodies;
			std::multiset<float> found;
			sleep.Release(group, [&](uint32_t slot) {
				const physics::DormantContact &contact = sleep.Contacts[slot];
				for (uint32_t at = 0; at < contact.PointCount; at++)
					found.insert(sleep.Points[contact.FirstPoint + at].Normal);
			});
			sleep.LiftAll(group, bodies);
			sleep.Delta[group] = -1.0f;
			sleep.Live--;
			std::set<uint64_t> named;
			for (const physics::RestingBody &body : bodies)
				named.insert(body.Owner.Id);
			REQUIRE(named == chosen->second.Bodies);
			REQUIRE(found == chosen->second.Contacts);
			sets.erase(chosen);
		} else if (chosen->second.Bodies.size() > 1) {
			// One body is taken out and its set sleeps on.
			const uint64_t last = *chosen->second.Bodies.rbegin();
			REQUIRE(sleep.Lift(ecs::Entity{last}));
			CHECK_FALSE(sleep.Lift(ecs::Entity{last}));
			chosen->second.Bodies.erase(last);
		}
		physics::CompactIslands(state);
		renumbered += sleep.Merged.size() < ids;
	}
	CHECK(renumbered >= 1);
	size_t bodies = 0, contacts = 0;
	for (const auto &[first, set] : sets)
		bodies += set.Bodies.size();
	sleep.Pairs.Each(ecs::Entity{1'000'000}, [&](uint32_t) { contacts++; });
	CHECK(sleep.Slots.Size() == bodies);
	CHECK(contacts == sleep.Pairs.Size());
	CHECK(sleep.Live == sets.size());
	// Slots are used again, so the table is the size of its busiest moment.
	CHECK(sleep.Bodies.size() < next / 4);
}

TEST_CASE("with sleep in moving islands, a still column sleeps beside a sliding box", "[physics][sleep]") {
	// A heavy plank with a column at one end and a box sliding along the other:
	// one island, part of it still. Off, the column waits for the box. On, it
	// sleeps while the plank, which the box touches, stays awake between them;
	// the box ends where it would have; and a blow on the column or a shove of
	// the plank under it wakes it.
	enum class Then { Settle, Strike, Shove };
	struct Run {
		bool PartSlept = false;
		bool Woke = false;
		core::Vector3 SliderEnd;
	};
	const auto play = [](float rate, bool on, Then then) {
		Yard yard(rate);
		physics::SetSleepInMovingIslands(yard.Store, on);
		const ecs::Entity plank = yard.Box({0, 0.25f, 0}, {3, 0.25f, 1}, 50.0f);
		std::vector<ecs::Entity> column;
		for (int at = 0; at < 3; at++)
			column.push_back(yard.Box({2.4f, 1.0f + static_cast<float>(at), 0}, HALF, 1.0f));
		const ecs::Entity slider = yard.Box({-2.4f, 1.0f, 0}, HALF, 1.0f);
		yard.Store.Set(slider, scene::Motion{{5, 0, 0}, {}});
		Run run;
		for (float spent = 0.0f; spent < 1.5f && !run.PartSlept; spent += yard.Delta) {
			yard.Step(10.0f);
			run.PartSlept = yard.Awake(column) == 0 && !yard.Physics().Sleeping(plank) &&
							yard.Velocity(slider).Magnitude() > 0.5f;
		}
		if (then == Then::Shove) {
			if (!run.PartSlept) return run;
			REQUIRE(physics::ApplyImpulse(yard.Store, plank, {0, 0, 25}));
			for (int step = 0; step < 3 && !run.Woke; step++) {
				yard.Step(10.0f);
				run.Woke = yard.Awake(column) == column.size();
			}
			return run;
		}
		yard.Settle();
		run.SliderEnd = yard.Frame(slider).Position;
		if (then == Then::Strike) {
			const ecs::Entity ball = yard.Box({5, 3.0f, 0}, {0.25f, 0.25f, 0.25f}, 1.0f);
			yard.Store.Set(ball, scene::Motion{{-8, 0, 0}, {}});
			for (float spent = 0.0f; spent < 1.0f && !run.Woke; spent += yard.Delta) {
				yard.Step(10.0f);
				run.Woke = yard.Awake(column) == column.size();
			}
		}
		return run;
	};
	for (const float rate : RATES) {
		INFO("rate " << rate);
		const Run off = play(rate, false, Then::Settle);
		const Run on = play(rate, true, Then::Strike);
		const Run shoved = play(rate, true, Then::Shove);
		CHECK_FALSE(off.PartSlept);
		CHECK(on.PartSlept);
		CHECK((on.SliderEnd - off.SliderEnd).Magnitude() < 0.05f);
		CHECK(on.Woke);
		CHECK(shoved.PartSlept);
		CHECK(shoved.Woke);
	}
}
