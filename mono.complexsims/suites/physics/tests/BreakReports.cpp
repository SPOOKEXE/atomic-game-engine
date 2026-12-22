#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/BreakReport.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.physics.breakreports")
TEST_DEPENDS("engine.physics.contactreports")
TEST_DEPENDS("engine.scene.breakgroup")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Name;
using core::Vector3;
using ecs::Entity;
using physics::BreakReport;
using physics::BreakReportKind;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	struct World {
		ecs::Store Store{"physics.breakreports"};
		ecs::Scheduler Scheduler;
		Entity Workspace;
		Entity Group;
		Entity Floor;

		World() {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			physics::PreparePhysicsWorld(Store, 4.0f);
			physics::RegisterPhysicsSystems(Scheduler);
			scene::InstallServices(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Scheduler);
			Workspace = scene::WorkspaceOf(Store);
			Floor = Box({0, -0.5f, 0}, {40, 1, 40}, 1.0f, true);
			Group = Store.CreateInstance(ecs::Classes::Find(Name("BreakGroup")), "Wall");
			REQUIRE(Store.SetParent(Group, Workspace));
		}

		Entity Box(const Vector3 &position, const Vector3 &size, float mass, bool anchored) {
			scene::PartDesc description;
			description.Frame = CFrame{position};
			description.Size = size;
			description.Simulated = !anchored;
			const Entity part = scene::MakePart(Store, description);
			Store.GetMutable<scene::RigidBody>(part)->Mass = mass;
			REQUIRE(Store.SetParent(part, Workspace));
			return part;
		}

		// A wall six wide and four high, each piece half a kilogram to break off.
		void Wall(const scene::BreakLimits &limits) {
			const Entity whole = Box({0, 2, 0}, {6, 4, 0.5f}, 48.0f, true);
			Store.Set(whole, limits);
			REQUIRE(scene::BakePieces(Store, Group, whole, {6, 4, 1}, Floor) == 24);
		}

		std::vector<BreakReport> Tick() {
			Scheduler.Tick(Store, TICK);
			const auto reports = physics::BreakReports(Store);
			return {reports.begin(), reports.end()};
		}

		size_t Fallen() {
			return Store.CountMatching<const scene::FallenPiece>();
		}
	};

	// The destruction lines the host's log gets while this is attached.
	struct LimitLines {
		std::vector<std::string> Lines;
		spdlog::sink_ptr Sink;
		LimitLines() {
			Sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[this](const spdlog::details::log_msg &entry) {
					const std::string line(entry.payload.data(), entry.payload.size());
					if (line.find("destruction: ") != std::string::npos) Lines.push_back(line);
				}
			);
			engine::core::Log::Logger().sinks().push_back(Sink);
		}
		~LimitLines() {
			std::erase(engine::core::Log::Logger().sinks(), Sink);
		}
		LimitLines(const LimitLines &) = delete;
		LimitLines &operator=(const LimitLines &) = delete;

		size_t With(const std::string &text) const {
			return static_cast<size_t>(
				std::count_if(Lines.begin(), Lines.end(), [&](const std::string &line) {
					return line.find(text) != std::string::npos;
				})
			);
		}
	};
}

TEST_CASE("a ball breaks the piece it hits and goes on through the hole", "[physics][breakreports]") {
	World world;
	world.Wall({20.0f, 0.0f, 0.0f});
	const Entity ball = world.Box({0.5f, 1.75f, 3.0f}, {0.6f, 0.6f, 0.6f}, 10.0f, false);
	REQUIRE(physics::SetLinearVelocity(world.Store, ball, {0, 0, -12}));

	std::vector<BreakReport> first;
	for (int tick = 0; tick < 30 && first.empty(); tick++)
		first = world.Tick();
	REQUIRE(first.size() == 1);
	const BreakReport &report = first[0];
	CHECK(report.Kind == BreakReportKind::Impact);
	CHECK(report.Other == ball);
	CHECK(scene::BreakGroupOf(world.Store, report.Part) == world.Group);
	CHECK(report.Normal.Z == Approx(-1.0f));
	CHECK(report.Point.Z == Approx(0.25f).margin(0.2f));
	CHECK(report.Impulse >= 20.0f);
	CHECK(report.Speed == Approx(12.0f).epsilon(0.05f));
	// Ten kilograms against something that does not move.
	CHECK(report.Energy == Approx(0.5f * 10.0f * report.Speed * report.Speed).epsilon(0.01f));
	// The piece is let go the same tick, with the push and no faster than the ball was.
	CHECK(world.Fallen() == 1);
	REQUIRE(world.Store.Has<scene::Simulated>(report.Part));
	const float left = physics::LinearVelocity(world.Store, report.Part).Z;
	CHECK(left < -5.0f);
	CHECK(left >= -report.Speed - 0.01f);
	// One report for the blow, and the wall around the hole still stands.
	for (int tick = 0; tick < 120; tick++)
		(void)world.Tick();
	CHECK(world.Store.Get<scene::Transform>(report.Part)->Frame.Position.Z < -1.0f);
	CHECK(world.Fallen() < 6);
	CHECK(physics::DroppedBreakReports(world.Store) == 0);
}

