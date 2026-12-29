// `physics::MoveCharacter`: an upright capsule swept through a world of boxes, and of
// triangles where the ground is a mesh.
//
// Every case builds its own small world, indexes it, and moves a capsule the
// size of the R6 root (radius 1, half segment 1.5) the way a motor would: a
// constant walk, gravity while airborne, and the previous move's ground as the
// next move's support. Walking a whole course of ledge, ramp and too-steep
// face is `tests/e2e/CharacterCourse.cpp`.

// Private: the answers kept for characters that stand.
#include "StandingMoves.hpp"

#include <engine/collision/TriangleMesh.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.physics.movecharacter")
TEST_TIER("fast")
TEST_DEPENDS("engine.physics.query")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::physics::CharacterMoveParams;
using engine::physics::CharacterMoveResult;
using engine::physics::MoveCharacter;
using engine::scene::Collider;
using engine::scene::PartDesc;
using engine::scene::ShapeKind;

namespace {
	constexpr float RADIUS = 1.0f;
	constexpr float HALF_SEGMENT = 1.5f;
	constexpr float FEET = RADIUS + HALF_SEGMENT;
	constexpr float TICK = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;

	struct World {
		Store Rows{"physics.movecharacter"};
		Entity Body;
		Collider Capsule;

		World() {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(Rows);
			engine::physics::PreparePhysicsWorld(Rows);
			Body = Rows.Create();
			Capsule.Shape = ShapeKind::Capsule;
			Capsule.Extent = Vector3{RADIUS, HALF_SEGMENT, RADIUS};
		}

		// A static box of `size` centred at `centre`, turned by `frame`'s rotation.
		Entity Box(const Vector3 &size, const CFrame &frame) {
			PartDesc desc;
			desc.Size = size;
			desc.Frame = frame;
			const Entity part = engine::scene::MakePart(Rows, desc);
			Rows.SetParent(part, engine::scene::WorkspaceOf(Rows));
			return part;
		}

		Entity Box(const Vector3 &size, const Vector3 &centre) {
			return Box(size, CFrame(centre));
		}

		// A level floor whose top is at `top`.
		Entity Floor(float top = 0.0f) {
			return Box(Vector3{200.0f, 2.0f, 200.0f}, Vector3{0.0f, top - 1.0f, 0.0f});
		}

		// Ground as triangles, a metre a cell and 96 a side round the world's zero.
		template <class Height> Entity Ground(const Height &height) {
			constexpr int CELLS = 96;
			std::vector<Vector3> points;
			std::vector<uint32_t> indices;
			for (int x = 0; x <= CELLS; ++x)
				for (int z = 0; z <= CELLS; ++z) {
					const float atX = float(x - CELLS / 2), atZ = float(z - CELLS / 2);
					points.push_back({atX, height(atX, atZ), atZ});
				}
			const auto at = [](int x, int z) { return uint32_t(x * (CELLS + 1) + z); };
			for (int x = 0; x < CELLS; ++x)
				for (int z = 0; z < CELLS; ++z)
					for (const uint32_t index :
						 {at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x, z), at(x + 1, z + 1), at(x + 1, z)})
						indices.push_back(index);
			const engine::core::Name name("movecharacter.ground");
			engine::scene::CollisionShapes shapes;
			shapes.SetMesh(name, engine::collision::BuildTriangleMesh(points, indices));
			Rows.SetResource(std::move(shapes));
			const Entity ground = Rows.Create();
			Rows.Set(ground, engine::scene::Transform{});
			Collider collider;
			collider.Shape = ShapeKind::Mesh;
			collider.Geometry = name;
			collider.Extent = Vector3{CELLS / 2.0f, 200.0f, CELLS / 2.0f};
			Rows.Set(ground, collider);
			Rows.SetParent(ground, engine::scene::WorkspaceOf(Rows));
			return ground;
		}

		void Index() {
			engine::physics::SyncBroadphase(Rows);
			engine::physics::BroadPhase(Rows);
		}

		// The capsule's centre for feet at `feet`.
		static CFrame Standing(const Vector3 &feet) {
			return CFrame(feet + Vector3{0.0f, FEET, 0.0f});
		}
	};

	// A motor in miniature: walk at `walk`, fall when airborne, ride the last
	// ground. Returns the last move.
	CharacterMoveResult
	Walk(World &world, CFrame &frame, const Vector3 &walk, int ticks, CharacterMoveParams params = {}) {
		CharacterMoveResult last;
		last.Frame = frame;
		Vector3 vertical;
		for (int tick = 0; tick < ticks; ++tick) {
			Vector3 velocity = walk;
			velocity.Y = last.Grounded ? 0.0f : vertical.Y - GRAVITY * TICK;
			params.GroundEntity = last.GroundEntity;
			params.StoodHover = params.Hover;
			last = MoveCharacter(world.Rows, world.Body, world.Capsule, frame, velocity, TICK, params);
			frame = last.Frame;
			vertical = last.Velocity;
		}
		return last;
	}

	// Free of any motor: gravity and `push` add up in the velocity each move hands
	// back, as they do for a body in the air.
	CharacterMoveResult
	Coast(World &world, CFrame &frame, const Vector3 &push, int ticks, CharacterMoveResult last = {}) {
		for (int tick = 0; tick < ticks; ++tick) {
			CharacterMoveParams params;
			params.GroundEntity = last.GroundEntity;
			Vector3 velocity = last.Velocity + push * TICK;
			if (!last.Grounded) velocity.Y -= GRAVITY * TICK;
			last = MoveCharacter(world.Rows, world.Body, world.Capsule, frame, velocity, TICK, params);
			frame = last.Frame;
		}
		return last;
	}

	float Tan(float degrees) {
		return std::tan(degrees * std::numbers::pi_v<float> / 180.0f);
	}

	float FeetOf(const CFrame &frame) {
		return frame.Position.Y - FEET;
	}
}

