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
	chain.Anchors.push_back({0, Vector3(5, 5, 5), 1.0f, {}});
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
	chain.Anchors.push_back({1, Vector3(10, 0, 0), 1.0f, {}});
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

namespace {
	// A particle resting on a plane tilted `degrees` about Z, with Friction
	// `mu`: how far it moves over `steps` steps of four substeps.
	float SlideOnSlope(float degrees, float mu, int steps) {
		Collider slope;
		slope.Shape = ColliderShape::Plane;
		slope.Frame = CFrame::FromAxisAngle(Vector3(0, 0, 1), degrees * 3.14159265f / 180.0f);
		ParticleSystem system;
		const Vector3 start = slope.Frame.PointToWorldSpace(Vector3(0, 0.05f, 0));
		system.AddParticle(start, 1.0f);
		Settings settings;
		settings.Thickness = 0.05f;
		settings.Friction = mu;
		for (int i = 0; i < steps; ++i)
			system.Step(1.0f / 60.0f, settings, std::span(&slope, 1));
		return Length(system.Positions[0] - start);
	}
}

TEST_CASE("friction holds a particle on a gentle slope and lets it slide on a steep one", "[deform]") {
	// tan 20 degrees is 0.36, under the friction of 0.5; tan 40 degrees is 0.84.
	CHECK(SlideOnSlope(20.0f, 0.5f, 75) < 0.01f);
	CHECK(SlideOnSlope(40.0f, 0.5f, 75) > 1.0f);
	CHECK(SlideOnSlope(20.0f, 0.0f, 75) > 1.0f);
}

TEST_CASE("a particle on a moving box rides along with it", "[deform]") {
	Collider box;
	box.Shape = ColliderShape::Box;
	box.Size = Vector3(5, 0.5f, 5);
	ParticleSystem system;
	system.AddParticle(Vector3(0, 0.55f, 0), 1.0f);
	Settings settings;
	settings.Friction = 0.6f;
	for (int i = 0; i < 60; ++i) {
		CFrame next(Vector3(float(i + 1) * 0.02f, 0, 0));
		box.From = box.Frame;
		box.Frame = next;
		system.Step(1.0f / 60.0f, settings, std::span(&box, 1));
	}
	// The box went 1.2 studs; the particle with it, on top.
	CHECK(system.Positions[0].X == Approx(1.2f).margin(0.02));
	CHECK(system.Positions[0].Y == Approx(0.55f).margin(0.01));
}

TEST_CASE("a fast sphere meets a sheet instead of passing through it", "[deform]") {
	// 0.8 radius at 80 studs a second into a stretchy 32 x 24 sheet held on
	// three sides, 12 substeps: the sheet bags in front of the sphere and no
	// particle is left behind it inside its silhouette.
	ParticleSystem system;
	const int columns = 32, rows = 24;
	const float width = 8.0f, height = 6.0f;
	for (int r = 0; r < rows; ++r)
		for (int c = 0; c < columns; ++c) {
			const bool edge = c == 0 || c == columns - 1 || r == rows - 1;
			system.AddParticle(
				Vector3(
					(float(c) / (columns - 1) - 0.5f) * width, (float(r) / (rows - 1) - 0.5f) * height, 0
				),
				edge ? 0.0f : float(columns * rows)
			);
		}
	for (int r = 0; r < rows; ++r)
		for (int c = 0; c < columns; ++c) {
			const uint32_t p = uint32_t(r * columns + c);
			if (c + 1 < columns) system.Connect(p, p + 1, 1e-2f, LinkKind::Stretch);
			if (r + 1 < rows) system.Connect(p, p + uint32_t(columns), 1e-2f, LinkKind::Stretch);
		}
	Settings settings;
	settings.Gravity = Vector3();
	settings.Substeps = 12;
	settings.EdgeCollision = true;
	Collider ball;
	ball.Size = Vector3(0.8f, 0, 0);
	ball.Frame = CFrame(Vector3(0, 0, -3));
	for (int i = 0; i < 4; ++i) {
		ball.From = ball.Frame;
		ball.Frame = CFrame(ball.Frame.Position + Vector3(0, 0, 80.0f / 60.0f));
		system.Step(1.0f / 60.0f, settings, std::span(&ball, 1));
	}
	// The ball is now over 2 studs past where the sheet was.
	REQUIRE(ball.Frame.Position.Z > 2.3f);
	float nearest = 1e9f;
	for (const Vector3 &p : system.Positions)
		nearest = std::min(nearest, Length(p - ball.Frame.Position));
	CHECK(nearest >= 0.85f - 1e-3f);
	size_t behind = 0;
	for (size_t i = 0; i < system.Count(); ++i) {
		const Vector3 &p = system.Positions[i];
		const Vector3 offset = p - ball.Frame.Position;
		// Within the ball's silhouette, but on the side it came from.
		if (p.X * p.X + p.Y * p.Y < 0.5f * 0.5f && offset.Z < -0.8f) ++behind;
	}
	CHECK(behind == 0);
}

