// The strand system over a real world: a strand held by its first point
// hangs from its part with every segment within 1% of its rest, draws as a
// tube or a ribbon, drapes over a DeformCollider capsule of its group with no
// segment inside it, is carried through a teleport exactly with TeleportMode
// Keep, feels its part's motion only up to WorldSpeedLimit, and strands under
// one part are one solve that resets together.

#include "HeavyCloth.hpp"

#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.deform.strandsystem")
TEST_DEPENDS("engine.deform.particles")

using namespace engine;
using core::CFrame;
using core::Vector3;

namespace {
	float Distance(const Vector3 &a, const Vector3 &b) {
		return (a - b).Magnitude();
	}

	// A part in a model under a root folder (as under Workspace) and strands
	// hanging from it.
	struct Fringe {
		ecs::Store Store{"strands"};
		ecs::Entity Model, Holder;

		Fringe() {
			scene::RegisterSceneClasses();
			const ecs::Entity root = Store.CreateInstance(ecs::Classes::Find(core::Name("Folder")));
			Model = Store.CreateInstance(ecs::Classes::Find(core::Name("Model")));
			Store.SetParent(Model, root);
			Holder = Store.CreateInstance(scene::PartClass());
			Store.SetParent(Holder, Model);
			Store.GetMutable<scene::Collider>(Holder)->Trigger = true;
			Place(CFrame(Vector3(0, 10, 0)));
		}

		void Place(const CFrame &frame) {
			Store.GetMutable<scene::Transform>(Holder)->Frame = frame;
		}

		// A strand of `count` points `step` apart down -Y from `start` in the
		// holder's frame, held by its first point.
		ecs::Entity Strand(int count, float step, const Vector3 &start = Vector3()) {
			const ecs::Entity strand = engine::deform::test::MakeHeavy(Store, scene::ClothStrandClass());
			Store.SetParent(strand, Holder);
			std::vector<Vector3> points;
			for (int k = 0; k < count; ++k)
				points.push_back(start + Vector3(0, -step * float(k), 0));
			REQUIRE(scene::SetStrandPoints(Store, strand, points));
			return strand;
		}

		scene::ClothStrand &Row(ecs::Entity strand) {
			return *Store.GetMutable<scene::ClothStrand>(strand);
		}

		std::vector<Vector3> Particles(ecs::Entity strand) {
			const auto particles = deform::StrandParticlesOf(Store, strand);
			REQUIRE(particles);
			return std::vector<Vector3>(particles->begin(), particles->end());
		}

		void Run(int ticks, bool present = false) {
			for (int i = 0; i < ticks; ++i)
				deform::StepStrands(Store, 1.0f / 60.0f, present);
		}
	};

	// The largest stretch of any segment, as a share of its rest.
	float WorstStrain(const std::vector<Vector3> &points, float rest) {
		float worst = 0.0f;
		for (size_t k = 0; k + 1 < points.size(); ++k)
			worst = std::max(worst, Distance(points[k + 1], points[k]) / rest - 1.0f);
		return worst;
	}

	// The closest points' distance between segments p1-q1 and p2-q2,
	// sampled finely enough for the checks here.
	float SegmentGap(const Vector3 &p1, const Vector3 &q1, const Vector3 &p2, const Vector3 &q2) {
		float best = INFINITY;
		for (int i = 0; i <= 32; ++i) {
			const Vector3 a = p1.Lerp(q1, float(i) / 32.0f);
			const Vector3 d = q2 - p2;
			const float t = std::clamp((a - p2).Dot(d) / d.Dot(d), 0.0f, 1.0f);
			best = std::min(best, Distance(a, p2 + d * t));
		}
		return best;
	}
}

TEST_CASE("a held strand hangs from its part with every segment within 1% of its rest", "[deform]") {
	Fringe fringe;
	const ecs::Entity strand = fringe.Strand(12, 0.25f);
	CHECK_FALSE(deform::StrandParticlesOf(fringe.Store, strand));
	fringe.Row(strand).Mass = 0.5f;
	fringe.Row(strand).Damping = 0.2f;
	float worst = 0.0f;
	for (int tick = 0; tick < 360; ++tick) {
		// Swung hard sideways for the first two seconds.
		const float x = tick < 120 ? 3.0f * std::sin(float(tick) * 0.3f) : 0.0f;
		fringe.Place(CFrame(Vector3(x, 10, 0)));
		fringe.Run(1);
		worst = std::max(worst, WorstStrain(fringe.Particles(strand), 0.25f));
	}
	CHECK(worst <= 0.0101f);
	const std::vector<Vector3> hung = fringe.Particles(strand);
	CHECK(Distance(hung[0], Vector3(0, 10, 0)) < 1e-5f);
	// Settled under its holder.
	CHECK(Distance(hung.back(), Vector3(0, 10 - 0.25f * 11, 0)) < 0.1f);
}

