// Characters whose up is not +Y, with the installed controller: a walk round a ball, a
// jump and a landing on its far side, a walk on ground a planet was given, and a wall and a ceiling under a
// `GravityController`. The copy a client predicts must end each tick where the authority
// ends it.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.roundcharacters")
TEST_DEPENDS("engine.game.charactercontroller")
TEST_DEPENDS("engine.physics.roundworld")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace {
	constexpr float TICK = 1.0f / 60.0f;
	constexpr float BALL = 500.0f;

	// An authority world with the default controller, and one character in it.
	struct RoundWorld {
		ecs::Store Store{"round-characters"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		Entity Model, Root, Humanoid;
		uint32_t Lease = 0;
		// Whether the world's origin goes along on a walk, in steps of 64 m.
		bool Follows = false;
		// Ticks whose predicted copy did not end where the body did.
		size_t Unlike = 0;
		// The most the body's up turned in one tick, in radians.
		float Fastest = 0.0f;

		RoundWorld() {
			game::RegisterGameClasses();
			scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);
			scene::RegisterGravitySystem(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);
		}

		Entity
		Part(const CFrame &frame, const Vector3 &size, scene::ShapeKind shape = scene::ShapeKind::Box) {
			scene::PartDesc desc;
			desc.Frame = frame;
			desc.Size = size;
			desc.Shape = shape;
			const Entity part = scene::MakePart(Store, desc);
			Store.SetParent(part, scene::WorkspaceOf(Store));
			return part;
		}

		// A ball of half a kilometre round the world's zero, and the pull of its middle.
		void Ball() {
			Part(CFrame(), Vector3{BALL * 2, BALL * 2, BALL * 2}, scene::ShapeKind::Sphere);
			const Entity planet = Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
			scene::TerrainPlanet row;
			row.Position = {};
			row.Radius = BALL;
			row.HasSea = false;
			Store.Set(planet, row);
			Store.SetParent(planet, scene::TerrainInstanceOf(Store));
		}

		void Stand(const Vector3 &feet) {
			scene::CharacterDesc desc;
			desc.Frame = CFrame(feet);
			desc.Name = "Walker";
			Model = scene::MakeCharacter(Store, desc);
			Root = Store.Get<scene::Character>(Model)->Root;
			Humanoid = Store.Get<scene::Character>(Model)->Humanoid;
			Lease = scene::AcquireDriver(Store, Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY);
			REQUIRE(Lease != 0);
		}

		CFrame Pose() const {
			return Store.Get<scene::Transform>(Root)->Frame;
		}
		// The same from the world's zero, wherever its origin is.
		CFrame Placed() const {
			CFrame placed = Pose();
			const world::WorldPoint at = world::WorldPointOf(Store, placed.Position);
			placed.Position = {float(at.X), float(at.Y), float(at.Z)};
			return placed;
		}
		const scene::Humanoid &Row() const {
			return *Store.Get<scene::Humanoid>(Humanoid);
		}

		// One tick with this walk, predicted first as a client would.
		void Step(const Vector3 &move, bool jump = false) {
			REQUIRE(scene::WriteIntent(Store, Humanoid, Lease, move, jump, {}));
			script::PredictedCharacter copy;
			copy.Frame = Pose();
			if (const auto *motion = Store.Get<scene::Motion>(Root)) copy.Velocity = motion->Linear;
			copy.Humanoid = Row();
			if (const auto *state = Store.Get<scene::CharacterState>(Humanoid)) copy.State = *state;
			const Vector3 before = copy.Frame.UpVector();
			const bool predicted =
				script::PredictCharacter(Store, Root, copy, scene::CommandOf(Store, Humanoid), TICK);
			Systems.Tick(Store, TICK);
			const CFrame after = Pose();
			if (!predicted || std::memcmp(&after, &copy.Frame, sizeof(CFrame)) != 0) Unlike++;
			Fastest = std::max(
				Fastest,
				scene::TiltFrom(CFrame::FromMatrix({}, after.RightVector(), after.UpVector()), before)
			);
		}

		// Walks straight on, by where it faces, for `metres` of its own way.
		float Walk(float metres, float speed) {
			float gone = 0.0f;
			size_t aloft = 0;
			while (gone < metres) {
				const CFrame at = Pose();
				if (Follows && at.Position.Magnitude() > 100.0f) {
					const auto steps = [](float metres) { return int64_t(std::lround(metres / 64.0f)); };
					REQUIRE(
						world::ShiftWorldOrigin(
							Store, {steps(at.Position.X), steps(at.Position.Y), steps(at.Position.Z)}
						)
					);
				}
				const Vector3 from = Pose().Position;
				// Slower at the end, so it stops where it is meant to.
				Store.GetMutable<scene::Humanoid>(Humanoid)->WalkSpeed = metres - gone < 2.0f ? 4.0f : speed;
				Step(Pose().LookVector());
				gone += (Pose().Position - from).Magnitude();
				aloft += Row().Grounded ? 0 : 1;
				if (aloft > 60) break;
			}
			// At two thirds of a metre a tick a rounding may leave the ground for one.
			CHECK(aloft <= 1);
			return gone;
		}
	};
}

