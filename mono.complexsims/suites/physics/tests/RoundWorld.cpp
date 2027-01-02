// Up that is not +Y: a capsule on walls, on ceilings and round a ball, bodies that fall
// to the middle of a round body and rest there, and a `GravityController` that has its own
// way down.
//
// What a character's controller does with it is `engine.game.roundcharacters`.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/physics/OwnedStep.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.physics.roundworld")
TEST_TIER("fast")
TEST_DEPENDS("engine.physics.movecharacter")
TEST_DEPENDS("engine.scene.gravitycontroller")

using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::Collider;
using engine::scene::PartDesc;
using engine::scene::ShapeKind;

namespace {
	constexpr float TICK = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;
	constexpr float FEET = 2.5f;

	Collider Capsule() {
		Collider capsule;
		capsule.Shape = ShapeKind::Capsule;
		capsule.Extent = Vector3{1.0f, 1.5f, 1.0f};
		return capsule;
	}

	struct Step {
		Vector3 Position;
		Vector3 Normal;
		bool Grounded = false;
		bool Stepped = false;
	};

	// A walk over a floor with a ledge, a ramp and a face too steep to climb, all of it
	// turned by `turn`, and told back as if it had not been.
	std::vector<Step> Course(const CFrame &turn) {
		Store rows("physics.roundworld");
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(rows);
		engine::physics::PreparePhysicsWorld(rows);
		const auto box = [&](const Vector3 &size, const CFrame &frame) {
			PartDesc desc;
			desc.Size = size;
			desc.Frame = turn * frame;
			rows.SetParent(engine::scene::MakePart(rows, desc), engine::scene::WorkspaceOf(rows));
		};
		constexpr float DEGREE = 3.14159265f / 180.0f;
		box({120.0f, 2.0f, 40.0f}, CFrame(Vector3{0.0f, -1.0f, 0.0f}));
		box({8.0f, 0.8f, 40.0f}, CFrame(Vector3{12.0f, 0.4f, 0.0f}));
		box({16.0f, 2.0f, 40.0f}, CFrame(Vector3{28.0f, 2.0f, 0.0f}) * CFrame::Angles(0, 0, 30.0f * DEGREE));
		box({4.0f, 30.0f, 40.0f}, CFrame(Vector3{46.0f, 8.0f, 0.0f}) * CFrame::Angles(0, 0, -15.0f * DEGREE));
		const Entity body = rows.Create();
		engine::physics::SyncBroadphase(rows);
		engine::physics::BroadPhase(rows);

		const Vector3 up = turn.UpVector();
		engine::physics::CharacterMoveParams params;
		params.Up = up;
		CFrame at = turn * CFrame(Vector3{0.0f, FEET + 3.0f, 0.0f});
		Vector3 velocity;
		bool grounded = false;
		std::vector<Step> steps;
		for (int tick = 0; tick < 420; ++tick) {
			const float rise = grounded ? (tick == 60 ? 9.0f : 0.0f) : velocity.Dot(up) - GRAVITY * TICK;
			const Vector3 walk{tick < 30 ? 0.0f : 10.0f, 0.0f, tick < 30 ? 0.0f : 1.0f};
			velocity = turn.VectorToWorldSpace(walk) + up * rise;
			const auto moved =
				engine::physics::MoveCharacter(rows, body, Capsule(), at, velocity, TICK, params);
			at = moved.Frame;
			velocity = moved.Velocity;
			grounded = moved.Grounded;
			params.GroundEntity = moved.GroundEntity;
			steps.push_back(
				{turn.PointToObjectSpace(at.Position),
				 turn.VectorToObjectSpace(moved.GroundNormal),
				 moved.Grounded,
				 moved.Stepped}
			);
		}
		return steps;
	}
}

