// How well the whole pipeline settles the scenes a game stacks things in.
//
// Each case runs one of the `fixtures/RigidQuality.hpp` layouts, small enough
// for the `dev` preset, and holds the result to bounds well inside what the
// solver now reaches and well outside what it reached before the change the
// case names. `benchmarks/RigidQuality.cpp` runs the same scenes at full size.

#include "fixtures/RigidQuality.hpp"

#include <engine/scene/Components.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.physics.solver-quality")
// The pipeline these scenes run through end to end.
TEST_DEPENDS("engine.physics.solver")
TEST_DEPENDS("engine.physics.narrowphase")
TEST_DEPENDS("engine.physics.pipeline")

using namespace engine;
using physics::testing::BuildRigidScene;
using physics::testing::InspectRigidScene;
using physics::testing::RigidLayout;
using physics::testing::RigidQuality;
using physics::testing::RigidScene;
using physics::testing::TickRigidScene;

TEST_CASE("a column authored face to face is caught in one tick", "[physics][solver-quality]") {
	// Sixteen boxes placed exactly a metre apart. Every one falls together, so
	// no pair is closing when the narrow phase runs; only the floor stops the
	// bottom box. The flush pairs must still get rows, or each layer lands a
	// tick after the one below and the top arrives at 2.5 m/s.
	RigidScene scene = BuildRigidScene(RigidLayout::Stacks, 16);
	TickRigidScene(*scene.Store);
	TickRigidScene(*scene.Store);
	float fastest = 0.0f;
	for (const auto &body : scene.Bodies) {
		const scene::Motion *motion = scene.Store->Get<scene::Motion>(body.Owner);
		REQUIRE(motion != nullptr);
		fastest = std::max(fastest, motion->Linear.Magnitude());
	}
	CHECK(fastest < 0.2f);
}

TEST_CASE("a sixteen-box column settles and sleeps", "[physics][solver-quality]") {
	// Before the support pass and the sleep fix this column breathed at about
	// 0.2 m/s for as long as it ran, drifted 0.4 m and never slept: a layer
	// fell asleep, the body on it woke it with one tick of gravity, and the
	// woken box had no contact with the sleeper beneath it.
	RigidScene scene = BuildRigidScene(RigidLayout::Stacks, 16);
	const RigidQuality q = InspectRigidScene(scene, RigidLayout::Stacks, 300);
	CHECK(q.Nonfinite == 0);
	CHECK(q.Scattered == 0);
	CHECK(q.DriftMax < 0.05f);
	CHECK(q.PenetrationMax < 0.01f);
	CHECK(q.Sleeping == scene.Bodies.size());
	CHECK(q.SleepingOverlapped == 0);
}

TEST_CASE("a 1000 kg box stays on a column of 1 kg boxes", "[physics][solver-quality]") {
	// Before `SOLVER_MASS_RATIO` and the support pass the heavy box fell
	// through the column at close to free fall and threw it tens of metres.
	RigidScene scene = BuildRigidScene(RigidLayout::MassRatio, 16);
	const ecs::Entity top = scene.Bodies.back().Owner;
	const float start = scene.Bodies.back().Start.Y;
	const RigidQuality q = InspectRigidScene(scene, RigidLayout::MassRatio, 240);
	CHECK(q.Nonfinite == 0);
	CHECK(q.Scattered == 0);
	CHECK(q.DriftMax < 0.5f);
	CHECK(q.PenetrationMax < 0.05f);
	CHECK(scene.Store->Get<scene::Transform>(top)->Frame.Position.Y > start - 0.1f);
}

TEST_CASE("boxes thrown at a wall come to rest", "[physics][solver-quality]") {
	RigidScene scene = BuildRigidScene(RigidLayout::Impact, 32);
	const RigidQuality q = InspectRigidScene(scene, RigidLayout::Impact, 480);
	CHECK(q.Nonfinite == 0);
	CHECK(q.WallCrossings == 0);
	CHECK(q.GroundEscapes == 0);
	CHECK(q.LateSpeedMean < 0.1);
	CHECK(q.PenetrationMax < 0.05f);
}

TEST_CASE("the support pass gives the same answer every run", "[slow][physics][solver-quality]") {
	// Enough eight-high columns that every depth level of the support pass
	// holds more bodies than one worker claim.
	const auto run = [] {
		RigidScene scene = BuildRigidScene(RigidLayout::Xyz, 4096);
		for (int tick = 0; tick < 40; tick++) {
			TickRigidScene(*scene.Store);
		}
		std::vector<float> state;
		for (const auto &body : scene.Bodies) {
			const core::CFrame &frame = scene.Store->Get<scene::Transform>(body.Owner)->Frame;
			state.push_back(frame.Position.X);
			state.push_back(frame.Position.Y);
			state.push_back(frame.Position.Z);
			const scene::Motion *motion = scene.Store->Get<scene::Motion>(body.Owner);
			state.push_back(motion != nullptr ? motion->Linear.Y : 0.0f);
		}
		return state;
	};
	CHECK(run() == run());
}
