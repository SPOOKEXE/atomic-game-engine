// Which skinned bodies are posed again for rays: how far a pose is from its picture, and whose
// turn it is when there are more than the budget holds.

#include "raytrace/RayPoses.hpp"

#include "raytrace/GeometryScene.hpp"
#include "raytrace/RayMesh.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.poses")
TEST_DEPENDS("engine.render.raytrace.scene")

using namespace engine;
using namespace engine::render;

namespace {
	// Pixels a radian covers in a picture 720 lines high seen through 70 degrees.
	constexpr float PIXELS = 514.0f;
	constexpr uint64_t BUDGET = GeometryBudget{}.RefitTriangles;

	// A corner cloud about two metres high in which each corner follows up to four of `joints`.
	std::vector<assets::MeshVertex> Body(std::mt19937 &random, uint32_t joints) {
		std::uniform_real_distribution<float> wide(-0.4f, 0.4f), high(-1.0f, 1.0f);
		std::vector<assets::MeshVertex> vertices(400);
		for (assets::MeshVertex &vertex : vertices) {
			vertex = {{wide(random), high(random), wide(random)}, {0, 1, 0}, {0, 0}};
			uint32_t left = 65535;
			for (int influence = 0; influence < 4; ++influence) {
				vertex.Joints[influence] = uint16_t(random() % joints);
				const uint32_t share = influence == 3 ? left : random() % (left + 1);
				vertex.Weights[influence] = uint16_t(share);
				left -= share;
			}
		}
		return vertices;
	}

	core::CFrame Turned(glm::vec3 at, glm::vec3 axis, float angle) {
		return core::CFrame({at.x, at.y, at.z}, glm::angleAxis(angle, glm::normalize(axis)));
	}

	glm::vec3 Random(std::mt19937 &random, float reach) {
		std::uniform_real_distribution<float> where(-reach, reach);
		return {where(random), where(random), where(random)};
	}

	// How far the corners really are from one pose to the other.
	float Truth(
		std::span<const assets::MeshVertex> vertices,
		std::span<const core::CFrame> before,
		std::span<const core::CFrame> now
	) {
		std::vector<glm::vec3> from, to, normals;
		SkinMesh(vertices, before, from, normals);
		SkinMesh(vertices, now, to, normals);
		float most = 0.0f;
		for (size_t corner = 0; corner < from.size(); ++corner)
			most = std::max(most, glm::distance(from[corner], to[corner]));
		return most;
	}
}

TEST_CASE("a pose's shift is never less than its corners move", "[render][raytrace]") {
	std::mt19937 random(5);
	constexpr uint32_t JOINTS = 12;
	const std::vector<assets::MeshVertex> vertices = Body(random, JOINTS);
	const std::vector<JointReach> reaches = ReachOfJoints(vertices);
	REQUIRE(reaches.size() == JOINTS);

	std::vector<core::CFrame> still(JOINTS), other(JOINTS);
	double loosest = 0.0;
	for (const float size : {1e-4f, 1e-2f, 0.3f, 3.0f})
		for (int round = 0; round < 50; ++round) {
			for (uint32_t joint = 0; joint < JOINTS; ++joint) {
				const glm::vec3 axis = Random(random, 1.0f) + glm::vec3(0, 1e-3f, 0);
				const float angle = std::uniform_real_distribution<float>(-3.0f, 3.0f)(random);
				still[joint] = Turned(Random(random, 0.5f), axis, angle);
				const core::CFrame step = Turned(Random(random, 0.2f * size), Random(random, 1.0f), size);
				other[joint] = step * still[joint];
			}
			const float shift = PoseShift(reaches, still, other), truth = Truth(vertices, still, other);
			// Corners are rounded where they are, about a metre from the middle.
			CHECK(shift >= truth - 1e-6f);
			loosest = std::max(loosest, double(shift) / truth);
		}
	// A bound that says much more than the truth would pose bodies for nothing.
	CHECK(loosest < 4.0);

	CHECK(PoseShift(reaches, still, still) == 0.0f);
	// The same turn written the other way round.
	std::vector<core::CFrame> written = still;
	for (core::CFrame &joint : written) {
		const glm::quat turn = joint.Rotation();
		joint = core::CFrame(joint.Position, -turn);
	}
	CHECK(PoseShift(reaches, still, written) == 0.0f);
	CHECK(PoseShift(reaches, std::span(still).first(3), still) == std::numeric_limits<float>::infinity());
	still[2].Position.X = std::numeric_limits<float>::quiet_NaN();
	CHECK(PoseShift(reaches, still, other) == std::numeric_limits<float>::infinity());
	// A joint no corner follows moves nothing.
	other = written;
	other.push_back(Turned({9, 9, 9}, {1, 0, 0}, 1.0f));
	written.emplace_back();
	CHECK(PoseShift(reaches, written, other) == 0.0f);
}