TEST_CASE("a capsule walks across a level floor and stays on it", "[physics][characters]") {
	World world;
	const Entity floor = world.Floor();
	world.Index();

	CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	const CharacterMoveResult result = Walk(world, frame, Vector3{12.0f, 0.0f, 0.0f}, 60);

	CHECK(result.Grounded);
	CHECK(result.GroundEntity == floor);
	CHECK(result.GroundNormal.Y == Approx(1.0f));
	CHECK(frame.Position.X == Approx(12.0f).margin(0.25f));
	CHECK(FeetOf(frame) == Approx(0.0f).margin(0.02f));
	CHECK(result.Velocity.Y == 0.0f);
	CHECK(result.HitCount == 0);

	// Standing still moves nothing, so a replay of a still input agrees with
	// the pose it started from exactly.
	CharacterMoveParams still;
	still.GroundEntity = result.GroundEntity;
	const CharacterMoveResult rest =
		MoveCharacter(world.Rows, world.Body, world.Capsule, frame, Vector3{}, TICK, still);
	CHECK(std::memcmp(&rest.Frame, &frame, sizeof(CFrame)) == 0);
	CHECK(rest.Grounded);
}

TEST_CASE("feet put down on the floor to the bit walk off at once", "[physics][characters]") {
	// A body rests a little over its floor, but a pose from the wire is on a grid
	// whose steps the floor is on too: the replay of a client starts from there.
	const float depth = GENERATE(0.0f, 0.0005f, 0.002f, 0.006f);
	World world;
	const Entity floor = world.Floor();
	world.Index();
	CharacterMoveParams params;
	params.GroundEntity = floor;
	// One such place in a thousand held a body still for a step, this among them.
	const CharacterMoveResult known = MoveCharacter(
		world.Rows,
		world.Body,
		world.Capsule,
		World::Standing({20.0f, -depth, -22.125f}),
		Vector3{0.0f, 0.0f, -16.0f},
		2.0f * TICK,
		params
	);
	CHECK(known.Frame.Position.Z == Approx(-22.125f - 32.0f * TICK).margin(0.02f));
	int stuck = 0;
	for (int x = 0; x < 24; ++x)
		for (int z = 0; z < 24; ++z)
			for (const Vector3 &way : {Vector3{0, 0, -1}, Vector3{1, 0, 0}, Vector3{0.6f, 0, 0.8f}}) {
				const Vector3 at{float(x) * 1.0625f + 33.0f, -depth, float(z) * 1.1875f - 60.5625f};
				const CFrame from = World::Standing(at);
				const CharacterMoveResult moved =
					MoveCharacter(world.Rows, world.Body, world.Capsule, from, way * 16.0f, TICK, params);
				const Vector3 went = moved.Frame.Position - from.Position;
				CHECK(moved.Grounded);
				if (!((went - way * 16.0f * TICK).Magnitude() < 0.02f)) ++stuck;
			}
	CAPTURE(depth);
	CHECK(stuck == 0);
}

TEST_CASE("a body on the rim of a low ledge walks onto it at once", "[physics][characters]") {
	World world;
	(void)world.Box(Vector3{20.0f, 1.0f, 120.0f}, Vector3{-10.0f, 1.0f, 10.0f});
	const Entity ledge = world.Box(Vector3{4.0f, 1.0f, 4.0f}, Vector3{-12.0f, 1.1f, 10.0f});
	world.Index();
	CharacterMoveParams params;
	params.GroundEntity = ledge;
	const auto went = [&](const Vector3 &from) {
		const CharacterMoveResult moved = MoveCharacter(
			world.Rows, world.Body, world.Capsule, CFrame(from), Vector3{16.0f, 0.0f, 0.0f}, TICK, params
		);
		CHECK(moved.Grounded);
		return moved.Frame.Position.X - from.X;
	};
	// Where a player stood for good, walking.
	CHECK(went({-14.115689277648926f, 4.098273754119873f, 10.0f}) > 0.25f);
	int stuck = 0;
	for (int place = 0; place < 1000; ++place) {
		// The round base rests on the rim, so it sits lower the further out it is.
		const float out = 0.4f * (float(place) + 0.5f) / 1000.0f;
		const float over = std::sqrt((RADIUS + 0.005f) * (RADIUS + 0.005f) - out * out);
		if (!(went({-14.0f - out, 1.6f + over + HALF_SEGMENT, 10.0f}) > 0.25f)) ++stuck;
	}
	CHECK(stuck == 0);
}

TEST_CASE("a wall stops the part of a walk that drives into it and keeps the rest", "[physics][characters]") {
	World world;
	world.Floor();
	const Entity wall = world.Box(Vector3{2.0f, 10.0f, 100.0f}, Vector3{5.0f, 5.0f, 0.0f});
	world.Index();

	CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	const CharacterMoveResult result = Walk(world, frame, Vector3{8.0f, 0.0f, 8.0f}, 60);

	// The wall's face is at x 4; the capsule stops a radius and at most a skin
	// short.
	CHECK(frame.Position.X <= 4.0f - RADIUS + 1e-3f);
	CHECK(frame.Position.X >= 4.0f - RADIUS - 0.1f - 1e-3f);
	CHECK(frame.Position.Z == Approx(8.0f).margin(0.2f));
	CHECK(result.Grounded);
	REQUIRE(result.HitCount >= 1);
	CHECK(result.Hits[0].Entity == wall);
	CHECK(result.Hits[0].Normal.X == Approx(-1.0f).margin(1e-3f));
	CHECK_FALSE(result.Hits[0].Climbable);
	CHECK(result.Velocity.X == Approx(0.0f).margin(1e-3f));
	CHECK(result.Velocity.Z == Approx(8.0f).margin(1e-3f));
}