TEST_CASE("a load has to last before it breaks a piece, asleep or not", "[physics][breakreports]") {
	World world;
	const Entity shelf = world.Box({0, 3, 0}, {3, 0.5f, 3}, 1.0f, true);
	world.Store.Set(shelf, scene::BreakLimits{0.0f, 300.0f, 2.0f});
	REQUIRE(world.Store.SetParent(shelf, world.Group));
	// Four hundred newtons of crate, which is asleep long before two seconds.
	const Entity crate = world.Box({0, 3.76f, 0}, {1, 1, 1}, 40.0f, false);

	std::vector<BreakReport> told;
	int ticks = 0;
	bool slept = false;
	for (; ticks < 240 && told.empty(); ticks++) {
		told = world.Tick();
		slept = slept || physics::Sleeping(world.Store, crate);
	}
	REQUIRE(told.size() == 1);
	CHECK(slept);
	CHECK(told[0].Kind == BreakReportKind::Stress);
	CHECK(told[0].Part == shelf);
	CHECK(told[0].Force == Approx(40.0f * 9.81f).epsilon(0.1f));
	CHECK(told[0].Seconds == Approx(2.0f).margin(TICK));
	CHECK(ticks >= 119);
	CHECK(ticks < 150);
	// The shelf is gone from under it, and the crate notices.
	for (int tick = 0; tick < 120; tick++)
		(void)world.Tick();
	CHECK(world.Store.Get<scene::Transform>(crate)->Frame.Position.Y < 2.0f);

	// A group that is not automatic hears and does nothing.
	World quiet;
	scene::BreakGroup policy;
	policy.Automatic = false;
	quiet.Store.Set(quiet.Group, policy);
	quiet.Wall({20.0f, 0.0f, 0.0f});
	const Entity ball = quiet.Box({0.5f, 1.5f, 3.0f}, {0.6f, 0.6f, 0.6f}, 10.0f, false);
	REQUIRE(physics::SetLinearVelocity(quiet.Store, ball, {0, 0, -12}));
	size_t heard = 0;
	for (int tick = 0; tick < 60; tick++)
		heard += quiet.Tick().size();
	CHECK(heard >= 1);
	CHECK(quiet.Fallen() == 0);
}

TEST_CASE(
	"a collapse is the same for any worker count and stays inside its limits", "[physics][breakreports]"
) {
	struct Outcome {
		std::vector<uint64_t> Reports;
		std::vector<Vector3> Places;
		std::vector<float> Turns;
		bool operator==(const Outcome &) const = default;
	};
	const auto run = [](uint32_t workers) {
		parallel::Jobs::Start(workers);
		Outcome outcome;
		{
			World world;
			world.Store.SetResource(scene::DestructionLimits{.PiecesPerTick = 4, .FallenPieces = 12});
			scene::BreakGroup policy;
			policy.DebrisLifetime = 1.0f;
			world.Store.Set(world.Group, policy);
			world.Wall({8.0f, 0.0f, 0.0f});
			for (int at = 0; at < 6; at++) {
				const float x = static_cast<float>(at) - 2.5f;
				const Entity ball = world.Box({x, 0.5f, 3.0f}, {0.6f, 0.6f, 0.6f}, 20.0f, false);
				REQUIRE(physics::SetLinearVelocity(world.Store, ball, {0, 0, -15}));
			}
			for (int tick = 0; tick < 240; tick++) {
				for (const BreakReport &report : world.Tick()) {
					outcome.Reports.push_back(report.Part.Id);
					outcome.Reports.push_back(report.Tick);
				}
				CHECK(world.Fallen() <= 12);
			}
			const auto &state = *world.Store.Resource<scene::DestructionState>();
			CHECK(state.Released + state.Removed == 24);
			CHECK(state.Removed > 0);
			CHECK(world.Fallen() == 0);
			world.Store.Each<const scene::Transform, const scene::Simulated>(
				[&](Entity, const scene::Transform &placed, const scene::Simulated &) {
					outcome.Places.push_back(placed.Frame.Position);
					const auto turn = placed.Frame.Rotation();
					outcome.Turns.insert(outcome.Turns.end(), {turn.w, turn.x, turn.y, turn.z});
				}
			);
		}
		parallel::Jobs::Stop();
		return outcome;
	};
	const Outcome one = run(1);
	CHECK_FALSE(one.Reports.empty());
	CHECK(one == run(2));
	CHECK(one == run(5));
}