TEST_CASE("A capsule walks a wall and a ceiling as it walks a floor", "[physics][character][round]") {
	const std::vector<Step> level = Course(CFrame());
	// The course has all of it: a fall, a step up, a ramp and a wall that holds.
	CHECK_FALSE(level[2].Grounded);
	CHECK(std::any_of(level.begin(), level.end(), [](const Step &step) { return step.Stepped; }));
	CHECK(std::any_of(level.begin(), level.end(), [](const Step &step) { return step.Normal.Y < 0.9f; }));
	CHECK(level.back().Position.X > 25.0f);
	CHECK(level.back().Position.X < 60.0f);

	const CFrame turns[] = {
		CFrame::FromAxisAngle(Vector3::ZAxis, 1.5707963f),
		CFrame::FromAxisAngle(Vector3::XAxis, 3.1415927f),
		CFrame::FromAxisAngle(Vector3{0.36f, 0.48f, 0.8f}, 2.1f),
	};
	for (const CFrame &turn : turns) {
		const std::vector<Step> turned = Course(turn);
		float worst = 0.0f;
		size_t differ = 0;
		for (size_t tick = 0; tick < level.size(); ++tick) {
			worst = std::max(worst, (turned[tick].Position - level[tick].Position).Magnitude());
			differ += turned[tick].Grounded != level[tick].Grounded ? 1 : 0;
		}
		INFO("worst " << worst << " m, " << differ << " ticks of another footing");
		// The rim of the ramp is left a tick sooner or later by a rounding.
		CHECK(worst < 0.5f);
		CHECK(differ <= 8);
	}
}

namespace {
	// A world that ticks as a host's does.
	struct RoundScene {
		Store Rows{"physics.round"};
		engine::ecs::Scheduler Systems;

		RoundScene() {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(Rows);
			engine::physics::PreparePhysicsWorld(Rows);
			engine::scene::PrepareGravity(Rows);
			engine::scene::RegisterGravitySystem(Systems);
			engine::physics::RegisterPhysicsSystems(Systems);
		}

		Entity Part(const CFrame &frame, const Vector3 &size, bool moves, ShapeKind shape = ShapeKind::Box) {
			PartDesc desc;
			desc.Frame = frame;
			desc.Size = size;
			desc.Shape = shape;
			desc.Simulated = moves;
			const Entity part = engine::scene::MakePart(Rows, desc);
			Rows.SetParent(part, engine::scene::WorkspaceOf(Rows));
			return part;
		}

		// A ball to stand on, and the pull of its middle.
		void Ball(const Vector3 &middle, float radius) {
			Part(CFrame(middle), Vector3{radius * 2, radius * 2, radius * 2}, false, ShapeKind::Sphere);
			const Entity planet = Create("TerrainPlanet");
			engine::scene::TerrainPlanet row;
			row.Position = middle;
			row.Radius = radius;
			row.HasSea = false;
			Rows.Set(planet, row);
			Rows.SetParent(planet, engine::scene::TerrainInstanceOf(Rows));
		}

		Entity Create(const char *name) {
			return Rows.CreateInstance(engine::ecs::Classes::Find(engine::core::Name(name)));
		}
		CFrame At(Entity part) const {
			return Rows.Get<engine::scene::Transform>(part)->Frame;
		}
		bool Asleep(Entity part) const {
			return !Rows.Has<engine::scene::Motion>(part);
		}
		void Run(int ticks) {
			for (int tick = 0; tick < ticks; ++tick)
				Systems.Tick(Rows, TICK);
		}
	};

	// Ways out of a ball, spread evenly over all of it.
	std::vector<Vector3> WaysOut(int count) {
		std::vector<Vector3> ways;
		for (int index = 0; index < count; ++index) {
			const float y = 1.0f - 2.0f * (static_cast<float>(index) + 0.5f) / static_cast<float>(count);
			const float ring = std::sqrt(1.0f - y * y);
			const float turn = static_cast<float>(index) * 2.3999632f;
			ways.push_back({ring * std::cos(turn), y, ring * std::sin(turn)});
		}
		return ways;
	}
}