TEST_CASE("what a character wears never stops its own walk", "[physics][characters]") {
	World world;
	world.Floor();
	const Entity model = engine::scene::MakeCharacter(world.Rows, {});
	REQUIRE(model != NULL_ENTITY);
	world.Body = world.Rows.Get<engine::scene::Character>(model)->Root;
	world.Index();
	const CFrame stood = World::Standing(Vector3{0.0f, 0.005f, 0.0f});
	const auto around = [&] {
		std::vector<CharacterMoveResult> moves;
		for (int way = 0; way < 16; ++way) {
			const float turn = float(way) * std::numbers::pi_v<float> / 8.0f;
			moves.push_back(MoveCharacter(
				world.Rows,
				world.Body,
				world.Capsule,
				stood,
				Vector3{9.0f * std::cos(turn), 0.0f, 9.0f * std::sin(turn)},
				TICK,
				{}
			));
		}
		return moves;
	};
	const auto length = [](const CharacterMoveResult &move) {
		return std::hypot(move.Frame.Position.X, move.Frame.Position.Z);
	};
	const auto bare = around();
	for (const CharacterMoveResult &move : bare)
		REQUIRE(length(move) == Approx(9.0f * TICK).margin(0.02f));

	// Solid panels against it, in its way toward +X and toward +Z.
	const Entity cloak = world.Box(Vector3{0.4f, 3.0f, 3.0f}, stood.Position + Vector3{1.3f, 0.0f, 0.0f});
	const Entity hem = world.Box(Vector3{3.0f, 3.0f, 0.4f}, stood.Position + Vector3{0.0f, 0.0f, 1.3f});
	world.Index();
	const auto loose = around();
	REQUIRE(length(loose[0]) < 0.05f);
	REQUIRE(length(loose[4]) < 0.05f);

	// Worn: one follows the root as an accessory does, one lies deep in the model.
	engine::scene::CharacterLimb carried;
	carried.Root = world.Body;
	world.Rows.Set(cloak, carried);
	const Entity folder = world.Rows.CreateInstance(engine::scene::ModelClass(), "Costume");
	REQUIRE(world.Rows.SetParent(folder, model));
	REQUIRE(world.Rows.SetParent(hem, folder));
	world.Index();
	const auto worn = around();
	for (size_t way = 0; way < bare.size(); ++way) {
		INFO("way " << way);
		CHECK(std::memcmp(&worn[way].Frame, &bare[way].Frame, sizeof(CFrame)) == 0);
		CHECK(worn[way].GroundEntity == bare[way].GroundEntity);
	}

	// Taken off, it is a wall again.
	world.Rows.Remove<engine::scene::CharacterLimb>(cloak);
	world.Index();
	CHECK(length(around().front()) < 0.05f);
}

TEST_CASE("a corner holds a capsule driven into it", "[physics][characters]") {
	World world;
	world.Floor();
	world.Box(Vector3{2.0f, 10.0f, 40.0f}, Vector3{5.0f, 5.0f, 0.0f});
	world.Box(Vector3{40.0f, 10.0f, 2.0f}, Vector3{0.0f, 5.0f, 5.0f});
	world.Index();

	CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	const CharacterMoveResult result = Walk(world, frame, Vector3{10.0f, 0.0f, 10.0f}, 90);

	CHECK(frame.Position.X <= 4.0f - RADIUS + 1e-3f);
	CHECK(frame.Position.Z <= 4.0f - RADIUS + 1e-3f);
	CHECK(frame.Position.X > 2.5f);
	CHECK(frame.Position.Z > 2.5f);
	CHECK(result.Grounded);
	CHECK(result.Velocity.Magnitude() == Approx(0.0f).margin(1e-3f));
}

TEST_CASE("a ledge one StepHeight tall is climbed and a taller one is not", "[physics][characters]") {
	const float height = GENERATE(1.0f, 1.5f);
	World world;
	world.Floor();
	world.Box(Vector3{20.0f, height, 20.0f}, Vector3{14.0f, height * 0.5f, 0.0f});
	world.Index();

	CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	const CharacterMoveResult result = Walk(world, frame, Vector3{8.0f, 0.0f, 0.0f}, 90);

	if (height <= 1.0f) {
		CHECK(FeetOf(frame) == Approx(height).margin(0.02f));
		CHECK(frame.Position.X > 6.0f);
		CHECK(result.Grounded);
	} else {
		CHECK(FeetOf(frame) == Approx(0.0f).margin(0.02f));
		CHECK(frame.Position.X <= 4.0f - RADIUS + 1e-3f);
	}
}