TEST_CASE("break reports past a tick's cap reach the host's log as one line", "[physics][breakreports]") {
	World world;
	LimitLines log;
	// More crates than a tick has reports for, each too weak for its own weight.
	constexpr int SIDE = 34;
	static_assert(SIDE * SIDE > static_cast<int>(physics::MAXIMUM_BREAK_REPORTS));
	const float middle = static_cast<float>(SIDE - 1) * 0.5f;
	std::vector<Entity> crates;
	for (int at = 0; at < SIDE * SIDE; at++)
		crates.push_back(world.Box(
			{static_cast<float>(at % SIDE) - middle, 0.25f, static_cast<float>(at / SIDE) - middle},
			{0.5f, 0.5f, 0.5f},
			1.0f,
			false
		));
	// The body budget grows to take all of them within a few ticks.
	for (int tick = 0; tick < 5; tick++)
		(void)world.Tick();
	for (const Entity crate : crates)
		world.Store.Set(crate, scene::BreakLimits{0.0f, 1.0f, 0.0f});
	size_t most = 0;
	for (int tick = 0; tick < 30; tick++)
		most = std::max(most, world.Tick().size());
	CHECK(most == physics::MAXIMUM_BREAK_REPORTS);
	const uint64_t dropped = physics::DroppedBreakReports(world.Store);
	CHECK(dropped > 0);
	REQUIRE(log.Lines.size() == 1);
	CHECK(log.With("the break report cap dropped ") == 1);
	CHECK(log.With(" report(s) of part ") == 1);
}