// The joints of a body that walks without moving a limb are taken relative to where it stands on
// each tick, so they are the same but for their last bits.
TEST_CASE("a body that is only carried along keeps its pose", "[render][raytrace]") {
	std::mt19937 random(8);
	constexpr uint32_t JOINTS = 12;
	const std::vector<JointReach> reaches = ReachOfJoints(Body(random, JOINTS));
	std::vector<core::CFrame> bones(JOINTS), binds(JOINTS);
	for (uint32_t joint = 0; joint < JOINTS; ++joint) {
		bones[joint] = Turned(Random(random, 0.8f), Random(random, 1.0f), 0.7f);
		binds[joint] = Turned(Random(random, 0.8f), Random(random, 1.0f), 0.4f).Inverse();
	}
	for (const float away : {0.0f, 100.0f, 1000.0f, 4000.0f}) {
		PoseTurns turns;
		std::vector<core::CFrame> posed, now(JOINTS);
		uint32_t unlike = 0, poses = 0;
		uint64_t last = 0;
		constexpr uint32_t TICKS = 600;
		float furthest = 0.0f;
		for (uint32_t tick = 1; tick <= TICKS; ++tick) {
			// Five metres a second around a bend.
			const float along = float(tick) * 5.0f / 60.0f;
			const core::CFrame stands = Turned(
				{away + 10.0f * std::cos(along * 0.1f), 1.0f, away + 10.0f * std::sin(along * 0.1f)},
				{0, 1, 0},
				-along * 0.1f
			);
			for (uint32_t joint = 0; joint < JOINTS; ++joint)
				now[joint] = stands.Inverse() * ((stands * bones[joint]) * binds[joint]);
			if (posed.empty()) posed = now;
			unlike += std::ranges::equal(
						  posed,
						  now,
						  [](const core::CFrame &a, const core::CFrame &b) {
							  return a.Position == b.Position && a.Rotation() == b.Rotation();
						  }
					  )
						  ? 0
						  : 1;
			// Seen from four metres.
			PoseWait body{PoseShift(reaches, posed, now) * PIXELS / 4.0f, PIXELS / 4.0f, 2592, last, 0};
			furthest = std::max(furthest, body.Pixels);
			if (turns.Take({&body, 1}, tick, BUDGET).empty()) continue;
			++poses;
			posed = now;
			last = tick;
		}
		INFO(
			away << " m out: joints unlike on " << unlike << " of " << TICKS << " ticks, at most " << furthest
				 << " pixels, posed " << poses << " times"
		);
		CHECK(unlike > TICKS / 2);
		// So far out the picture itself shakes by more than what counts as still.
		CHECK(poses <= (away > 1000.0f ? TICKS / 4 : 0));
	}
}