TEST_CASE("a ceiling takes a rise away and the capsule falls back", "[physics][characters]") {
	World world;
	world.Floor();
	world.Box(Vector3{40.0f, 1.0f, 40.0f}, Vector3{0.0f, 6.5f, 0.0f});
	world.Index();

	const CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	CharacterMoveParams params;
	const CharacterMoveResult result = MoveCharacter(
		world.Rows, world.Body, world.Capsule, frame, Vector3{0.0f, 120.0f, 0.0f}, TICK, params
	);

	// The ceiling's underside is at 6; the head stops a skin below it.
	CHECK(result.Frame.Position.Y + FEET <= 6.0f);
	CHECK(result.Frame.Position.Y + FEET == Approx(5.9f).margin(0.02f));
	CHECK(result.Velocity.Y <= 1e-3f);
	CHECK_FALSE(result.Grounded);
	REQUIRE(result.HitCount == 1);
	CHECK(result.Hits[0].Normal.Y == Approx(-1.0f).margin(1e-3f));
}

TEST_CASE("a capsule hovers over the ground it stands on", "[physics][characters]") {
	World world;
	const Entity floor = world.Floor();
	world.Box(Vector3{20.0f, 1.0f, 20.0f}, Vector3{14.0f, 0.5f, 0.0f});
	world.Index();
	const CFrame stood = World::Standing(Vector3{0.0f, 0.0f, 0.0f});

	// Raised and lowered in one move each, standing on the floor throughout.
	CharacterMoveParams params;
	params.GroundEntity = floor;
	params.Hover = 2.0f;
	const auto raised = MoveCharacter(world.Rows, world.Body, world.Capsule, stood, Vector3{}, TICK, params);
	CHECK(raised.Grounded);
	CHECK(raised.GroundEntity == floor);
	CHECK(FeetOf(raised.Frame) == Approx(2.0f).margin(0.02f));
	params.Hover = 0.5f;
	params.StoodHover = 2.0f;
	const auto lowered =
		MoveCharacter(world.Rows, world.Body, world.Capsule, raised.Frame, Vector3{}, TICK, params);
	CHECK(lowered.Grounded);
	CHECK(FeetOf(lowered.Frame) == Approx(0.5f).margin(0.02f));

	// It climbs the ledge it would climb on its feet, and keeps its height.
	CFrame frame = raised.Frame;
	params.Hover = 2.0f;
	const CharacterMoveResult climbed = Walk(world, frame, Vector3{8.0f, 0.0f, 0.0f}, 90, params);
	CHECK(climbed.Grounded);
	CHECK(frame.Position.X > 6.0f);
	CHECK(FeetOf(frame) == Approx(3.0f).margin(0.02f));
}

TEST_CASE("a hover is as high as the ceiling leaves room for", "[physics][characters]") {
	World world;
	world.Floor();
	world.Box(Vector3{40.0f, 1.0f, 40.0f}, Vector3{0.0f, 6.5f, 0.0f});
	world.Index();
	CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	CharacterMoveParams params;
	params.Hover = 3.0f;
	const CharacterMoveResult result = Walk(world, frame, Vector3{4.0f, 0.0f, 0.0f}, 60, params);
	CHECK(result.Grounded);
	CHECK(frame.Position.X == Approx(4.0f).margin(0.1f));
	CHECK(FeetOf(frame) == Approx(0.9f).margin(0.05f));
}

TEST_CASE("walking down stairs keeps the feet on every tread", "[physics][characters]") {
	World world;
	// Treads 0.4 m apart, 1.5 m deep, descending toward +X.
	for (int step = 0; step < 6; ++step) {
		const float top = -0.4f * static_cast<float>(step);
		world.Box(
			Vector3{1.5f, 4.0f, 10.0f}, Vector3{0.75f + 1.5f * static_cast<float>(step), top - 2.0f, 0.0f}
		);
	}
	world.Index();

	CFrame frame = World::Standing(Vector3{0.5f, 0.0f, 0.0f});
	CharacterMoveResult last;
	last.Frame = frame;
	bool alwaysGrounded = true;
	const CharacterMoveResult first = Walk(world, frame, Vector3{}, 1);
	REQUIRE(first.Grounded);
	last = first;
	for (int tick = 0; tick < 120; ++tick) {
		CharacterMoveParams params;
		params.GroundEntity = last.GroundEntity;
		last = MoveCharacter(
			world.Rows, world.Body, world.Capsule, frame, Vector3{3.0f, 0.0f, 0.0f}, TICK, params
		);
		frame = last.Frame;
		alwaysGrounded = alwaysGrounded && last.Grounded;
	}
	// The rounded base rolls over each edge rather than dropping off it.
	CHECK(alwaysGrounded);
	CHECK(FeetOf(frame) < -1.1f);
}

TEST_CASE("a moving platform carries what stands on it", "[physics][characters]") {
	World world;
	PartDesc desc;
	desc.Size = Vector3{20.0f, 1.0f, 20.0f};
	desc.Frame = CFrame(Vector3{0.0f, -0.5f, 0.0f});
	desc.Simulated = true;
	const Entity platform = engine::scene::MakePart(world.Rows, desc);
	world.Rows.SetParent(platform, engine::scene::WorkspaceOf(world.Rows));
	world.Rows.GetMutable<engine::scene::RigidBody>(platform)->Kind = engine::scene::BodyKind::Kinematic;
	world.Rows.Set(platform, engine::scene::Motion{Vector3{3.0f, 0.0f, 0.0f}, Vector3{}});
	world.Index();

	const CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	CharacterMoveParams params;
	params.GroundEntity = platform;
	const CharacterMoveResult result =
		MoveCharacter(world.Rows, world.Body, world.Capsule, frame, Vector3{}, TICK, params);

	CHECK(result.SupportVelocity.X == Approx(3.0f));
	CHECK(result.Frame.Position.X == Approx(3.0f * TICK).margin(1e-4f));
	CHECK(result.Grounded);
	CHECK(result.GroundEntity == platform);
	CHECK(result.Velocity.X == 0.0f);
}