TEST_CASE("tethers keep a long hanging chain within its slack", "[deform]") {
	ParticleSystem chain = Chain(64);
	for (size_t i = 0; i < chain.Count(); ++i) {
		chain.Positions[i] = chain.Previous[i] = chain.RestPositions[i] = Vector3(0, -float(i) * 0.1f, 0);
	}
	for (Link &link : chain.Links)
		link.Rest = 0.1f;
	const uint32_t held[] = {0};
	chain.Tether(held, 0.01f, true);
	CHECK(chain.Tethers.size() == 63);
	Settings settings;
	settings.Iterations = 1;
	for (int i = 0; i < 120; ++i)
		chain.Step(1.0f / 60.0f, settings, {});
	// The whole chain is at most 1% longer than its rest, end to end.
	CHECK(Length(chain.Positions[63] - chain.Positions[0]) <= 6.3f * 1.01f + 1e-3f);
}

TEST_CASE("the rotation of a fit is found from a rough start", "[deform]") {
	// A = R S, S symmetric positive: the rotation part is R.
	const glm::mat3 stretch(
		glm::vec3(1.4f, 0.1f, 0.0f), glm::vec3(0.1f, 0.8f, 0.05f), glm::vec3(0.0f, 0.05f, 1.1f)
	);
	for (const float degrees : {10.0f, 60.0f, 120.0f}) {
		const glm::quat truth =
			glm::angleAxis(glm::radians(degrees), glm::normalize(glm::vec3(0.3f, 1.0f, -0.2f)));
		const glm::mat3 fit = glm::mat3_cast(truth) * stretch;
		glm::quat found(1.0f, 0.0f, 0.0f, 0.0f);
		ExtractRotation(fit, found, 20);
		CHECK(std::abs(std::abs(glm::dot(found, truth)) - 1.0f) < 1e-5f);
		// Warm started from close by, three steps are enough.
		glm::quat warm = glm::normalize(glm::slerp(truth, glm::quat(1, 0, 0, 0), 0.1f));
		ExtractRotation(fit, warm, 3);
		CHECK(std::abs(std::abs(glm::dot(warm, truth)) - 1.0f) < 1e-5f);
	}
}

TEST_CASE("a rotating cluster turns its lump with it instead of lagging as a translation", "[deform]") {
	// Eight particles of a cube, one held still in a frame turned 90 degrees:
	// the free ones follow the turned shape, not the unturned one.
	ParticleSystem system;
	std::vector<Vector3> shape;
	for (int i = 0; i < 8; ++i) {
		const Vector3 q((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f);
		shape.push_back(q);
		// Placed turned 90 degrees about Y.
		system.AddParticle(Vector3(q.Z, q.Y, -q.X), 1.0f);
	}
	Cluster cluster;
	for (uint32_t i = 0; i < 8; ++i)
		cluster.Members.push_back(i);
	cluster.Shape = shape;
	cluster.Share = 1.0f;
	cluster.Rotate = true;
	system.Clusters.push_back(cluster);
	Settings settings;
	settings.Gravity = Vector3();
	for (int i = 0; i < 10; ++i)
		system.Step(1.0f / 60.0f, settings, {});
	// The turned cube is already its shape: nothing moves.
	for (int i = 0; i < 8; ++i)
		CHECK(
			Length(
				system.Positions[size_t(i)] -
				Vector3(shape[size_t(i)].Z, shape[size_t(i)].Y, -shape[size_t(i)].X)
			) < 1e-3f
		);
}

TEST_CASE("a collider with mass is told the momentum its contacts gave the particles", "[deform]") {
	// A ball held pressed into a sheet held at its rim: each step its contacts
	// push particles down, so the ball, given the opposite, would be held up.
	ParticleSystem system;
	const int side = 17;
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c) {
			const bool rim = r == 0 || c == 0 || r == side - 1 || c == side - 1;
			system.AddParticle(Vector3(float(c - 8) * 0.25f, 0, float(r - 8) * 0.25f), rim ? 0.0f : 100.0f);
		}
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c) {
			const uint32_t p = uint32_t(r * side + c);
			if (c + 1 < side) system.Connect(p, p + 1, 1e-3f, LinkKind::Stretch);
			if (r + 1 < side) system.Connect(p, p + uint32_t(side), 1e-3f, LinkKind::Stretch);
		}
	Collider ball;
	ball.Size = Vector3(0.8f, 0, 0);
	ball.Frame = CFrame(Vector3(0, 0.6f, 0));
	ball.Mass = 5.0f;
	Settings settings;
	settings.Substeps = 8;
	Vector3 total;
	for (int i = 0; i < 60; ++i) {
		system.Step(1.0f / 60.0f, settings, std::span(&ball, 1));
		REQUIRE(system.ColliderImpulses.size() == 1);
		total = total + system.ColliderImpulses[0];
	}
	CHECK(total.Y < -0.1f);
	// A collider without mass is told nothing.
	ball.Mass = 0.0f;
	system.Step(1.0f / 60.0f, settings, std::span(&ball, 1));
	CHECK(system.ColliderImpulses[0].MagnitudeSquared() == 0.0f);
}

