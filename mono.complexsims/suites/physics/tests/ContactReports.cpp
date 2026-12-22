#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/ContactReport.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/ContactReporting.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.physics.contactreports")
TEST_DEPENDS("engine.physics.contactresponse")
// The transitions a report adds its numbers to.
TEST_DEPENDS("engine.physics.solver")

using namespace engine;
using Catch::Approx;
using core::Name;
using core::Vector3;
using ecs::Entity;
using physics::ContactReport;
using physics::ContactReportKind;
using physics::PhysicsWorld;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	struct World {
		ecs::Store Store{"physics.contactreports"};
		ecs::Scheduler Scheduler;

		World() {
			physics::PreparePhysicsWorld(Store, 4.0f);
			physics::RegisterPhysicsSystems(Scheduler);
		}

		Entity Part(const Vector3 &position, const Vector3 &extent, bool anchored, bool trigger = false) {
			const Entity entity = Store.Create();
			Store.Set(entity, scene::Transform{core::CFrame{position}});
			scene::Collider collider;
			collider.Extent = extent;
			collider.Trigger = trigger;
			Store.Set(entity, collider);
			Store.Set(entity, scene::RigidBody{});
			if (!anchored) {
				Store.Set(entity, scene::Simulated{});
				Store.Set(entity, scene::Motion{});
			}
			return entity;
		}

		std::vector<ContactReport> Tick() {
			Scheduler.Tick(Store, TICK);
			const auto reports = Physics().Reports();
			return {reports.begin(), reports.end()};
		}

		const PhysicsWorld &Physics() const {
			return *Store.Resource<PhysicsWorld>();
		}
	};

	size_t Count(const std::vector<ContactReport> &reports, ContactReportKind kind) {
		return static_cast<size_t>(std::count_if(reports.begin(), reports.end(), [&](const auto &report) {
			return report.Kind == kind;
		}));
	}
}

TEST_CASE("a report says where, how hard and between what", "[physics][contactreports]") {
	World world;
	const Entity floor = world.Part({0, -0.5f, 0}, {5, 0.5f, 5}, true);
	const Entity crate = world.Part({0, 0.52f, 0}, {0.5f, 0.5f, 0.5f}, false);
	world.Store.Set(floor, scene::Surface{Name("test.stone")});
	world.Store.Set(crate, scene::Surface{Name("test.wood")});
	world.Store.GetMutable<scene::RigidBody>(crate)->Mass = 3.0f;
	// The crate asks for everything, with a threshold its landing crosses and
	// its own weight does not.
	scene::ContactReporting all;
	all.Persisted = true;
	all.ImpulseThreshold = 5.0f;
	world.Store.Set(crate, all);
	REQUIRE(physics::SetLinearVelocity(world.Store, crate, {1, -4, 0}));

	std::vector<ContactReport> landing;
	for (int tick = 0; tick < 4 && landing.empty(); tick++)
		landing = world.Tick();
	REQUIRE(landing.size() == 2);
	CHECK(landing[0].Kind == ContactReportKind::Began);
	CHECK(landing[1].Kind == ContactReportKind::Impact);
	const ContactReport &report = landing[0];
	CHECK(report.A == floor);
	CHECK(report.B == crate);
	CHECK_FALSE(report.Overlap);
	CHECK(report.MaterialA == Name("test.stone"));
	CHECK(report.MaterialB == Name("test.wood"));
	CHECK(report.Normal.Y == Approx(1.0f));
	CHECK(report.Point.Y == Approx(0.0f).margin(0.08f));
	CHECK(report.RelativeVelocity.X == Approx(1.0f));
	CHECK(report.RelativeVelocity.Y == Approx(-4.0f));
	// What the push did to three kilograms, beside what gravity added.
	const float rise = world.Store.Get<scene::Motion>(crate)->Linear.Y;
	CHECK(report.NormalImpulse == Approx(3.0f * (rise + 4.0f)).epsilon(0.1f));
	CHECK(rise > -2.0f);
	CHECK(report.TangentImpulse > 0.5f);

	// Still touching: one report a tick, and no second impact.
	const uint64_t after = world.Physics().FirstReport() + landing.size();
	const std::vector<ContactReport> resting = world.Tick();
	REQUIRE(resting.size() == 1);
	CHECK(resting[0].Kind == ContactReportKind::Persisted);
	CHECK(world.Physics().FirstReport() == after);

	// Either side can silence beginnings and endings.
	scene::ContactReporting quiet;
	quiet.Ended = false;
	world.Store.Set(crate, quiet);
	CHECK(world.Tick().empty());
	REQUIRE(physics::SetLinearVelocity(world.Store, crate, {0, 5, 0}));
	for (int tick = 0; tick < 5; tick++)
		CHECK(world.Tick().empty());
	REQUIRE(world.Physics().Manifolds().empty());
}