TEST_CASE("a support that disappears leaves the capsule falling", "[physics][characters]") {
	World world;
	const Entity floor = world.Floor();
	world.Index();

	CFrame frame = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	const CharacterMoveResult standing = Walk(world, frame, Vector3{}, 2);
	REQUIRE(standing.GroundEntity == floor);

	world.Rows.DestroyInstance(floor);
	world.Index();
	CharacterMoveParams params;
	params.GroundEntity = standing.GroundEntity;
	const CharacterMoveResult result = MoveCharacter(
		world.Rows, world.Body, world.Capsule, frame, Vector3{0.0f, -GRAVITY * TICK, 0.0f}, TICK, params
	);

	CHECK_FALSE(result.Grounded);
	CHECK(result.GroundEntity == NULL_ENTITY);
	CHECK(result.SupportVelocity.Magnitude() == 0.0f);
	CHECK(result.Frame.Position.Y < frame.Position.Y);
}

TEST_CASE("a walk over the lid of a wide cylinder never leaves the ground", "[physics][characters]") {
	World world;
	PartDesc desc;
	desc.Shape = ShapeKind::Cylinder;
	desc.Size = Vector3{57.2f, 4.4f, 57.2f};
	desc.Frame = CFrame(Vector3{0.0f, -6.6f, 115.5f});
	const Entity lid = engine::scene::MakePart(world.Rows, desc);
	world.Rows.SetParent(lid, engine::scene::WorkspaceOf(world.Rows));
	world.Index();

	// Lanes a little apart, because the ground was lost at single places only.
	int lost = 0;
	for (int lane = 0; lane < 12; ++lane) {
		CFrame frame = World::Standing(Vector3{0.0f, -4.395f, 142.0f - 0.01f * static_cast<float>(lane)});
		CharacterMoveParams params;
		params.GroundEntity = Walk(world, frame, Vector3{}, 5).GroundEntity;
		REQUIRE(params.GroundEntity == lid);
		for (int tick = 0; tick < 340; ++tick) {
			const CharacterMoveResult moved = MoveCharacter(
				world.Rows, world.Body, world.Capsule, frame, Vector3{0.0f, 0.0f, -9.0f}, TICK, params
			);
			lost += moved.Grounded ? 0 : 1;
			frame = moved.Frame;
		}
		CHECK(FeetOf(frame) == Approx(-4.4f).margin(0.02f));
	}
	CHECK(lost == 0);
}

TEST_CASE("the same move twice gives the same bytes", "[physics][characters]") {
	World world;
	world.Floor();
	world.Box(Vector3{2.0f, 10.0f, 40.0f}, Vector3{5.0f, 5.0f, 0.0f});
	world.Box(Vector3{20.0f, 1.0f, 20.0f}, Vector3{-14.0f, 0.5f, 0.0f});
	world.Index();

	CFrame first = World::Standing(Vector3{0.0f, 0.0f, 0.0f});
	CFrame second = first;
	const CharacterMoveResult a = Walk(world, first, Vector3{7.0f, 0.0f, 3.0f}, 40);
	const CharacterMoveResult b = Walk(world, second, Vector3{7.0f, 0.0f, 3.0f}, 40);

	CHECK(std::memcmp(&first, &second, sizeof(CFrame)) == 0);
	CHECK(std::memcmp(&a.Velocity, &b.Velocity, sizeof(Vector3)) == 0);
	CHECK(a.GroundEntity == b.GroundEntity);
	CHECK(a.HitCount == b.HitCount);
}

// A floor whose top looks exactly up is measured in closed form, and one
// tilted by a hair is searched with GJK. Both must land, walk, step and rest
// the same, or the shortcut has changed what a character does on a floor.
TEST_CASE("a level floor answers the same as one searched by GJK", "[physics][characters]") {
	const auto course = [](const CFrame &turn) {
		World world;
		const Entity floor =
			world.Box(Vector3{200.0f, 2.0f, 200.0f}, CFrame(Vector3{0.0f, -1.0f, 0.0f}) * turn);
		world.Box(Vector3{20.0f, 1.0f, 20.0f}, Vector3{14.0f, 0.5f, 0.0f});
		world.Index();
		// Dropped from a metre up, then a walk onto a step and off its far side.
		CFrame frame = World::Standing(Vector3{0.0f, 1.0f, 0.0f});
		const CharacterMoveResult landed = Walk(world, frame, Vector3{}, 40);
		const float landedFeet = FeetOf(frame);
		const CharacterMoveResult walked = Walk(world, frame, Vector3{8.0f, 0.0f, 0.0f}, 240);
		return std::tuple{landed, landedFeet, walked, frame, floor};
	};
	const auto [levelLanded, levelFeet, levelWalked, levelFrame, levelFloor] = course(CFrame());
	const auto [tiltLanded, tiltFeet, tiltWalked, tiltFrame, tiltFloor] =
		course(CFrame::FromAxisAngle(Vector3{1.0f, 0.0f, 0.0f}, 1e-5f));

	CHECK(levelLanded.Grounded);
	CHECK(tiltLanded.Grounded);
	CHECK(levelLanded.GroundEntity == levelFloor);
	CHECK(levelLanded.GroundNormal.Y == 1.0f);
	CHECK(tiltLanded.GroundNormal.Y == Approx(1.0f));
	CHECK(levelFeet == Approx(0.0f).margin(0.01f));
	CHECK(levelFeet == Approx(tiltFeet).margin(1e-3f));

	// Walked off the step's far side and landed on the floor again.
	CHECK(levelWalked.Grounded);
	CHECK(tiltWalked.Grounded);
	CHECK(levelWalked.GroundEntity == levelFloor);
	CHECK(levelFrame.Position.X > 25.0f);
	CHECK((levelFrame.Position - tiltFrame.Position).Magnitude() < 0.01f);
}