TEST_CASE("a strand draws as a tube of its sides or a ribbon, only when presenting", "[deform]") {
	Fringe fringe;
	const ecs::Entity strand = fringe.Strand(6, 0.5f);
	fringe.Row(strand).Sides = 5;
	fringe.Run(1, false);
	CHECK(fringe.Store.Get<scene::EditableMesh>(strand)->Positions.empty());
	fringe.Run(1, true);
	const auto *mesh = fringe.Store.Get<scene::EditableMesh>(strand);
	// A ring a point and a centre for each end's cap.
	CHECK(mesh->Positions.size() == 6 * 5 + 2);
	CHECK(mesh->Indices.size() == (5 * 5 * 2 + 2 * 5) * 3);
	const auto *bounds = fringe.Store.Get<scene::Bounds>(strand);
	CHECK(bounds->HalfExtent.Y > 1.2f);
	fringe.Row(strand).Sides = 0;
	fringe.Run(1, true);
	mesh = fringe.Store.Get<scene::EditableMesh>(strand);
	CHECK(mesh->Positions.size() == 6 * 4);
	CHECK(mesh->Indices.size() == 5 * 4 * 3);
}

TEST_CASE("a strand moved every tick looks as one drawn from the start does", "[deform]") {
	for (const bool particles : {false, true})
		for (const int sides : {0, 4}) {
			CAPTURE(particles, sides);
			Fringe moved, built;
			const auto prepare = [&](Fringe &fringe) {
				const ecs::Entity strand = fringe.Strand(6, 0.5f);
				fringe.Row(strand).Sides = sides;
				fringe.Row(strand).ShowParticles = particles;
				return strand;
			};
			const ecs::Entity one = prepare(moved), other = prepare(built);
			const uint32_t *triangles = nullptr;
			for (int tick = 0; tick < 20; ++tick) {
				const CFrame at(Vector3(std::sin(float(tick) * 0.4f), 10, 0));
				moved.Place(at);
				built.Place(at);
				moved.Run(1, true);
				built.Run(1, tick == 19);
				const auto &held = moved.Store.Get<scene::EditableMesh>(one)->Indices.Read();
				if (tick == 0) triangles = held.data();
				// The triangles stay the ones first made.
				CHECK(held.data() == triangles);
			}
			const auto &left = *moved.Store.Get<scene::EditableMesh>(one);
			const auto &right = *built.Store.Get<scene::EditableMesh>(other);
			CHECK(left.Positions == right.Positions);
			CHECK(left.Normals == right.Normals);
			CHECK(left.Indices == right.Indices);
			CHECK(left.Colours == right.Colours);
			CHECK(
				moved.Store.Get<scene::Bounds>(one)->HalfExtent ==
				built.Store.Get<scene::Bounds>(other)->HalfExtent
			);
			CHECK(
				moved.Store.Get<scene::Transform>(one)->Frame.Position ==
				built.Store.Get<scene::Transform>(other)->Frame.Position
			);
		}
}

TEST_CASE("a strand held over a DeformCollider capsule leaves no segment inside it", "[deform]") {
	// Twelve points along +X from just above a horizontal capsule leg that
	// swings back and forth under them.
	auto deepest = [](bool collide) {
		Fringe fringe;
		const ecs::Entity strand = engine::deform::test::MakeHeavy(fringe.Store, scene::ClothStrandClass());
		fringe.Store.SetParent(strand, fringe.Holder);
		std::vector<Vector3> points;
		for (int k = 0; k < 12; ++k)
			points.push_back(Vector3(-1.0f + 0.2f * float(k), 0, 0));
		REQUIRE(scene::SetStrandPoints(fringe.Store, strand, points));
		fringe.Row(strand).Radius = 0.03f;
		if (collide) fringe.Store.GetMutable<scene::DeformColliderGroup>(strand)->Group = core::Name("Legs");
		const ecs::Entity limb = fringe.Store.CreateInstance(scene::PartClass());
		fringe.Store.SetParent(limb, fringe.Model);
		fringe.Store.GetMutable<scene::Collider>(limb)->Trigger = true;
		const ecs::Entity leg = fringe.Store.CreateInstance(scene::DeformColliderClass());
		auto *row = fringe.Store.GetMutable<scene::DeformCollider>(leg);
		row->Shape = scene::DeformColliderShape::Capsule;
		row->Radius = 0.4f;
		row->Length = 3.0f;
		row->Group = core::Name("Legs");
		// Along Z, under the strand's middle.
		row->Offset = CFrame(Vector3(), glm::angleAxis(1.5707963f, glm::vec3(1, 0, 0)));
		fringe.Store.SetParent(leg, limb);
		float worst = 0.0f;
		for (int tick = 0; tick < 300; ++tick) {
			const float swing = 0.6f * std::sin(float(tick) * 0.08f);
			fringe.Store.GetMutable<scene::Transform>(limb)->Frame = CFrame(Vector3(swing, 9.3f, 0));
			fringe.Run(1);
			const CFrame axis = fringe.Store.Get<scene::Transform>(limb)->Frame * row->Offset;
			const Vector3 a = axis.PointToWorldSpace(Vector3(0, -1.5f, 0));
			const Vector3 b = axis.PointToWorldSpace(Vector3(0, 1.5f, 0));
			const std::vector<Vector3> p = fringe.Particles(strand);
			for (size_t k = 0; k + 1 < p.size(); ++k)
				worst = std::max(worst, row->Radius - SegmentGap(p[k], p[k + 1], a, b));
		}
		return worst;
	};
	CHECK(deepest(false) > 0.2f);
	CHECK(deepest(true) <= 0.0f);
}