TEST_CASE("a pair that stops for any reason ends once", "[physics][contactreports]") {
	World world;
	// One walker in one zone each, every one ended another way.
	struct Visit {
		Entity Zone;
		Entity Walker;
		size_t Ended = 0;
	};
	std::vector<Visit> visits;
	for (int at = 0; at < 4; at++) {
		const float x = static_cast<float>(at) * 10.0f;
		visits.push_back(
			{world.Part({x, 0, 0}, {1, 1, 1}, true, true), world.Part({x, 0, 0}, {0.5f, 0.5f, 0.5f}, false)}
		);
	}
	const std::vector<ContactReport> entered = world.Tick();
	REQUIRE(Count(entered, ContactReportKind::Began) == 4);
	CHECK(std::all_of(entered.begin(), entered.end(), [](const auto &report) { return report.Overlap; }));
	CHECK(world.Tick().empty());

	world.Store.Destroy(visits[0].Zone);
	scene::Collider silent = *world.Store.Get<scene::Collider>(visits[1].Walker);
	silent.TouchDisabled = true;
	world.Store.Set(visits[1].Walker, silent);
	world.Store.Set(visits[2].Walker, scene::Transform{core::CFrame{Vector3{20, 50, 0}}});
	// The zone turns solid, so the overlap ends and a contact begins.
	scene::Collider solid = *world.Store.Get<scene::Collider>(visits[3].Zone);
	solid.Trigger = false;
	world.Store.Set(visits[3].Zone, solid);

	size_t solidBegan = 0;
	for (int tick = 0; tick < 3; tick++) {
		for (const ContactReport &report : world.Tick()) {
			for (Visit &visit : visits) {
				if (report.A != visit.Zone || report.B != visit.Walker) continue;
				if (report.Kind == ContactReportKind::Ended && report.Overlap) visit.Ended++;
				if (report.Kind == ContactReportKind::Began && !report.Overlap) solidBegan++;
			}
		}
	}
	for (const Visit &visit : visits)
		CHECK(visit.Ended == 1);
	CHECK(solidBegan == 1);
}