TEST_CASE("a walk once round a ball ends where it began, over every pole", "[game][roundcharacters]") {
	RoundWorld world;
	world.Ball();
	world.Store.SetResource(world::WorldOrigin{.Step = 64.0f});
	world.Stand(Vector3{0.0f, BALL + 0.1f, 0.0f});
	for (int tick = 0; tick < 60; ++tick)
		world.Step({});
	REQUIRE(world.Row().Grounded);

	// The first way goes over the top, the bottom and both ends of Z. A turn to the side
	// then sends the second way over no axis at all.
	// The origin goes along on that one, and it is all the same.
	const float circle = 2.0f * 3.14159265f * world.Pose().Position.Magnitude();
	for (const float turn : {0.0f, 0.7f}) {
		world.Follows = turn > 0.0f;
		for (int tick = 0; tick < 30; ++tick) {
			const CFrame pose = world.Pose();
			const Vector3 way = (pose * CFrame::Angles(0.0f, turn / 30.0f, 0.0f)).LookVector();
			world.Step(way * 0.05f);
		}
		const CFrame begun = world.Placed();
		(void)world.Walk(circle * 0.25f, 40.0f);
		// A quarter on it stands on the side of the ball with its feet to the middle.
		const CFrame quarter = world.Placed();
		CHECK(quarter.UpVector().Dot(quarter.Position.Unit()) > 0.9999f);
		CHECK(std::abs(quarter.Position.Unit().Dot(begun.Position.Unit())) < 0.01f);
		// A jump there leaves the ground along its own up, and lands again.
		float highest = 0.0f;
		world.Step({}, true);
		for (int tick = 0; tick < 150; ++tick) {
			world.Step({});
			highest = std::max(highest, world.Placed().Position.Magnitude() - quarter.Position.Magnitude());
		}
		CHECK(highest > 1.0f);
		CHECK(world.Row().Grounded);
		CHECK((world.Placed().Position - quarter.Position).Magnitude() < 0.8f);
		const float rest = circle * 0.75f - (world.Placed().Position - quarter.Position).Magnitude();
		(void)world.Walk(rest, 40.0f);
		const CFrame ended = world.Placed();
		INFO("off by " << (ended.Position - begun.Position).Magnitude() << " m");
		CHECK((ended.Position - begun.Position).Magnitude() < 0.5f);
		// Its heading came round with it.
		CHECK(ended.LookVector().Dot(begun.LookVector()) > 0.999f);
	}
	CHECK(world.Unlike == 0);
	CHECK(world::WorldOriginOf(world.Store).Shifts > 20);

	// Standing still it keeps its very bytes.
	for (int tick = 0; tick < 30; ++tick)
		world.Step({});
	const CFrame still = world.Pose();
	for (int tick = 0; tick < 120; ++tick)
		world.Step({});
	const CFrame after = world.Pose();
	CHECK(std::memcmp(&still, &after, sizeof(CFrame)) == 0);
}