// A long run of hostile content: a group over its piece limit, limits that are
// not numbers or below zero, welds to removed parts and to themselves, and
// rounds of walls shot down and cleared away. Every limit holds each tick, the
// host's log gets a bounded number of lines, and the world gives back what each
// round took. Run with `just physics-destruction-soak`.
TEST_CASE("destruction stays bounded under hostile content, round after round", "[.][destruction-soak]") {
	World world;
	LimitLines log;
	constexpr scene::DestructionLimits LIMITS{.PiecesPerTick = 16, .FallenPieces = 96, .GroupPieces = 200};
	world.Store.SetResource(LIMITS);
	const size_t parts = world.Store.CountMatching<const scene::Transform>();
	const auto stats = [&] {
		return physics::PhysicsWorldOfRoot(world.Store, ecs::NULL_ENTITY)->MemoryStats().Total();
	};
	size_t retained = 0;
	uint64_t refused = 0;

	for (int round = 0; round < 12; round++) {
		const Entity group = world.Store.CreateInstance(ecs::Classes::Find(Name("BreakGroup")), "Round");
		REQUIRE(world.Store.SetParent(group, world.Workspace));
		scene::BreakGroup policy;
		policy.DebrisLifetime = 1.5f;
		world.Store.Set(group, policy);
		// Two walls of 128 pieces in one group: over `GroupPieces`, so it refuses to break.
		for (const float z : {0.0f, -4.0f}) {
			const Entity whole = world.Box({0, 2, z}, {16, 4, 0.5f}, 128.0f, true);
			world.Store.Set(whole, scene::BreakLimits{5.0f, 0.0f, 0.0f});
			REQUIRE(scene::BakePieces(world.Store, group, whole, {16, 8, 1}, world.Floor) == 128);
		}
		CHECK(scene::BreakPieces(world.Store, group, {}).Refused);
		// A wall in its own group that does break.
		const Entity wall = world.Store.CreateInstance(ecs::Classes::Find(Name("BreakGroup")), "Wall");
		REQUIRE(world.Store.SetParent(wall, world.Workspace));
		world.Store.Set(wall, policy);
		const Entity whole = world.Box({0, 2, 6}, {12, 4, 0.5f}, 96.0f, true);
		world.Store.Set(whole, scene::BreakLimits{5.0f, 0.0f, 0.0f});
		REQUIRE(scene::BakePieces(world.Store, wall, whole, {12, 8, 1}, world.Floor) == 96);
		// Limits that are no limit at all, on parts that are struck.
		const float nan = std::numeric_limits<float>::quiet_NaN();
		std::vector<Entity> odd;
		for (const scene::BreakLimits limits :
			 {scene::BreakLimits{nan, nan, nan},
			  scene::BreakLimits{-1.0f, -1.0f, -1.0f},
			  scene::BreakLimits{std::numeric_limits<float>::infinity(), nan, -2.0f}}) {
			const Entity part =
				world.Box({-12.0f + 3.0f * static_cast<float>(odd.size()), 1, 10}, {2, 2, 2}, 1, true);
			world.Store.Set(part, limits);
			REQUIRE(world.Store.SetParent(part, wall));
			odd.push_back(part);
		}
		// Welds to a part that is gone and to the part itself.
		const Entity gone = world.Box({20, 1, 20}, {1, 1, 1}, 1, false);
		world.Store.DestroyInstance(gone);
		for (const Entity other : {gone, odd[0]}) {
			const Entity weld =
				world.Store.CreateInstance(ecs::Classes::Find(Name("WeldConstraint")), "WeldConstraint");
			world.Store.Set(weld, scene::WeldConstraint{odd[0], other});
			REQUIRE(world.Store.SetParent(weld, odd[0]));
		}
		// Balls at everything.
		std::vector<Entity> balls;
		for (int at = 0; at < 60; at++) {
			const float x = static_cast<float>(at % 15) - 7.0f;
			const float y = 0.5f + static_cast<float>(at / 15);
			const Entity ball = world.Box({x, y, 10.0f}, {0.6f, 0.6f, 0.6f}, 20.0f, false);
			REQUIRE(physics::SetLinearVelocity(world.Store, ball, {0, 0, -18}));
			balls.push_back(ball);
		}
		for (int at = 0; at < 3; at++) {
			const Entity ball =
				world.Box({-12.0f + 3.0f * static_cast<float>(at), 1, 14}, {0.6f, 0.6f, 0.6f}, 50.0f, false);
			REQUIRE(physics::SetLinearVelocity(world.Store, ball, {0, 0, -25}));
			balls.push_back(ball);
		}

		for (int tick = 0; tick < 240; tick++) {
			const std::vector<BreakReport> reports = world.Tick();
			CHECK(reports.size() <= physics::MAXIMUM_BREAK_REPORTS);
			for (const BreakReport &report : reports)
				CHECK(std::find(odd.begin(), odd.end(), report.Part) == odd.end());
			CHECK(world.Fallen() <= LIMITS.FallenPieces);
			CHECK(world.Store.Resource<scene::DestructionState>()->TickPieces <= LIMITS.PiecesPerTick);
		}
		const auto &state = *world.Store.Resource<scene::DestructionState>();
		CHECK(state.Released > 0);
		// Each blow on the large group is refused again, and none of it falls.
		CHECK(state.Refused > refused);
		refused = state.Refused;
		size_t fellFromLarge = 0;
		world.Store.Each<const scene::FallenPiece>([&](Entity piece, const scene::FallenPiece &) {
			fellFromLarge += scene::BreakGroupOf(world.Store, piece) == group ? 1 : 0;
		});
		CHECK(fellFromLarge == 0);

		// Clear the round away; the world is back to where it started.
		for (const Entity ball : balls)
			if (world.Store.Alive(ball)) world.Store.DestroyInstance(ball);
		world.Store.DestroyInstance(group);
		world.Store.DestroyInstance(wall);
		for (int tick = 0; tick < 4; tick++)
			(void)world.Tick();
		CHECK(world.Store.CountMatching<const scene::Transform>() == parts);
		CHECK(world.Fallen() == 0);
		const size_t now = stats().RetainedBytes;
		if (round == 2) retained = now;
		if (round > 2) CHECK(now <= retained + retained / 4);
	}

	// One line for the host's own limits, and the large group's refusals and
	// the work put off, each at most once in ten seconds.
	const auto &state = *world.Store.Resource<scene::DestructionState>();
	const double seconds = static_cast<double>(world.Store.Time().Tick) * static_cast<double>(TICK);
	const size_t windows = static_cast<size_t>(seconds / scene::DESTRUCTION_RECORD_SECONDS) + 1;
	CHECK(log.Lines.size() == state.Records);
	CHECK(log.With("changed") == 1);
	CHECK(log.With("refused") >= 2);
	CHECK(log.With("put off") >= 2);
	for (const char *limit :
		 {"refused", "put off", "FallenPieces 96 removed", "MaximumDebris removed", "report cap"})
		CHECK(log.With(limit) <= windows);
	CHECK(state.Refused > log.With("refused") * 10);
}