TEST_CASE("cloth pressed between a cup and a table holds the cup and no more", "[deform]") {
	// A sheet lying on a fixed slab, a 0.5 kg ball resting on it. The solver
	// meets the ball on every pass while the slab undoes it, so what the
	// contacts gave the particles is several times the ball's weight a step;
	// the push back stops the ball's approach and never throws it.
	ParticleSystem system;
	const int side = 9;
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c)
			system.AddParticle(Vector3(float(c - 4) * 0.25f, 0.05f, float(r - 4) * 0.25f), 100.0f);
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c) {
			const uint32_t p = uint32_t(r * side + c);
			if (c + 1 < side) system.Connect(p, p + 1, 1e-4f, LinkKind::Stretch);
			if (r + 1 < side) system.Connect(p, p + uint32_t(side), 1e-4f, LinkKind::Stretch);
		}
	Collider slab;
	slab.Shape = ColliderShape::Box;
	slab.Size = Vector3(2, 0.5f, 2);
	slab.Frame = CFrame(Vector3(0, -0.5f, 0));
	Collider ball;
	ball.Size = Vector3(0.4f, 0, 0);
	ball.Frame = CFrame(Vector3(0, 0.4f, 0));
	ball.Mass = 0.5f;
	Settings settings;
	settings.Substeps = 10;
	settings.Iterations = 2;
	settings.Thickness = 0.05f;
	settings.Friction = 0.8f;
	const std::array colliders{slab, ball};
	const float dt = 1.0f / 60.0f, g = 196.2f;
	for (int i = 0; i < 30; ++i)
		system.Step(dt, settings, colliders);
	const Vector3 push = system.ColliderImpulses[1];
	const float weight = ball.Mass * g * dt;
	CHECK(push.Y < -2.0f * weight);
	// Falling at what one step of gravity gives it, the ball gets its weight back.
	const Vector3 back = PushBack(push, system.ColliderDrags[1], ball.Mass, Vector3(0, -g * dt, 0), 0.8f);
	CHECK(back.Y == Approx(weight).margin(1e-4f));
	// Still, or lifting off, it gets nothing.
	CHECK(PushBack(push, Vector3(), ball.Mass, Vector3(), 0.8f).MagnitudeSquared() == 0.0f);
	CHECK(PushBack(push, Vector3(), ball.Mass, Vector3(0, 3, 0), 0.8f).MagnitudeSquared() == 0.0f);
	// A drag is held to Coulomb's share of the push.
	const Vector3 dragged = PushBack(Vector3(0, -1, 0), Vector3(5, 0, 0), 2.0f, Vector3(0, -1, 0), 0.5f);
	CHECK(dragged.Y == Approx(1.0f));
	CHECK(dragged.X == Approx(-0.5f));
}

TEST_CASE("a brick smaller than a cell is caught by the faces", "[deform]") {
	// A 0.2 thick slab falling through a sheet of 0.5 spacing at 30 studs a
	// second, between particles: with links tested it never passes.
	ParticleSystem system;
	const int side = 11;
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c) {
			const bool rim = r == 0 || c == 0 || r == side - 1 || c == side - 1;
			system.AddParticle(
				Vector3(float(c - 5) * 0.5f + 0.25f, 0, float(r - 5) * 0.5f + 0.25f), rim ? 0.0f : 50.0f
			);
		}
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c) {
			const uint32_t p = uint32_t(r * side + c);
			if (c + 1 < side) system.Connect(p, p + 1, 1e-3f, LinkKind::Stretch);
			if (r + 1 < side) system.Connect(p, p + uint32_t(side), 1e-3f, LinkKind::Stretch);
		}
	for (int r = 0; r + 1 < side; ++r)
		for (int c = 0; c + 1 < side; ++c) {
			const uint32_t a = uint32_t(r * side + c);
			system.Faces.push_back({a, a + 1, a + uint32_t(side) + 1});
			system.Faces.push_back({a, a + uint32_t(side) + 1, a + uint32_t(side)});
		}
	Collider brick;
	brick.Shape = ColliderShape::Box;
	brick.Size = Vector3(0.1f, 0.1f, 0.15f);
	brick.Frame = CFrame(Vector3(0, 1, 0));
	Settings settings;
	settings.Gravity = Vector3();
	settings.Substeps = 12;
	settings.EdgeCollision = true;
	for (int i = 0; i < 6; ++i) {
		brick.From = brick.Frame;
		brick.Frame = CFrame(brick.Frame.Position - Vector3(0, 0.3f, 0));
		system.Step(1.0f / 60.0f, settings, std::span(&brick, 1));
	}
	// The brick is 0.8 below where the sheet was; the sheet is under it.
	float lowest = 1e9f;
	for (const Vector3 &p : system.Positions)
		if (std::abs(p.X) < 0.5f && std::abs(p.Z) < 0.5f) lowest = std::min(lowest, p.Y);
	CHECK(lowest < brick.Frame.Position.Y - 0.1f);
}