TEST_CASE(
	"a hundred boxes come to rest on all sides of a ball and stay asleep", "[physics][gravity][round]"
) {
	constexpr float BALL = 500.0f;
	RoundScene scene;
	const Vector3 middle{40.0f, -300.0f, 10.0f};
	scene.Ball(middle, BALL);
	const std::vector<Vector3> ways = WaysOut(100);
	std::vector<Entity> boxes;
	for (size_t index = 0; index < ways.size(); ++index) {
		const CFrame stood = CFrame(middle) * engine::scene::UprightOf(ways[index]);
		// Ground is flat under a box. A part that is a ball touches its face at one place only,
		// and there it rocks for ever, on the top of a ball in a flat world as well.
		scene.Part(stood * CFrame(Vector3{0.0f, BALL, 0.0f}), Vector3{12.0f, 2.0f, 12.0f}, false);
		// Dropped askew, by a different angle each.
		const CFrame askew = CFrame::Angles(0.2f * static_cast<float>(index % 5), 0.3f, 0.0f);
		boxes.push_back(
			scene.Part(stood * CFrame(Vector3{0.0f, BALL + 3.0f, 0.0f}) * askew, {1.0f, 1.0f, 1.0f}, true)
		);
	}
	// One from high up, fast enough to pass through what it does not see coming.
	const Entity meteor =
		scene.Part(CFrame(middle - Vector3::YAxis * (BALL + 400.0f)), Vector3{1.0f, 1.0f, 1.0f}, true);
	scene.Rows.GetMutable<engine::scene::RigidBody>(meteor)->Detection =
		engine::scene::CollisionDetection::Continuous;
	float deepest = 0.0f;
	for (int tick = 0; tick < 900; ++tick) {
		scene.Run(1);
		deepest = std::max(deepest, BALL - (scene.At(meteor).Position - middle).Magnitude());
	}
	CHECK(deepest < 0.6f);

	size_t awake = 0, astray = 0;
	for (size_t index = 0; index < boxes.size(); ++index) {
		const Vector3 out = scene.At(boxes[index]).Position - middle;
		awake += scene.Asleep(boxes[index]) ? 0 : 1;
		// On a face: half its size over the ground, near where it was let go.
		if (std::abs(out.Dot(ways[index]) - BALL - 1.5f) > 0.02f || out.Unit().Dot(ways[index]) < 0.99999f)
			astray++;
	}
	CHECK(awake == 0);
	CHECK(astray == 0);

	std::vector<CFrame> rested;
	for (const Entity box : boxes)
		rested.push_back(scene.At(box));
	scene.Run(300);
	// The world's origin going elsewhere wakes nobody.
	const Vector3 by{-2'048.0f, 1'024.0f, 0.0f};
	REQUIRE(engine::world::ShiftWorldOrigin(scene.Rows, {2, -1, 0}));
	scene.Run(300);
	size_t moved = 0;
	for (size_t index = 0; index < boxes.size(); ++index) {
		awake += scene.Asleep(boxes[index]) ? 0 : 1;
		moved +=
			(scene.At(boxes[index]).Position - (rested[index].Position + by)).Magnitude() > 1e-3f ? 1 : 0;
	}
	CHECK(awake == 0);
	CHECK(moved == 0);

	// What sinks under the ground is taken out by its depth there, not by its Y: the boxes on the
	// underside of the ball are far below it and stay.
	const Entity sunk = scene.Part(CFrame(middle + by + Vector3::XAxis * (BALL - 60.0f)), {1, 1, 1}, true);
	scene.Rows.SetResource(engine::scene::FallHeight{-50.0f});
	CHECK(engine::scene::RemoveFallen(scene.Rows) == 1);
	CHECK_FALSE(scene.Rows.Alive(sunk));
	CHECK(scene.Rows.Alive(boxes.back()));
}

