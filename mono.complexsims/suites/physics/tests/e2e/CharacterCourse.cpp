// One goal: a character walks a course of static boxes from start to end.
//
// A capsule the size of the R6 root walks toward +X the way a motor drives
// `physics::MoveCharacter`: a constant walk, gravity while airborne, and the
// previous move's ground as the next move's support. The course is a floor, a
// ledge one StepHeight tall it climbs and walks back down off, a 30 degree ramp
// it walks up, a plateau, and a 65 degree face it cannot climb. The walk is then replayed and must give the
// same bytes.

#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

TEST_SUITE_ID("engine.physics.e2e.character_course")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.movecharacter")
TEST_DEPENDS("engine.physics.query")

using Catch::Matchers::WithinAbs;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::CharacterMoveParams;
using engine::physics::CharacterMoveResult;
using engine::scene::Collider;
using engine::scene::PartDesc;
using engine::scene::ShapeKind;

namespace {
	constexpr float RADIUS = 1.0f;
	constexpr float HALF_SEGMENT = 1.5f;
	constexpr float FEET = RADIUS + HALF_SEGMENT;
	constexpr float TICK = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;
	constexpr float WALK = 6.0f;
	// The controller keeps a skin of about a centimetre off its ground.
	constexpr float SKIN = 0.02f;

	constexpr float LEDGE_TOP = 1.0f;
	constexpr float LEDGE_END = 16.0f;
	constexpr float RAMP_START = 22.0f;
	constexpr float RAMP_RUN = 8.0f;
	constexpr float PLATEAU_START = RAMP_START + RAMP_RUN;
	constexpr float PLATEAU_END = 40.0f;

	struct Course {
		Store Rows{"physics_e2e.character_course"};
		Entity Body;
		Collider Capsule;
		Entity Floor, Ledge, Ramp, Plateau, Steep;
		float PlateauTop = 0.0f;

		Course() {
			engine::scene::RegisterSceneClasses();
			engine::scene::InstallServices(Rows);
			engine::physics::PreparePhysicsWorld(Rows);
			Body = Rows.Create();
			Capsule.Shape = ShapeKind::Capsule;
			Capsule.Extent = Vector3{RADIUS, HALF_SEGMENT, RADIUS};

			Floor = Box({200.0f, 2.0f, 200.0f}, CFrame(Vector3{0.0f, -1.0f, 0.0f}));
			Ledge = Box({12.0f, LEDGE_TOP, 20.0f}, CFrame(Vector3{10.0f, LEDGE_TOP * 0.5f, 0.0f}));
			const float gentle = 30.0f * std::numbers::pi_v<float> / 180.0f;
			PlateauTop = RAMP_RUN * std::tan(gentle);
			Ramp = Slope(Vector3{RAMP_START, 0.0f, 0.0f}, gentle, RAMP_RUN / std::cos(gentle));
			Plateau =
				Box({PLATEAU_END - PLATEAU_START, PlateauTop, 20.0f},
					CFrame(Vector3{(PLATEAU_START + PLATEAU_END) * 0.5f, PlateauTop * 0.5f, 0.0f}));
			Steep = Slope(
				Vector3{PLATEAU_END, PlateauTop, 0.0f}, 65.0f * std::numbers::pi_v<float> / 180.0f, 20.0f
			);
			engine::physics::SyncBroadphase(Rows);
			engine::physics::BroadPhase(Rows);
		}

		Entity Box(const Vector3 &size, const CFrame &frame) {
			PartDesc desc;
			desc.Size = size;
			desc.Frame = frame;
			const Entity part = engine::scene::MakePart(Rows, desc);
			Rows.SetParent(part, engine::scene::WorkspaceOf(Rows));
			return part;
		}

		// A 2 m thick slab rising toward +X at `radians`, `length` long, whose
		// top face starts at `foot`.
		Entity Slope(const Vector3 &foot, float radians, float length) {
			const Vector3 up{-std::sin(radians), std::cos(radians), 0.0f};
			const Vector3 along{std::cos(radians), std::sin(radians), 0.0f};
			const Vector3 centre = foot + along * (length * 0.5f) - up * 1.0f;
			return Box(
				{length, 2.0f, 20.0f},
				CFrame(centre) * CFrame::FromAxisAngle(Vector3{0.0f, 0.0f, 1.0f}, radians)
			);
		}
	};

	// One tick of the walk, recorded.
	struct Sample {
		CFrame Frame;
		CharacterMoveResult Move;
	};