TEST_CASE("sleepers touch until something ends it, and end once", "[physics][contactreports]") {
	World world;
	// One box asleep on a floor each, and five things that may happen to it.
	enum { LEFT_ALONE, SILENCED, FLOOR_GONE, FLOOR_MOVED, LIFTED, STIRRED, COUNT };
	struct Rest {
		Entity Floor;
		Entity Box;
		// Ticks it was said to touch, as an event or as a pair at rest.
		size_t Touched = 0;
		size_t Ended = 0;
		size_t Reported = 0;
	};
	std::vector<Rest> rests;
	for (int at = 0; at < COUNT; at++) {
		const float x = static_cast<float>(at) * 10.0f;
		rests.push_back(
			{world.Part({x, -0.5f, 0}, {2, 0.5f, 2}, true),
			 world.Part({x, 0.499f, 0}, {0.5f, 0.5f, 0.5f}, false)}
		);
	}
	(void)world.Tick();
	for (const Rest &rest : rests)
		REQUIRE(physics::SetSleeping(world.Store, rest.Box, true));

	const auto tick = [&](int ticks) {
		for (int at = 0; at < ticks; at++) {
			const std::vector<ContactReport> reports = world.Tick();
			const auto events = world.Physics().Events();
			CHECK(std::is_sorted(events.begin(), events.end(), [](const auto &a, const auto &b) {
				return std::pair{a.A.Id, a.B.Id} < std::pair{b.A.Id, b.B.Id};
			}));
			for (Rest &rest : rests) {
				rest.Touched += world.Physics().RestsAgainst(rest.Box, rest.Floor);
				for (const physics::ContactEvent &event : events) {
					if (event.A != rest.Floor || event.B != rest.Box) continue;
					rest.Touched += event.Phase == physics::ContactPhase::Persisted;
					rest.Ended += event.Phase == physics::ContactPhase::Ended;
				}
				for (const ContactReport &report : reports)
					rest.Reported += report.A == rest.Floor && report.B == rest.Box &&
									 report.Kind == ContactReportKind::Ended;
			}
		}
	};
	tick(10);
	for (const Rest &rest : rests) {
		CHECK(rest.Touched == 10);
		CHECK(physics::Sleeping(world.Store, rest.Box));
	}

	CHECK(world.Physics().RestingPairs() == COUNT);

	// Alone in its step: the sleepers' places do not change with it.
	scene::Collider silent = *world.Store.Get<scene::Collider>(rests[SILENCED].Box);
	silent.TouchDisabled = true;
	world.Store.Set(rests[SILENCED].Box, silent);
	tick(1);
	CHECK(rests[SILENCED].Ended == 1);
	world.Store.Set(rests[FLOOR_MOVED].Floor, scene::Transform{core::CFrame{Vector3{30, -50, 0}}});
	tick(2);
	CHECK(rests[FLOOR_MOVED].Ended == 1);
	world.Store.Destroy(rests[FLOOR_GONE].Floor);
	world.Store.Set(rests[LIFTED].Box, scene::Transform{core::CFrame{Vector3{40, 50, 0}}});
	REQUIRE(physics::SetSleeping(world.Store, rests[STIRRED].Box, false));
	tick(10);

	for (int at = 0; at < COUNT; at++) {
		INFO("case " << at);
		const bool stays = at == LEFT_ALONE || at == STIRRED;
		CHECK(rests[at].Ended == (stays ? 0 : 1));
		CHECK(rests[at].Reported == rests[at].Ended);
		if (stays) CHECK(rests[at].Touched == 23);
	}
}

TEST_CASE(
	"a flood of contacts is cut short, counted and the same on any workers", "[physics][contactreports]"
) {
	const auto run = [] {
		World world;
		// Every walker stands in every zone.
		std::vector<Entity> walkers;
		for (int at = 0; at < 150; at++)
			(void)world.Part({0, 0, 0}, {2, 2, 2}, true, true);
		for (int at = 0; at < 150; at++)
			walkers.push_back(world.Part({0, 0, 0}, {0.5f, 0.5f, 0.5f}, false, true));
		// Walkers are triggers too and overlap each other.
		const size_t pairs = 150 * 150 + 150 * 149 / 2;

		std::vector<ContactReport> reports = world.Tick();
		CHECK(reports.size() == physics::MAXIMUM_CONTACT_REPORTS);
		CHECK(world.Physics().DroppedReports() == pairs - physics::MAXIMUM_CONTACT_REPORTS);
		CHECK(world.Physics().Manifolds().size() == pairs);

		// Only a beginning that was delivered is owed an ending.
		for (const Entity walker : walkers)
			world.Store.Destroy(walker);
		const std::vector<ContactReport> ended = world.Tick();
		CHECK(ended.size() == physics::MAXIMUM_CONTACT_REPORTS);
		CHECK(Count(ended, ContactReportKind::Ended) == ended.size());
		reports.insert(reports.end(), ended.begin(), ended.end());
		return reports;
	};
	const std::vector<ContactReport> first = run();
	const bool owned = parallel::Jobs::WorkerCount() == 0;
	if (owned) parallel::Jobs::Start(3);
	const std::vector<ContactReport> second = run();
	if (owned) parallel::Jobs::Stop();

	REQUIRE(first.size() == second.size());
	for (size_t at = 0; at < first.size(); at++) {
		const bool same = first[at].A == second[at].A && first[at].B == second[at].B &&
						  first[at].Kind == second[at].Kind && first[at].Feature == second[at].Feature &&
						  first[at].Point == second[at].Point;
		if (!same) FAIL_CHECK("report " << at);
	}
}