TEST_CASE("a GravityController wakes what sleeps under it, and only that", "[physics][gravity][round]") {
	RoundScene scene;
	// A room of ten metres, with a pillar to fall towards outside of it.
	scene.Part(CFrame(Vector3{0.0f, -1.0f, 0.0f}), Vector3{40.0f, 2.0f, 40.0f}, false);
	scene.Part(CFrame(Vector3{6.0f, 5.0f, 0.0f}), Vector3{2.0f, 14.0f, 40.0f}, false);
	const Entity crate = scene.Part(CFrame(Vector3{0.0f, 1.0f, 0.0f}), Vector3{2.0f, 2.0f, 2.0f}, true);
	const Entity other = scene.Part(CFrame(Vector3{0.0f, 1.0f, 9.0f}), Vector3{2.0f, 2.0f, 2.0f}, true);
	scene.Run(120);
	REQUIRE(scene.Asleep(crate));
	REQUIRE(scene.Asleep(other));
	const CFrame rested = scene.At(other);

	// Sideways it falls to the wall and sleeps there.
	const Entity controller = scene.Create("GravityController");
	engine::scene::GravityController row;
	row.Direction = Vector3{5.0f, 0.0f, 0.0f};
	scene.Rows.Set(controller, row);
	scene.Rows.SetParent(controller, crate);
	scene.Run(2);
	CHECK_FALSE(scene.Asleep(crate));
	scene.Run(300);
	CHECK(scene.At(crate).Position.X == Catch::Approx(4.0f).margin(0.02f));
	CHECK(scene.Asleep(crate));

	// Without a pull it stays in the air, and that is no rest: the next pull finds it.
	row.Direction = {};
	row.Strength = 0.0f;
	scene.Rows.Set(controller, row);
	scene.Run(60);
	const Vector3 afloat = scene.At(crate).Position;
	CHECK((afloat - Vector3{4.0f, 1.0f, 0.0f}).Magnitude() < 0.05f);

	// Towards a part, wherever that goes.
	const Entity star = scene.Part(CFrame(Vector3{0.0f, 40.0f, 0.0f}), Vector3{4.0f, 4.0f, 4.0f}, false);
	row.Target = star;
	row.Strength = 20.0f;
	scene.Rows.Set(controller, row);
	scene.Run(60);
	CHECK(scene.At(crate).Position.Y > 8.0f);
	scene.Run(240);
	CHECK((scene.At(crate).Position - Vector3{0.0f, 40.0f, 0.0f}).Magnitude() < 6.0f);

	// Taken away, it falls as everything does.
	scene.Rows.DestroyInstance(controller);
	scene.Run(600);
	CHECK(scene.At(crate).Position.Y < 1.1f);
	CHECK(scene.Asleep(crate));
	const CFrame still = scene.At(other);
	CHECK(std::memcmp(&still, &rested, sizeof(CFrame)) == 0);
}

TEST_CASE(
	"on the side of a ball a limp character gets up, and one in a seat gets out, on its own feet",
	"[physics][ragdoll][seats][round]"
) {
	constexpr float BALL = 500.0f;
	RoundScene scene;
	Store &rows = scene.Rows;
	scene.Ball({}, BALL);
	engine::physics::RegisterCharacterSystems(scene.Systems);
	const Vector3 out = Vector3::XAxis;
	const float ground = BALL + 1.0f;
	scene.Part(
		engine::scene::UprightOf(out) * CFrame(Vector3{0.0f, BALL, 0.0f}), Vector3{40.0f, 2.0f, 40.0f}, false
	);
	engine::scene::CharacterDesc person;
	person.Frame = CFrame(out * ground);
	const Entity model = engine::scene::MakeCharacter(rows, person);
	const Entity humanoid = rows.Get<engine::scene::Character>(model)->Humanoid;
	const Entity root = engine::scene::RootOfHumanoid(rows, humanoid);
	const Entity falls = scene.Create("RagdollController");
	rows.SetParent(falls, model);

	// Down on its back, and up again with its feet to the middle.
	rows.Set(root, engine::scene::Motion{Vector3{1.0f, 4.0f, 0.0f}, {}});
	const bool active = true;
	REQUIRE(rows.SetProperty(falls, engine::core::Name("Active"), &active, sizeof(active)));
	scene.Run(1);
	REQUIRE(rows.Get<engine::scene::RagdollController>(falls)->Limp);
	float lowest = ground;
	int down = 0;
	for (; down < 900 && rows.Get<engine::scene::RagdollController>(falls)->Limp; ++down) {
		scene.Run(1);
		lowest = std::min(lowest, scene.At(root).Position.X);
	}
	INFO("down for " << down << " ticks, lowest at " << lowest);
	REQUIRE(down < 900);
	CHECK(down >= 90);
	CHECK(lowest > ground - 0.5f);
	CHECK(scene.At(root).UpVector().Dot(out) > 0.999f);
	CHECK(scene.At(root).Position.X == Catch::Approx(ground + FEET).margin(0.1f));

	// In a seat it sits as the seat is turned, and gets out beside it.
	const Entity bench = scene.Part(
		CFrame(Vector3{ground + 0.5f, 0.0f, 10.0f}) * engine::scene::UprightOf(out),
		Vector3{3.0f, 1.0f, 3.0f},
		false
	);
	const Entity seat = scene.Create("Seat");
	rows.SetParent(seat, bench);
	REQUIRE(engine::scene::Sit(rows, seat, humanoid));
	scene.Run(30);
	CHECK(scene.At(root).UpVector().Dot(out) > 0.999f);
	CHECK((scene.At(root).Position - scene.At(bench).Position).Magnitude() < 3.0f);
	REQUIRE(engine::scene::LeaveSeat(rows, seat));
	scene.Run(2);
	REQUIRE(engine::scene::HoldOf(rows, humanoid) == nullptr);
	const Vector3 beside = scene.At(root).Position - scene.At(bench).Position;
	CHECK(scene.At(root).UpVector().Dot(out) > 0.999f);
	CHECK((beside - out * beside.Dot(out)).Magnitude() > 1.5f);
	CHECK(scene.At(root).Position.X > ground + FEET - 0.1f);
	CHECK(scene.At(root).Position.X < ground + FEET + 0.2f);
}