	std::vector<Sample> WalkCourse(Course &course, int ticks) {
		std::vector<Sample> samples;
		CFrame frame(Vector3{0.0f, FEET, 0.0f});
		CharacterMoveResult last;
		last.Frame = frame;
		Vector3 vertical;
		for (int tick = 0; tick < ticks; ++tick) {
			Vector3 velocity{WALK, 0.0f, 0.0f};
			velocity.Y = last.Grounded ? 0.0f : vertical.Y - GRAVITY * TICK;
			CharacterMoveParams params;
			params.GroundEntity = last.GroundEntity;
			last = engine::physics::MoveCharacter(
				course.Rows, course.Body, course.Capsule, frame, velocity, TICK, params
			);
			frame = last.Frame;
			vertical = last.Velocity;
			samples.push_back({frame, last});
		}
		return samples;
	}

	float FeetOf(const CFrame &frame) {
		return frame.Position.Y - FEET;
	}
}

TEST_CASE("a character walks a course of ledge, drop, ramp, plateau and wall", "[physics][characters][e2e]") {
	Course course;
	const int ticks = int(std::lround(9.0f / TICK));
	const std::vector<Sample> walk = WalkCourse(course, ticks);

	// Never sideways, never through anything: the feet stay on or above the
	// highest surface under the capsule's centre, give or take the skin.
	for (size_t at = 0; at < walk.size(); ++at) {
		const CFrame &frame = walk[at].Frame;
		CAPTURE(at, frame.Position.X, FeetOf(frame));
		REQUIRE(std::abs(frame.Position.Z) < 1e-3f);
		REQUIRE(FeetOf(frame) > -SKIN);
		if (frame.Position.X > 4.0f + RADIUS && frame.Position.X < LEDGE_END - RADIUS)
			REQUIRE(FeetOf(frame) > LEDGE_TOP - SKIN);
		if (frame.Position.X > PLATEAU_START && frame.Position.X < PLATEAU_END)
			REQUIRE(FeetOf(frame) > course.PlateauTop - SKIN);
	}

	// The first sample past a given X, and the state there.
	const auto at = [&](float x) -> const Sample & {
		for (const Sample &sample : walk)
			if (sample.Frame.Position.X > x) return sample;
		FAIL("the character never reached x " << x);
		return walk.back();
	};

	// Up the ledge: a StepHeight rise is a step, not a wall, so the walk keeps
	// its speed and the feet stand on the ledge's top.
	const Sample &onLedge = at(10.0f);
	CHECK(onLedge.Move.Grounded);
	CHECK(onLedge.Move.GroundEntity == course.Ledge);
	CHECK_THAT(FeetOf(onLedge.Frame), WithinAbs(LEDGE_TOP, SKIN));

	// Off the far edge and back down to the floor: the rounded base rolls over
	// the edge, so the feet only ever go down between the ledge and the ramp.
	float previous = LEDGE_TOP + SKIN;
	for (const Sample &sample : walk) {
		const float x = sample.Frame.Position.X;
		if (x <= LEDGE_END - RADIUS || x >= RAMP_START - RADIUS) continue;
		CHECK(FeetOf(sample.Frame) <= previous);
		previous = FeetOf(sample.Frame);
	}
	const Sample &landed = at(RAMP_START - 2.0f * RADIUS);
	CHECK(landed.Move.Grounded);
	CHECK(landed.Move.GroundEntity == course.Floor);
	CHECK_THAT(FeetOf(landed.Frame), WithinAbs(0.0, SKIN));

	// Up the 30 degree ramp, below MaxSlopeAngle, standing on its face.
	const Sample &onRamp = at(RAMP_START + RAMP_RUN * 0.5f);
	CHECK(onRamp.Move.Grounded);
	CHECK(onRamp.Move.GroundEntity == course.Ramp);
	CHECK_THAT(onRamp.Move.GroundNormal.Y, WithinAbs(std::cos(30.0 * std::numbers::pi / 180.0), 1e-2));

	// Across the plateau at its height.
	const Sample &onPlateau = at(PLATEAU_START + 4.0f);
	CHECK(onPlateau.Move.Grounded);
	CHECK_THAT(FeetOf(onPlateau.Frame), WithinAbs(course.PlateauTop, SKIN));

	// The 65 degree face is above MaxSlopeAngle: the walk ends against it, on
	// the plateau, still standing.
	const Sample &end = walk.back();
	CHECK(end.Frame.Position.X < PLATEAU_END + 1.0f);
	CHECK(end.Frame.Position.X > PLATEAU_END - RADIUS - 0.5f);
	CHECK(FeetOf(end.Frame) < course.PlateauTop + 1.0f);
	CHECK(end.Move.Grounded);

	// The same walk again lands on the same bytes, every tick.
	const std::vector<Sample> replay = WalkCourse(course, ticks);
	REQUIRE(replay.size() == walk.size());
	size_t differing = 0;
	for (size_t index = 0; index < walk.size(); ++index)
		if (std::memcmp(&walk[index].Frame, &replay[index].Frame, sizeof(CFrame)) != 0) ++differing;
	CHECK(differing == 0);
}