TEST_CASE("TeleportMode Keep carries a strand through a jump exactly", "[deform]") {
	const CFrame jump =
		CFrame(Vector3(40, 5, -30)) * CFrame(Vector3(), glm::angleAxis(0.9f, glm::vec3(0, 1, 0)));
	auto run = [&](bool teleport) {
		Fringe fringe;
		const ecs::Entity strand = fringe.Strand(8, 0.3f);
		fringe.Row(strand).Gravity = Vector3();
		fringe.Store.GetMutable<scene::DeformInertia>(strand)->TeleportDistance = 10.0f;
		for (int tick = 0; tick < 40; ++tick) {
			fringe.Place(CFrame(Vector3(std::sin(float(tick) * 0.2f), 10, 0)));
			fringe.Run(1);
		}
		if (teleport) fringe.Place(jump * fringe.Store.Get<scene::Transform>(fringe.Holder)->Frame);
		fringe.Run(1);
		return fringe.Particles(strand);
	};
	const std::vector<Vector3> stayed = run(false), kept = run(true);
	// Swinging when it jumped.
	CHECK(Distance(stayed.back(), stayed[0] + Vector3(0, -2.1f, 0)) > 0.1f);
	for (size_t k = 0; k < kept.size(); ++k)
		CHECK(Distance(kept[k], jump.PointToWorldSpace(stayed[k])) < 1e-4f);
}

TEST_CASE("a strand feels its part's motion only up to WorldSpeedLimit", "[deform]") {
	// The part runs along +X at 30 studs a second: the free point's speed
	// relative to it is what the strand felt, and under gravity a pendulum
	// starting at its lowest point gets no faster than that.
	auto fastest = [](float limit) {
		Fringe fringe;
		const ecs::Entity strand = fringe.Strand(2, 1.0f);
		fringe.Row(strand).Damping = 1.0f;
		fringe.Store.GetMutable<scene::DeformInertia>(strand)->WorldSpeedLimit = limit;
		const float dt = 1.0f / 60.0f, speed = 30.0f;
		fringe.Run(1);
		Vector3 last = fringe.Particles(strand)[1];
		float most = 0.0f;
		for (int tick = 1; tick <= 120; ++tick) {
			fringe.Place(CFrame(Vector3(speed * dt * float(tick), 10, 0)));
			fringe.Run(1);
			const Vector3 now = fringe.Particles(strand)[1];
			most = std::max(most, Distance(now - Vector3(speed * dt, 0, 0), last) / dt);
			last = now;
		}
		return most;
	};
	CHECK(fastest(0.0f) > 20.0f);
	CHECK(fastest(2.0f) < 2.0f + 0.05f);
}

TEST_CASE("strands under one part are one solve and reset together", "[deform]") {
	Fringe fringe;
	const ecs::Entity a = fringe.Strand(5, 0.2f, Vector3(-0.5f, 0, 0));
	const ecs::Entity b = fringe.Strand(7, 0.2f, Vector3(0.5f, 0, 0));
	fringe.Row(b).TearStretch = 1.2f;
	fringe.Run(30);
	CHECK(fringe.Particles(a).size() == 5);
	CHECK(fringe.Particles(b).size() == 7);
	CHECK(deform::TornSegments(fringe.Store, b) == 0);
	CHECK(deform::ResetStrands(fringe.Store, b));
	CHECK_FALSE(deform::StrandParticlesOf(fringe.Store, a));
	fringe.Run(1);
	CHECK(Distance(fringe.Particles(a)[0], Vector3(-0.5f, 10, 0)) < 1e-5f);
	deform::ForgetStrands(fringe.Store);
	CHECK_FALSE(deform::StrandParticlesOf(fringe.Store, b));
}

TEST_CASE("a world with no strand in it costs the strand step nothing", "[deform][idle]") {
	Fringe fringe;
	const auto step = [&] { fringe.Run(1); };
	CHECK(testing::CountWork(step)["deform.strands.step"].Hits == 0);
	const ecs::Entity strand = fringe.Strand(6, 0.2f);
	const auto first = testing::CountWork(step);
	CHECK(first["deform.strands.step"].Changed == 1);
	CHECK(first["deform.strands.build"].Hits == 1);
	CHECK(testing::CountWork(step)["deform.strands.build"].Hits == 0);
	fringe.Store.DestroyInstance(strand);
	CHECK(testing::CountWork(step)["deform.strands.step"].Hits == 1);
	CHECK(testing::CountWork(step)["deform.strands.step"].Hits == 0);
}