TEST_CASE("bodies put down in one place walk apart and stay on the floor", "[physics][characters]") {
	// How far each is from the last, upward and along: exactly on top of each
	// other, as people who join together are, and a little off it.
	const Vector3 offset = GENERATE(
		Vector3{}, Vector3{0.0f, 0.2f, 0.0f}, Vector3{0.0f, 0.36f, 0.0f}, Vector3{0.05f, 0.1f, -0.02f}
	);
	// Every one the same way, or every one its own.
	const bool together = GENERATE(true, false);
	constexpr size_t BODIES = 6;
	World world;
	world.Floor();
	std::array<Entity, BODIES> bodies;
	std::array<CharacterMoveResult, BODIES> last;
	for (size_t index = 0; index < BODIES; ++index) {
		PartDesc desc;
		desc.Shape = ShapeKind::Capsule;
		desc.Size = Vector3{2.0f * RADIUS, 2.0f * FEET, 2.0f * RADIUS};
		desc.Simulated = true;
		desc.Frame = World::Standing(offset * float(index));
		bodies[index] = engine::scene::MakePart(world.Rows, desc);
		world.Rows.SetParent(bodies[index], engine::scene::WorkspaceOf(world.Rows));
		world.Rows.Set(bodies[index], world.Capsule);
		world.Rows.GetMutable<engine::scene::RigidBody>(bodies[index])->Kind =
			engine::scene::BodyKind::Kinematic;
		last[index].Frame = desc.Frame;
	}
	for (int tick = 0; tick < 240; ++tick) {
		world.Index();
		// Everybody moves from where everybody stood, and then they are placed.
		for (size_t index = 0; index < BODIES; ++index) {
			const float turn = together ? 0.0f : float(index) * 1.0472f;
			CharacterMoveParams params;
			params.GroundEntity = last[index].GroundEntity;
			const float falling = last[index].Grounded ? 0.0f : last[index].Velocity.Y;
			last[index] = MoveCharacter(
				world.Rows,
				bodies[index],
				world.Capsule,
				last[index].Frame,
				Vector3{8.0f * std::cos(turn), falling - GRAVITY * TICK, 8.0f * std::sin(turn)},
				TICK,
				params
			);
		}
		for (size_t index = 0; index < BODIES; ++index)
			world.Rows.Set(bodies[index], engine::scene::Transform{last[index].Frame});
	}
	for (size_t index = 0; index < BODIES; ++index) {
		INFO("offset " << offset.X << " " << offset.Y << " together " << together << " body " << index);
		const Vector3 at = last[index].Frame.Position;
		INFO("at " << at.X << " " << at.Y << " " << at.Z);
		CHECK(last[index].Grounded);
		CHECK(FeetOf(last[index].Frame) == Approx(0.0f).margin(0.05f));
		CHECK(Vector3{at.X, 0.0f, at.Z}.Magnitude() > 15.0f);
	}
}

TEST_CASE("a body on a steep mesh slides down it and moves across it", "[physics][characters]") {
	World world;
	// 60 degrees down to a floor, with hollows across the way that a plane at a time
	// does not get out of.
	const float hollows = GENERATE(0.0f, 0.35f);
	INFO("hollows " << hollows);
	const auto height = [&](float x, float z) {
		return x >= 0.0f ? 0.0f : -x * Tan(60.0f) + hollows * std::sin(x * 0.9f) * std::sin(z * 0.8f);
	};
	world.Ground(height);
	world.Index();

	// Let go from rest it falls the 26 m in about as long as a body with no friction
	// does: 3.5 m/s2 of the 9.81 go into the slope.
	CFrame frame = World::Standing(Vector3{-15.0f, height(-15.0f, 0.3f) + 1.1f, 0.3f});
	const CharacterMoveResult landed = Coast(world, frame, Vector3{}, 200);
	CHECK(landed.Grounded);
	CHECK(frame.Position.X > 0.0f);
	CHECK(FeetOf(frame) == Approx(0.0f).margin(0.02f));

	// Pushed along the slope it goes along the slope. A triangle it touches must not
	// hold it, nor hide the next one.
	frame = World::Standing(Vector3{-15.0f, height(-15.0f, -40.0f) + 1.1f, -40.0f});
	CharacterMoveResult last;
	last.Velocity = Vector3{0.0f, 0.0f, 16.0f};
	float furthest = -40.0f, still = 0.0f;
	for (int tick = 0; tick < 200 && !last.Grounded; ++tick) {
		last = Coast(world, frame, Vector3{}, 1, last);
		still = frame.Position.Z > furthest ? 0.0f : still + 1.0f;
		furthest = std::max(furthest, frame.Position.Z);
		REQUIRE(still < 20.0f);
		REQUIRE(FeetOf(frame) > height(frame.Position.X, frame.Position.Z) - 0.1f);
	}
	CHECK(last.Grounded);
	CHECK(FeetOf(frame) == Approx(0.0f).margin(0.02f));
}

