// The XPBD solver: links hold their length, anchors pin, colliders push out,
// volumes hold, tearing happens past its stretch, and two runs agree.

#include <engine/deform/ParticleSystem.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.deform.particles")
TEST_TIER("fast")

using namespace engine::deform;
using Catch::Approx;

namespace {
	float Length(const Vector3 &v) {
		return std::sqrt(v.MagnitudeSquared());
	}

	// A hanging chain of `count` particles one unit apart, the first fixed.
	ParticleSystem Chain(int count) {
		ParticleSystem system;
		for (int i = 0; i < count; ++i)
			system.AddParticle(Vector3(float(i), 0, 0), i == 0 ? 0.0f : 1.0f);
		for (int i = 0; i + 1 < count; ++i)
			system.Connect(uint32_t(i), uint32_t(i + 1), 0.0f, LinkKind::Stretch);
		return system;
	}
}

TEST_CASE("a rigid chain swings down and keeps its length", "[deform]") {
	ParticleSystem chain = Chain(6);
	Settings settings;
	settings.Iterations = 8;
	for (int i = 0; i < 240; ++i)
		chain.Step(1.0f / 60.0f, settings, {});
	CHECK(chain.Positions[0].X == 0.0f);
	CHECK(chain.Positions[5].Y < -3.0f);
	for (size_t i = 0; i + 1 < chain.Count(); ++i)
		CHECK(Length(chain.Positions[i + 1] - chain.Positions[i]) == Approx(1).margin(0.03));
}

TEST_CASE("a full-strength anchor holds its particle on the target", "[deform]") {
	ParticleSystem chain = Chain(3);
	chain.InverseMasses[0] = 1.0f;
	chain.Anchors.push_back({0, Vector3(5, 5, 5), 1.0f});
	chain.Step(1.0f / 60.0f, {}, {});
	CHECK(Length(chain.Positions[0] - Vector3(5, 5, 5)) < 1e-5f);
	CHECK(Length(chain.Previous[0] - Vector3(5, 5, 5)) < 1e-5f);
}

TEST_CASE("colliders push particles out to the thickness", "[deform]") {
	for (const ColliderShape shape :
		 {ColliderShape::Sphere, ColliderShape::Capsule, ColliderShape::Box, ColliderShape::Plane}) {
		ParticleSystem system;
		system.AddParticle(Vector3(0, 2, 0), 1.0f);
		Collider collider;
		collider.Shape = shape;
		collider.Size = Vector3(1, 1, 1);
		Settings settings;
		settings.Thickness = 0.1f;
		for (int i = 0; i < 300; ++i)
			system.Step(1.0f / 60.0f, settings, std::span(&collider, 1));
		Vector3 surface, normal;
		float depth = 0;
		ClosestOnCollider(collider, system.Positions[0], surface, normal, depth);
		CHECK(depth <= -0.1f + 1e-3f);
		// Resting on top: at the thickness above the shape's highest point.
		CHECK(
			system.Positions[0].Y ==
			Approx(shape == ColliderShape::Plane ? 0.1f : (shape == ColliderShape::Capsule ? 2.1f : 1.1f))
				.margin(1e-3)
		);
	}
}

TEST_CASE("a volume constraint holds a tetrahedron up against gravity", "[deform]") {
	ParticleSystem system;
	system.AddParticle(Vector3(0, 0, 0), 0.0f);
	system.AddParticle(Vector3(1, 0, 0), 0.0f);
	system.AddParticle(Vector3(0, 0, 1), 0.0f);
	system.AddParticle(Vector3(0, 1, 0), 1.0f);
	const float rest = (system.Positions[1] - system.Positions[0])
						   .Cross(system.Positions[2] - system.Positions[0])
						   .Dot(system.Positions[3] - system.Positions[0]) /
					   6.0f;
	system.Volumes.push_back({{0, 1, 2, 3}, rest, 0.0f});
	Settings settings;
	settings.Gravity = Vector3(0, -50, 0);
	settings.Iterations = 4;
	for (int i = 0; i < 120; ++i)
		system.Step(1.0f / 60.0f, settings, {});
	// The only free corner keeps the volume by keeping its height.
	CHECK(system.Positions[3].Y == Approx(1).margin(0.01));
}

TEST_CASE("a link past its tear stretch tears and stops holding", "[deform]") {
	ParticleSystem chain = Chain(2);
	chain.Anchors.push_back({1, Vector3(10, 0, 0), 1.0f});
	Settings settings;
	settings.TearStretch = 1.5f;
	settings.Gravity = Vector3();
	CHECK(chain.Step(1.0f / 60.0f, settings, {}) == 1);
	CHECK(chain.Links[0].Torn);
}

TEST_CASE("self collision keeps distant parts of a surface apart and two runs agree", "[deform]") {
	auto run = [] {
		ParticleSystem system;
		system.AddParticle(Vector3(0, 0, 0), 1.0f);
		system.AddParticle(Vector3(0, 3, 0), 1.0f);
		system.Positions[1] = Vector3(0, 0.01f, 0);
		system.Previous[1] = system.Positions[1];
		Settings settings;
		settings.Gravity = Vector3();
		settings.Thickness = 0.1f;
		settings.SelfCollision = true;
		system.Step(1.0f / 60.0f, settings, {});
		return system.Positions;
	};
	const auto first = run();
	CHECK(Length(first[1] - first[0]) == Approx(0.2f).margin(1e-4));
	CHECK(run() == first);
}