// Bodies on a plain around the eye wave their limbs, many more than one update can pose.
TEST_CASE("near bodies keep up with their picture and far ones get their turn", "[render][raytrace]") {
	struct Crowd {
		const char *Name;
		uint32_t Near, Far, Still, NearTriangles, FarTriangles;
		// Whether what is near fits into its share of the budget.
		bool Fits;
	};
	constexpr Crowd CROWDS[] = {
		{"a few", 3, 9, 4, 2592, 2592, true},
		{"a crowd", 6, 190, 30, 2592, 2592, true},
		// Those in front alone are more than there is room for, and still nobody is left out.
		{"a crowd at the eye", 60, 60, 10, 2592, 2592, false},
		// The far ones cost more than the whole budget each.
		{"giants behind", 4, 6, 2, 2592, 80000, true},
	};
	for (const Crowd &crowd : CROWDS) {
		INFO(crowd.Name);
		std::mt19937 random(3);
		struct Body {
			float Distance, Phase, Shift;
			uint32_t Triangles;
			bool Moves;
			float Posed = 0.0f;
			uint64_t Last = 0, Due = 0, Deadline = 0, Poses = 0;
		};
		std::vector<Body> bodies;
		std::uniform_real_distribution<float> near(2.0f, 4.0f), far(20.0f, 100.0f), phase(0.0f, 6.28f);
		for (uint32_t index = 0; index < crowd.Near + crowd.Far + crowd.Still; ++index) {
			const bool front = index < crowd.Near;
			bodies.push_back(
				{front ? near(random) : far(random),
				 phase(random),
				 0.3f,
				 front ? crowd.NearTriangles : crowd.FarTriangles,
				 index < crowd.Near + crowd.Far}
			);
		}
		PoseTurns turns;
		std::vector<PoseWait> waits(bodies.size());
		uint64_t taken = 0, latest = 0, most = 0;
		float lag = 0.0f;
		constexpr uint64_t UPDATES = 1200, SETTLED = 300;
		for (uint64_t update = 1; update <= UPDATES; ++update) {
			// A hand that goes back and forth by 0.3 m, two metres a second at its fastest, in a
			// picture every 240th of a second.
			const auto hand = [&](const Body &body) {
				return body.Moves ? body.Shift * std::sin(body.Phase + float(update) / 240.0f * 6.67f) : 0.0f;
			};
			for (size_t index = 0; index < bodies.size(); ++index) {
				const Body &body = bodies[index];
				waits[index] = {
					body.Last == 0 ? std::numeric_limits<float>::infinity()
								   : std::abs(hand(body) - body.Posed) * PIXELS / body.Distance,
					PIXELS / body.Distance,
					body.Triangles,
					body.Last,
					body.Due
				};
			}
			const std::span<const uint32_t> chosen = turns.Take(waits, update, BUDGET);
			uint64_t spent = 0;
			for (size_t index = 0; index < bodies.size(); ++index) {
				Body &body = bodies[index];
				const bool fresh = waits[index].Due == update;
				body.Due = waits[index].Due;
				if (!fresh) continue;
				uint64_t before = 0;
				for (const PoseWait &other : waits)
					if (other.Due != 0 && other.Due <= update) before += other.Triangles;
				body.Deadline = update + (4 * before + BUDGET - 1) / BUDGET;
			}
			uint32_t left = 0;
			for (const uint32_t index : chosen) {
				Body &body = bodies[index];
				if (body.Due > body.Last && body.Last != 0) latest = std::max(latest, update - body.Due);
				CHECK(update <= body.Deadline);
				body.Posed = hand(body);
				body.Last = update;
				body.Due = 0;
				++body.Poses;
				spent += body.Triangles;
			}
			taken += spent;
			most = std::max(most, spent);
			for (size_t index = 0; index < bodies.size(); ++index) {
				const Body &body = bodies[index];
				left += body.Due != 0;
				// Whoever waits is still within the time it was promised.
				CHECK((body.Due == 0 || update < body.Deadline));
				const float behind = std::abs(hand(body) - body.Posed) * PIXELS / body.Distance;
				if (update > SETTLED && index < crowd.Near) lag = std::max(lag, behind);
				// Nothing but the budget keeps one back that is off by more than can be seen.
				if (body.Due == 0 && body.Last != 0) CHECK(behind <= pose_error::SEEN);
			}
			CHECK(turns.Waiting() == left);
		}
		INFO(
			"near bodies at most " << lag << " pixels behind, longest wait " << latest << " updates, "
								   << taken / UPDATES << " triangles an update, at most " << most
		);
		if (crowd.Fits) CHECK(lag <= pose_error::SEEN);
		// What is saved up for the last quarter is spent again, never more.
		const uint64_t dearest = std::max(crowd.NearTriangles, crowd.FarTriangles);
		CHECK(taken <= UPDATES * std::max(BUDGET, dearest + BUDGET / 4));
		for (size_t index = 0; index < bodies.size(); ++index) {
			if (bodies[index].Moves)
				CHECK(bodies[index].Poses > 3);
			else
				CHECK(bodies[index].Poses == 1);
		}
	}
}

TEST_CASE("bodies without an error to go by take turns", "[render][raytrace]") {
	constexpr float ANY = std::numeric_limits<float>::infinity();
	PoseTurns turns;
	std::vector<uint64_t> posed(40), due(40);
	std::vector<PoseWait> waits(40);
	for (uint64_t update = 1; update <= 200; ++update) {
		for (size_t index = 0; index < waits.size(); ++index)
			waits[index] = {ANY, 0.0f, 2592, posed[index], due[index]};
		const std::span<const uint32_t> chosen = turns.Take(waits, update, BUDGET);
		for (size_t index = 0; index < waits.size(); ++index)
			due[index] = waits[index].Due;
		for (const uint32_t index : chosen) {
			posed[index] = update;
			due[index] = 0;
		}
		// Forty times 2,592 triangles are a little over three budgets.
		if (update > 10) CHECK(update - std::ranges::min(posed) <= 5);
	}
	// All at once without a budget, and one at a time with none to speak of.
	CHECK(turns.Take(waits, 300, std::numeric_limits<uint64_t>::max()).size() == waits.size());
	CHECK(turns.Waiting() == 0);
	CHECK(turns.Take(waits, 301, 0).size() == 1);
	CHECK(turns.Waiting() == waits.size() - 1);
	CHECK(turns.Take({}, 302, BUDGET).empty());
	CHECK(turns.Waiting() == 0);
}