TEST_CASE("a push into a face too steep to climb never lifts a body", "[physics][characters]") {
	const bool mesh = GENERATE(false, true);
	INFO("mesh " << mesh);
	World world;
	if (mesh) {
		world.Ground([](float x, float) { return x < 0.0f ? -x * Tan(60.0f) : 0.0f; });
	} else {
		world.Floor();
		world.Box(
			Vector3{120.0f, 2.0f, 60.0f},
			CFrame::FromAxisAngle(Vector3{0.0f, 0.0f, 1.0f}, -std::numbers::pi_v<float> / 3.0f) *
				CFrame(Vector3{0.0f, -1.0f, 0.0f})
		);
	}
	world.Index();
	// Runs up to the face, jumps at 7 m/s and goes on pushing at it. The jump alone is
	// 2.5 m high, and the push adds nothing to that.
	CFrame frame = World::Standing(Vector3{6.0f, 0.0f, 0.0f});
	CharacterMoveResult last;
	float highest = 0.0f;
	for (int tick = 0; tick < 240; ++tick) {
		CharacterMoveParams params;
		params.GroundEntity = last.GroundEntity;
		const float rise = tick == 15 ? 7.0f : last.Grounded ? 0.0f : last.Velocity.Y - GRAVITY * TICK;
		last = MoveCharacter(
			world.Rows, world.Body, world.Capsule, frame, Vector3{-16.0f, rise, 0.0f}, TICK, params
		);
		frame = last.Frame;
		highest = std::max(highest, FeetOf(frame));
	}
	CHECK(highest > 2.0f);
	CHECK(highest < 2.6f);
	// Still pushed at the face, it has come down again and has not hung on.
	CHECK(FeetOf(frame) < highest - 1.0f);
}

TEST_CASE("a jump up a slope one can walk lands on it again", "[physics][characters]") {
	World world;
	world.Ground([](float x, float) { return -x; });
	world.Index();
	CFrame frame = World::Standing(Vector3{30.0f, -29.0f, 0.2f});
	const CharacterMoveResult stood = Walk(world, frame, Vector3{}, 60);
	REQUIRE(stood.Grounded);

	// Standing still it stays where it is, to the byte.
	const CFrame before = frame;
	CharacterMoveParams params;
	params.GroundEntity = stood.GroundEntity;
	for (int tick = 0; tick < 120; ++tick)
		frame = MoveCharacter(world.Rows, world.Body, world.Capsule, frame, Vector3{}, TICK, params).Frame;
	CHECK(std::memcmp(&before, &frame, sizeof(CFrame)) == 0);

	CharacterMoveResult last = stood;
	int air = 0;
	for (int tick = 0; tick < 90; ++tick) {
		const float rise = tick == 0 ? 7.0f : last.Grounded ? 0.0f : last.Velocity.Y - GRAVITY * TICK;
		params.GroundEntity = last.GroundEntity;
		last = MoveCharacter(
			world.Rows, world.Body, world.Capsule, frame, Vector3{-16.0f, rise, 0.0f}, TICK, params
		);
		frame = last.Frame;
		air += last.Grounded ? 0 : 1;
	}
	CHECK(last.Grounded);
	CHECK(air < 60);
}

TEST_CASE("a ditch between steep faces is stood in, walked and jumped in", "[physics][characters]") {
	const bool mesh = GENERATE(false, true);
	// How the bed runs along the ditch, in degrees.
	const float bed = GENERATE(0.0f, 20.0f);
	INFO("mesh " << mesh << " bed " << bed);
	World world;
	if (mesh) {
		world.Ground([&](float x, float z) { return std::abs(x) * Tan(65.0f) + z * Tan(bed); });
	} else {
		for (const float side : {-1.0f, 1.0f}) {
			const float lean = side * 65.0f * std::numbers::pi_v<float> / 180.0f;
			world.Box(
				Vector3{120.0f, 2.0f, 160.0f},
				CFrame::FromAxisAngle(Vector3{1.0f, 0.0f, 0.0f}, -bed * std::numbers::pi_v<float> / 180.0f) *
					CFrame::FromAxisAngle(Vector3{0.0f, 0.0f, 1.0f}, lean) *
					CFrame(Vector3{0.0f, -1.0f, 0.0f})
			);
		}
	}
	world.Index();
	CFrame frame = World::Standing(Vector3{-2.0f, 2.0f * Tan(65.0f) + 1.5f, 0.0f});
	const CharacterMoveResult held = Coast(world, frame, Vector3{}, 300);
	REQUIRE(held.Grounded);
	CHECK(held.GroundEntity != NULL_ENTITY);
	CHECK(std::abs(frame.Position.X) < 0.1f);
	CHECK(held.GroundNormal.Y == Approx(std::cos(bed * std::numbers::pi_v<float> / 180.0f)).margin(0.02f));

	// It lies still there.
	const Vector3 rest = frame.Position;
	CharacterMoveParams params;
	params.GroundEntity = held.GroundEntity;
	CharacterMoveResult last = held;
	for (int tick = 0; tick < 120; ++tick) {
		last = MoveCharacter(world.Rows, world.Body, world.Capsule, frame, Vector3{}, TICK, params);
		frame = last.Frame;
		REQUIRE(last.Grounded);
	}
	CHECK((frame.Position - rest).Magnitude() < 0.01f);

	// Up the bed and down it.
	for (const float way : {1.0f, -1.0f}) {
		const float from = frame.Position.Z;
		for (int tick = 0; tick < 120; ++tick) {
			params.GroundEntity = last.GroundEntity;
			const float fall = last.Grounded ? 0.0f : last.Velocity.Y - GRAVITY * TICK;
			last = MoveCharacter(
				world.Rows, world.Body, world.Capsule, frame, Vector3{0.0f, fall, 6.0f * way}, TICK, params
			);
			frame = last.Frame;
		}
		INFO("way " << way << " from " << from << " to " << frame.Position.Z);
		CHECK((frame.Position.Z - from) * way > 9.0f);
		CHECK(last.Grounded);
	}

	// Not up the side, and a jump is as high as anywhere.
	const float before = frame.Position.Y;
	last = Walk(world, frame, Vector3{8.0f, 0.0f, 0.0f}, 60);
	const float floor = frame.Position.Y;
	CHECK(floor < before + 0.1f);
	params.GroundEntity = last.GroundEntity;
	last =
		MoveCharacter(world.Rows, world.Body, world.Capsule, frame, Vector3{0.0f, 7.0f, 0.0f}, TICK, params);
	frame = last.Frame;
	CHECK_FALSE(last.Grounded);
	float highest = floor;
	for (int tick = 0; tick < 120; ++tick) {
		last = Coast(world, frame, Vector3{}, 1, last);
		highest = std::max(highest, frame.Position.Y);
	}
	INFO("floor " << floor << " highest " << highest);
	CHECK(highest - floor > 2.2f);
	CHECK(last.Grounded);
}