TEST_CASE("a GravityController walks a character up a wall and over a ceiling", "[game][roundcharacters]") {
	RoundWorld world;
	// A room: a floor, a wall at +X and a ceiling.
	world.Part(CFrame(Vector3{0.0f, -1.0f, 0.0f}), Vector3{80.0f, 2.0f, 80.0f});
	world.Part(CFrame(Vector3{21.0f, 20.0f, 0.0f}), Vector3{2.0f, 40.0f, 80.0f});
	world.Part(CFrame(Vector3{0.0f, 41.0f, 0.0f}), Vector3{80.0f, 2.0f, 80.0f});
	world.Stand(Vector3{10.0f, 0.0f, 0.0f});
	for (int tick = 0; tick < 30; ++tick)
		world.Step({});
	const CFrame floor = world.Pose();
	REQUIRE(world.Row().Grounded);
	REQUIRE(floor.UpVector() == Vector3::YAxis);

	const Entity controller = world.Store.CreateInstance(ecs::Classes::Find(core::Name("GravityController")));
	const auto pull = [&](const Vector3 &way) {
		scene::GravityController row;
		row.Direction = way;
		row.Strength = 20.0f;
		world.Store.Set(controller, row);
	};
	pull(Vector3{1.0f, 0.0f, 0.0f});
	world.Store.SetParent(controller, world.Model);
	for (int tick = 0; tick < 120; ++tick)
		world.Step({});
	CHECK(world.Row().Grounded);
	CHECK(world.Pose().UpVector().Dot(Vector3{-1.0f, 0.0f, 0.0f}) > 0.99999f);
	CHECK(world.Pose().Position.X == Approx(20.0f - floor.Position.Y).margin(0.05f));

	// Up the wall is level ground to it, and it runs.
	const float low = world.Pose().Position.Y;
	for (int tick = 0; tick < 60; ++tick)
		world.Step(Vector3{0.0f, 1.0f, 0.0f});
	CHECK(world.Pose().Position.Y > low + 14.0f);
	CHECK(world.Pose().LookVector().Y > 0.999f);
	CHECK(scene::CharacterStateOf(world.Store, world.Humanoid).Text() == "Running");
	CHECK(world.Row().Grounded);

	// The ceiling, from the wall.
	pull(Vector3{0.0f, 1.0f, 0.0f});
	for (int tick = 0; tick < 150; ++tick)
		world.Step({});
	CHECK(world.Row().Grounded);
	CHECK(world.Pose().UpVector().Y < -0.99999f);
	CHECK(world.Pose().Position.Y == Approx(40.0f - floor.Position.Y).margin(0.05f));
	const float across = world.Pose().Position.Z;
	for (int tick = 0; tick < 60; ++tick)
		world.Step(Vector3{0.0f, 0.0f, 1.0f});
	CHECK(world.Pose().Position.Z > across + 14.0f);

	// Let go, it falls to the floor and stands there to the bit as it would have.
	world.Store.DestroyInstance(controller);
	for (int tick = 0; tick < 300; ++tick)
		world.Step({});
	CHECK(world.Row().Grounded);
	CHECK(world.Pose().UpVector() == Vector3::YAxis);
	CHECK(world.Pose().Position.Y == Approx(floor.Position.Y).margin(0.001f));
	CHECK_FALSE(world.Store.Has<scene::OwnGravity>(world.Root));

	// It was turned over some ticks and never in one, and a client saw the same.
	CHECK(world.Fastest > 0.05f);
	CHECK(world.Fastest < 0.13f);
	CHECK(world.Unlike == 0);
}