TEST_CASE(
	"a client that owns a body on a ball or under a controller moves it as the server does",
	"[physics][owned-step][round]"
) {
	const auto thrown = [](bool owned) {
		RoundScene scene;
		scene.Ball({}, 500.0f);
		const Entity stone =
			scene.Part(CFrame(Vector3{0.0f, -520.0f, 0.0f}), Vector3{1.0f, 1.0f, 1.0f}, true);
		const Entity kite = scene.Part(CFrame(Vector3{0.0f, 0.0f, 540.0f}), Vector3{1.0f, 1.0f, 1.0f}, true);
		const Entity controller = scene.Create("GravityController");
		engine::scene::GravityController row;
		row.Direction = Vector3{0.0f, 1.0f, 0.0f};
		row.Strength = 5.0f;
		scene.Rows.Set(controller, row);
		scene.Rows.SetParent(controller, kite);
		const Entity ada = engine::scene::AddPlayer(scene.Rows, "Ada");
		for (const Entity body : {stone, kite}) {
			REQUIRE(engine::scene::SetNetworkOwner(scene.Rows, body, ada));
			scene.Rows.Set(body, engine::scene::Motion{Vector3{3.0f, 0.0f, 0.0f}, {}});
		}
		engine::physics::OwnedStep state;
		for (int tick = 0; tick < 60; ++tick) {
			if (!owned) {
				scene.Run(1);
				continue;
			}
			scene.Rows.AdvanceTick(TICK);
			(void)engine::physics::StepOwned(scene.Rows, state, ada, {});
		}
		return std::vector{scene.At(stone).Position, scene.At(kite).Position};
	};
	const std::vector<Vector3> server = thrown(false), client = thrown(true);
	// A second of falling: to the middle by what is left of the pull 20 m up, and the other up its own way.
	CHECK(server[0].Y == Catch::Approx(-515.39f).margin(0.05f));
	CHECK(server[1].Y == Catch::Approx(2.54f).margin(0.05f));
	CHECK(server[1].Z == Catch::Approx(540.0f).margin(0.01f));
	CHECK((client[0] - server[0]).Magnitude() < 0.01f);
	CHECK((client[1] - server[1]).Magnitude() < 0.01f);
}

// Not a gate: it prints what the pull costs, best of many ticks. `just bench` has no round world yet.
TEST_CASE("what the pull of ten thousand bodies costs", "[.][physics][gravity][bench]") {
	const auto cost = [](bool round, bool controlled) {
		RoundScene scene;
		if (round) scene.Ball(Vector3{0.0f, -500.0f, 0.0f}, 500.0f);
		for (int index = 0; index < 10'000; ++index) {
			const Entity body = scene.Part(
				CFrame(Vector3{float(index % 100) * 4.0f, 100.0f + float(index / 100) * 4.0f, 0.0f}),
				Vector3{1.0f, 1.0f, 1.0f},
				true
			);
			if (controlled && index % 100 == 0) scene.Rows.SetParent(scene.Create("GravityController"), body);
		}
		engine::ecs::Scheduler pull;
		engine::scene::RegisterGravitySystem(pull);
		double best = 1e9;
		for (int tick = 0; tick < 200; ++tick) {
			const auto begun = std::chrono::steady_clock::now();
			pull.Tick(scene.Rows, TICK);
			const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - begun;
			best = std::min(best, took.count());
		}
		return best;
	};
	WARN(
		"10,000 bodies: flat " << cost(false, false) << " ms, round " << cost(true, false)
							   << " ms, flat with 100 controllers " << cost(false, true) << " ms"
	);
}