TEST_CASE("a walk over the crest of a mesh ridge keeps its pace", "[physics][characters]") {
	World world;
	world.Ground([](float x, float z) { return -std::abs(x) * 0.8f + 0.2f * std::sin(z * 1.3f + x); });
	world.Index();
	CFrame frame = World::Standing(Vector3{-20.0f, -15.0f, 0.4f});
	REQUIRE(Walk(world, frame, Vector3{}, 60).Grounded);
	(void)Walk(world, frame, Vector3{8.0f, 0.0f, 0.0f}, 300);
	// 40 m of walk, nearly level over ground, less where it takes off from the crest.
	CHECK(frame.Position.X > 10.0f);
}

TEST_CASE("a kept answer of a standing body is the one worked out again", "[physics][characters]") {
	World world;
	const auto rolling = [](float x, float z) { return 0.4f * std::sin(x * 0.7f) * std::cos(z * 0.5f); };
	const Entity ground = world.Ground(rolling);
	const Entity crate = world.Box(Vector3{1.0f, 1.0f, 1.0f}, Vector3{2.6f, 1.0f, 0.0f});
	world.Index();
	CFrame frame = World::Standing(Vector3{0.3f, rolling(0.3f, 0.2f) + 0.3f, 0.2f});
	const CharacterMoveResult landed = Walk(world, frame, Vector3{}, 30);
	REQUIRE(landed.Grounded);
	REQUIRE(landed.GroundEntity == ground);

	CharacterMoveParams params;
	params.GroundEntity = landed.GroundEntity;
	const auto stand = [&] {
		return MoveCharacter(world.Rows, world.Body, world.Capsule, frame, Vector3{}, TICK, params);
	};
	// The kept answer against one worked out with nothing kept.
	const auto agree = [&] {
		const CharacterMoveResult kept = stand();
		engine::physics::ForgetStandingMoves();
		const CharacterMoveResult fresh = stand();
		CHECK(std::memcmp(&kept.Frame, &fresh.Frame, sizeof(CFrame)) == 0);
		CHECK(std::memcmp(&kept.Velocity, &fresh.Velocity, sizeof(Vector3)) == 0);
		CHECK(std::memcmp(&kept.GroundNormal, &fresh.GroundNormal, sizeof(Vector3)) == 0);
		CHECK(kept.GroundEntity == fresh.GroundEntity);
		CHECK(kept.Grounded == fresh.Grounded);
		CHECK(kept.HitCount == fresh.HitCount);
		CHECK(kept.Slides == fresh.Slides);
		CHECK(kept.Complete == fresh.Complete);
		return fresh;
	};
	const CharacterMoveResult before = agree();
	CHECK(before.Grounded);

	// A crate pushed into the body, with everything else as it was.
	world.Rows.Set(crate, engine::scene::Transform{CFrame(frame.Position + Vector3{1.2f, 0.0f, 0.0f})});
	world.Index();
	const CharacterMoveResult pushed = agree();
	CHECK_FALSE(pushed.Frame.Position == before.Frame.Position);
	world.Rows.Set(crate, engine::scene::Transform{CFrame(Vector3{30.0f, 1.0f, 0.0f})});
	world.Index();
	(void)agree();

	// The ground baked again under one name and in one box, a little lower at the feet.
	const engine::core::Name name("movecharacter.ground");
	const auto *shapes = world.Rows.Resource<engine::scene::CollisionShapes>();
	engine::collision::TriangleMesh dug = *shapes->FindMesh(name);
	for (Vector3 &vertex : dug.Vertices)
		if (std::abs(vertex.X) < 4.0f && std::abs(vertex.Z) < 4.0f) vertex.Y -= 0.2f;
	std::vector<uint32_t> indices = dug.Indices;
	world.Rows.ResourceMutable<engine::scene::CollisionShapes>()->SetMesh(
		name, engine::collision::BuildTriangleMesh(dug.Vertices, indices)
	);
	world.Rows.Set(ground, *world.Rows.Get<Collider>(ground));
	world.Index();
	const CharacterMoveResult lower = agree();
	CHECK(lower.Frame.Position.Y < before.Frame.Position.Y - 0.1f);

	// The ground taken away.
	world.Rows.Destroy(ground);
	world.Index();
	CHECK_FALSE(agree().Grounded);
}