TEST_CASE("characters walk the ground of a planet on every side of it", "[game][roundcharacters]") {
	RoundWorld world;
	scene::RegisterTerrainSystem(world.Systems);
	const Entity terrain = scene::TerrainInstanceOf(world.Store);
	world.Store.GetMutable<scene::Terrain>(terrain)->ViewDistance = 24.0f;
	world.Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	const Entity planet = world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
	scene::TerrainPlanet row;
	row.Position = {300.0f, -900.0f, 50.0f};
	row.Radius = 900.0f;
	row.Relief = 20.0f;
	// `Swimming.cpp` has the sea.
	row.HasSea = false;
	world.Store.Set(planet, row);
	REQUIRE(world.Store.SetParent(planet, terrain));

	const Vector3 ways[] = {
		{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, Vector3{-0.5f, 0.3f, 0.7f}.Unit()
	};
	struct Walker {
		Entity Root, Humanoid;
		uint32_t Lease = 0;
		Vector3 Begun;
	};
	std::vector<Walker> walkers;
	const auto over = [&](const Vector3 &at) {
		return float(scene::TerrainSnapshotOf(world.Store).Round->DistanceAt({at.X, at.Y, at.Z}));
	};
	for (const Vector3 &way : ways) {
		scene::CharacterDesc desc;
		// The pad's own frame says nothing of the way up.
		desc.Frame = CFrame(row.Position + way * row.Radius);
		for (int step = 0; step < 8; ++step)
			desc.Frame.Position = desc.Frame.Position - way * (over(desc.Frame.Position) - 0.2f);
		desc.Name = "Walker" + std::to_string(walkers.size());
		const Entity model = scene::MakeCharacter(world.Store, desc);
		REQUIRE(model != ecs::NULL_ENTITY);
		const Entity player = scene::AddPlayer(world.Store, desc.Name);
		REQUIRE(scene::AddRosterCharacter(world.Store, player, model));
		const auto &rig = *world.Store.Get<scene::Character>(model);
		walkers.push_back({rig.Root, rig.Humanoid, 0, {}});
		walkers.back().Lease =
			scene::AcquireDriver(world.Store, rig.Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY);
		REQUIRE(walkers.back().Lease != 0);
		CHECK(world.Store.Get<scene::Transform>(rig.Root)->Frame.UpVector().Dot(way) > 0.9999f);
	}

	float lowest = 0.0f, highest = 0.0f;
	size_t aloft = 0;
	for (int tick = 0; tick < 420; ++tick) {
		for (Walker &walker : walkers) {
			const CFrame pose = world.Store.Get<scene::Transform>(walker.Root)->Frame;
			if (tick == 120) walker.Begun = pose.Position;
			const Vector3 move = tick < 120 ? Vector3{} : pose.LookVector();
			REQUIRE(scene::WriteIntent(world.Store, walker.Humanoid, walker.Lease, move, false, {}));
		}
		world.Systems.Tick(world.Store, TICK);
		for (const Walker &walker : walkers) {
			const CFrame pose = world.Store.Get<scene::Transform>(walker.Root)->Frame;
			const float feet = over(pose.Position - pose.UpVector() * 2.5f);
			lowest = std::min(lowest, feet);
			if (tick < 60) continue;
			highest = std::max(highest, feet);
			aloft += world.Store.Get<scene::Humanoid>(walker.Humanoid)->Grounded ? 0 : 1;
		}
	}
	CHECK(lowest > -0.35f);
	CHECK(highest < 0.5f);
	CHECK(aloft < 40);
	for (const Walker &walker : walkers) {
		const CFrame pose = world.Store.Get<scene::Transform>(walker.Root)->Frame;
		CHECK((pose.Position - walker.Begun).Magnitude() > 40.0f);
		CHECK(pose.UpVector().Dot((pose.Position - row.Position).Unit()) > 0.9999f);
	}
}

TEST_CASE(
	"a character walks right round an asteroid and falls through a tunnel in it",
	"[game][roundcharacters][slow]"
) {
	RoundWorld world;
	scene::RegisterTerrainSystem(world.Systems);
	const Entity terrain = scene::TerrainInstanceOf(world.Store);
	world.Store.GetMutable<scene::Terrain>(terrain)->ViewDistance = 24.0f;
	world.Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	const Entity rock = world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
	scene::TerrainPlanet row;
	row.Position = {};
	row.Radius = 250.0f;
	row.Relief = 50.0f;
	row.Seed = 14;
	row.Craters = 1.0f;
	row.HasSea = row.HasAir = false;
	world.Store.Set(rock, row);
	REQUIRE(world.Store.SetParent(rock, terrain));

	const auto over = [&](const Vector3 &at) {
		return float(scene::TerrainSnapshotOf(world.Store).Round->DistanceAt({at.X, at.Y, at.Z}));
	};
	Vector3 feet{0.0f, 250.0f, 0.0f};
	for (int step = 0; step < 16; ++step)
		feet.Y -= over(feet) - 0.2f;
	world.Stand(feet);
	REQUIRE(scene::AddRosterCharacter(world.Store, scene::AddPlayer(world.Store, "Walker"), world.Model));
	for (int tick = 0; tick < 60; ++tick)
		world.Step({});
	REQUIRE(world.Row().Grounded);

	// Round the X axis over both ends of Z and the far side, up and down the walls of craters.
	const auto turned = [&] {
		const Vector3 at = world.Pose().Position;
		return std::atan2(at.Z, at.Y);
	};
	constexpr float FULL = 2.0f * 3.14159265f;
	float round = 0.0f, last = turned(), lowest = 0.0f, nearest = 1.0e9f, furthest = 0.0f;
	size_t ticks = 0, aloft = 0;
	for (; round < FULL && ticks < 12'000; ++ticks) {
		const Vector3 at = world.Pose().Position;
		const Vector3 up = at.Unit();
		// On along the circle, and back to it from beside.
		world.Step((Vector3{1.0f, 0.0f, 0.0f}.Cross(up) - Vector3{at.X * 0.1f, 0.0f, 0.0f}).Unit());
		const float now = turned();
		round += std::remainder(now - last, FULL);
		last = now;
		const CFrame pose = world.Pose();
		lowest = std::min(lowest, over(pose.Position - pose.UpVector() * 2.5f));
		nearest = std::min(nearest, pose.Position.Magnitude());
		furthest = std::max(furthest, pose.Position.Magnitude());
		aloft += world.Row().Grounded ? 0 : 1;
	}
	INFO(
		"round " << round << " in " << ticks << " ticks, " << aloft << " of them off the ground, " << nearest
				 << " to " << furthest << " m from the middle, " << lowest << " m deep"
	);
	CHECK(round >= FULL);
	CHECK(lowest > -0.5f);
	CHECK(aloft < ticks / 4);
	// It is a lump and no ball.
	CHECK(furthest - nearest > 15.0f);

	// A tunnel along Z, right through. Who steps in falls past the middle, where up turns over, and
	// rises most of the way to the other end.
	for (double along = -340.0; along <= 340.0; along += 10.0)
		REQUIRE(
			scene::EditTerrain(
				world.Store,
				{.Kind = scene::TerrainEditKind::Subtract,
				 .Centre = {0.0, 0.0, along},
				 .Extent = {12, 12, 12}}
			)
		);
	world.Store.GetMutable<scene::Transform>(world.Root)->Frame =
		CFrame::FromMatrix({0.0f, 0.0f, 290.0f}, Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 1.0f});
	world.Store.GetMutable<scene::Motion>(world.Root)->Linear = {};
	float lowestAlong = 290.0f, fastest = 0.0f, aside = 0.0f;
	size_t touched = 0;
	CFrame far = world.Pose();
	for (int tick = 0; tick < 1'500; ++tick) {
		world.Step({});
		const CFrame pose = world.Pose();
		if (pose.Position.Z < lowestAlong) lowestAlong = pose.Position.Z, far = pose;
		if (pose.Position.Z > lowestAlong + 5.0f) break;
		aside = std::max(aside, std::hypot(pose.Position.X, pose.Position.Y));
		fastest = std::max(fastest, world.Store.Get<scene::Motion>(world.Root)->Linear.Magnitude());
		touched += world.Row().Grounded ? 1 : 0;
	}
	INFO(
		"fell to " << lowestAlong << " m at up to " << fastest << " m/s, " << aside
				   << " m beside the middle, " << touched << " ticks on ground"
	);
	CHECK(lowestAlong < -270.0f);
	CHECK(fastest > 40.0f);
	CHECK(aside < 9.0f);
	CHECK(touched == 0);
	CHECK(far.UpVector().Z < -0.99f);
	CHECK(world.Unlike == 0);
}
