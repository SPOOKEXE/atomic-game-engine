// Both solvers, XPBD and VBD: links hold their length, anchors pin, colliders
// push out, volumes hold, tearing happens past its stretch, friction holds on
// a gentle slope, fast shapes are met, tethers hold, links solved together
// answer as they do alone, what lies near a shape is
// listed whole, and two runs agree.

#include "../src/LinkBatches.hpp"
#include "../src/LinkSearch.hpp"
#include "../src/NearLists.hpp"
#include "../src/SelfGrid.hpp"
#include "../src/ShapeCodes.hpp"
#include "../src/StepEnergy.hpp"

#include <engine/deform/Lattice.hpp>
#include <engine/deform/ParticleSystem.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.deform.particles")
TEST_TIER("fast")

using namespace engine::deform;
using Catch::Approx;

namespace {
	float Length(const Vector3 &v) {
		return std::sqrt(v.MagnitudeSquared());
	}

	// Each case that applies to both solvers runs once under each.
	SolverKind EachSolver() {
		return GENERATE(SolverKind::XPBD, SolverKind::VBD);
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

TEST_CASE("substeps count each 1/60 s, so every tick rate steps alike", "[deform]") {
	// A 60 tick server's step, as a float, takes exactly what the row asks.
	for (int each = 1; each <= MAX_SUBSTEPS_PER_SIXTIETH; ++each)
		CHECK(SubstepsForStep(each, 1.0f / 60.0f) == each);
	CHECK(SubstepsForStep(10, 1.0f / 30.0f) == 20);
	CHECK(SubstepsForStep(4, 1.0f / 20.0f) == 12);
	// Not a whole number of sixtieths: no substep longer than 1/240 s.
	CHECK(SubstepsForStep(4, 1.0f / 50.0f) == 5);
	CHECK(SubstepsForStep(4, 1.0f / 45.0f) == 6);
	// Shorter steps keep what the row asks.
	CHECK(SubstepsForStep(4, 1.0f / 120.0f) == 4);
	// Junk: rows outside 1 to 64, and steps that are not a length of time.
	CHECK(SubstepsForStep(0, 1.0f / 60.0f) == 1);
	CHECK(SubstepsForStep(-3, 1.0f / 30.0f) == 2);
	CHECK(SubstepsForStep(500, 1.0f / 60.0f) == MAX_SUBSTEPS_PER_SIXTIETH);
	CHECK(SubstepsForStep(4, 0.0f) == 4);
	CHECK(SubstepsForStep(4, -1.0f) == 4);
	CHECK(SubstepsForStep(4, std::nanf("")) == 4);
	CHECK(SubstepsForStep(4, INFINITY) == 4);
	// A step past a second takes a second's worth.
	CHECK(SubstepsForStep(4, 30.0f) == 4 * MAX_SIXTIETHS_PER_STEP);
}

TEST_CASE("a rigid chain swings down and keeps its length", "[deform]") {
	ParticleSystem chain = Chain(6);
	Settings settings;
	settings.Solver = EachSolver();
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
	Settings settings;
	settings.Solver = EachSolver();
	chain.Step(1.0f / 60.0f, settings, {});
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
		settings.Solver = EachSolver();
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
	settings.Solver = EachSolver();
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
	settings.Solver = EachSolver();
	settings.TearStretch = 1.5f;
	settings.Gravity = Vector3();
	CHECK(chain.Step(1.0f / 60.0f, settings, {}) == 1);
	CHECK(chain.Links[0].Torn);
}

TEST_CASE("a dropped particle stays where it was and nothing meets it", "[deform]") {
	// cloth-pieces.md PS7: a 3 x 3 sheet at rest with no gravity, and one
	// more particle 0.1 in front of its middle, linked to a corner and
	// touched by a pushable ball. Dropped, it tears its link, freezes, and
	// pushes neither the sheet (self contact, particle or face) nor the ball.
	// Only pinned, it pushes them: what the drop must stop.
	const SolverKind solver = EachSolver();
	auto run = [&](bool drop) {
		ParticleSystem system;
		LatticeShape shape;
		shape.Columns = shape.Rows = 3;
		shape.Width = shape.Height = 2.0f;
		BuildLattice(system, shape);
		const uint32_t speck = system.AddParticle(Vector3(0, 0, 0.1f), 1.0f);
		// Built far away, so self contact does not take it for a neighbour.
		system.RestPositions[speck] = Vector3(0, 0, 100);
		system.Connect(0, speck, 0.0f, LinkKind::Stretch);
		system.FindPieces();
		detail::StepEnergy energy;
		energy.Fresh = false;
		system.Energy = &energy;
		const std::vector<Vector3> sheet(system.Positions.begin(), system.Positions.begin() + 9);
		if (drop) {
			CHECK(system.Drop(std::span(&speck, 1)) == 1);
			CHECK(energy.Fresh);
			CHECK(system.Pieces[speck] == NO_PIECE);
			CHECK(system.PieceCount == 1);
			// Dropping it again changes nothing.
			CHECK(system.Drop(std::span(&speck, 1)) == 0);
		} else {
			system.InverseMasses[speck] = 0.0f;
			system.Links.back().Torn = true;
		}
		CHECK(system.Links.back().Torn);
		system.Energy = nullptr;
		Collider ball;
		ball.Shape = ColliderShape::Sphere;
		ball.Frame = CFrame(Vector3(0, 0, 0.3f));
		ball.Size = Vector3(0.15f, 0, 0);
		ball.Mass = 1.0f;
		Settings settings;
		settings.Solver = solver;
		settings.Gravity = Vector3();
		settings.Thickness = 0.1f;
		settings.SelfCollision = true;
		system.Step(1.0f / 60.0f, settings, std::span(&ball, 1));
		const bool sheetStill = std::equal(
			sheet.begin(), sheet.end(), system.Positions.begin(), [](const Vector3 &a, const Vector3 &b) {
				return Length(a - b) < 1e-6f;
			}
		);
		const bool speckStill = system.Positions[speck] == Vector3(0, 0, 0.1f) &&
								system.Previous[speck] == system.Positions[speck];
		const bool ballStill =
			system.ColliderImpulses[0] == Vector3() && system.ColliderShoves[0] == Vector3();
		return std::array{sheetStill, speckStill, ballStill};
	};
	CHECK(run(true) == std::array{true, true, true});
	const std::array pinned = run(false);
	CHECK_FALSE((pinned[0] && pinned[2]));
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
	float SlideOnSlope(float degrees, float mu, int steps, SolverKind solver) {
		Collider slope;
		slope.Shape = ColliderShape::Plane;
		slope.Frame = CFrame::FromAxisAngle(Vector3(0, 0, 1), degrees * 3.14159265f / 180.0f);
		ParticleSystem system;
		const Vector3 start = slope.Frame.PointToWorldSpace(Vector3(0, 0.05f, 0));
		system.AddParticle(start, 1.0f);
		Settings settings;
		settings.Solver = solver;
		settings.Thickness = 0.05f;
		settings.Friction = mu;
		for (int i = 0; i < steps; ++i)
			system.Step(1.0f / 60.0f, settings, std::span(&slope, 1));
		return Length(system.Positions[0] - start);
	}
}

TEST_CASE("friction holds a particle on a gentle slope and lets it slide on a steep one", "[deform]") {
	// tan 20 degrees is 0.36, under the friction of 0.5; tan 40 degrees is 0.84.
	const SolverKind solver = EachSolver();
	CHECK(SlideOnSlope(20.0f, 0.5f, 75, solver) < 0.01f);
	CHECK(SlideOnSlope(40.0f, 0.5f, 75, solver) > 1.0f);
	CHECK(SlideOnSlope(20.0f, 0.0f, 75, solver) > 1.0f);
}

TEST_CASE("a particle on a moving box rides along with it", "[deform]") {
	Collider box;
	box.Shape = ColliderShape::Box;
	box.Size = Vector3(5, 0.5f, 5);
	ParticleSystem system;
	system.AddParticle(Vector3(0, 0.55f, 0), 1.0f);
	Settings settings;
	settings.Solver = EachSolver();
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
	settings.Solver = EachSolver();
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
	// VBD's contact is a constraint its iterations converge on, so it may
	// still be a little inside the thickness, never inside the ball.
	CHECK(nearest >= 0.85f - (settings.Solver == SolverKind::VBD ? 0.01f : 1e-3f));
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
	settings.Solver = EachSolver();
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
	settings.Solver = EachSolver();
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

namespace {
	// A ball thrown at a free sheet, with no gravity, carried through the
	// substeps and moved by what the cloth tells it as the scene does: what
	// the ball loses the sheet gains, so the two carry the momentum the ball
	// came with, 50, within 1%.
	void ThrowAtFreeSheet(SolverKind solver) {
		ParticleSystem free;
		const int across = 17;
		for (int r = 0; r < across; ++r)
			for (int c = 0; c < across; ++c)
				free.AddParticle(Vector3(float(c - 8) * 0.25f, 0, float(r - 8) * 0.25f), 100.0f);
		for (int r = 0; r < across; ++r)
			for (int c = 0; c < across; ++c) {
				const uint32_t p = uint32_t(r * across + c);
				if (c + 1 < across) free.Connect(p, p + 1, 1e-3f, LinkKind::Stretch);
				if (r + 1 < across) free.Connect(p, p + uint32_t(across), 1e-3f, LinkKind::Stretch);
			}
		Settings still;
		still.Solver = solver;
		still.Gravity = Vector3();
		still.Damping = 1.0f;
		still.Substeps = 8;
		const float dt = 1.0f / 60.0f, h = dt / float(still.Substeps);
		Collider thrown;
		thrown.Size = Vector3(0.8f, 0, 0);
		thrown.Frame = CFrame(Vector3(0, 1.0f, 0));
		thrown.Mass = 5.0f;
		thrown.Carried = true;
		Vector3 v(0, -10.0f, 0);
		for (int i = 0; i < 30; ++i) {
			thrown.From = thrown.Frame;
			thrown.Frame = CFrame(thrown.Frame.Position + v * dt);
			free.Step(dt, still, std::span(&thrown, 1));
			v = v + free.ColliderImpulses[0] / thrown.Mass;
			thrown.Frame = CFrame(thrown.Frame.Position + free.ColliderShoves[0]);
		}
		Vector3 carried = v * thrown.Mass;
		for (size_t p = 0; p < free.Positions.size(); ++p)
			carried = carried + (free.Positions[p] - free.Previous[p]) * (1.0f / (h * 100.0f));
		UNSCOPED_INFO("solver " << int(still.Solver) << " ball " << v.Y << " momentum " << carried.Y);
		CHECK(v.Y > -10.0f);
		CHECK(carried.Y == Approx(-50.0f).epsilon(0.01));
	}
}

TEST_CASE("a ball thrown at a free sheet gives it what it loses", "[deform]") {
	ThrowAtFreeSheet(SolverKind::XPBD);
}

TEST_CASE("a ball thrown at a free sheet under VBD gives it what it loses", "[deform]") {
	ThrowAtFreeSheet(SolverKind::VBD);
}

// U13's probe (docs/system-plans/cloth-remake.md): the free sheet above with
// the energy meter set, the ball's energy added as the scene moves it. For
// each solver, over the 30 steps, the largest remainder of a step and their
// sum as shares of the ball's entry energy, and where the energy is at the
// end. Hidden: it prints readings and judges nothing.
TEST_CASE("energy probe: a ball thrown at a free sheet", "[.][energy-probe]") {
	for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD}) {
		ParticleSystem free;
		const int across = 17;
		for (int r = 0; r < across; ++r)
			for (int c = 0; c < across; ++c)
				free.AddParticle(Vector3(float(c - 8) * 0.25f, 0, float(r - 8) * 0.25f), 100.0f);
		for (int r = 0; r < across; ++r)
			for (int c = 0; c < across; ++c) {
				const uint32_t p = uint32_t(r * across + c);
				if (c + 1 < across) free.Connect(p, p + 1, 1e-3f, LinkKind::Stretch);
				if (r + 1 < across) free.Connect(p, p + uint32_t(across), 1e-3f, LinkKind::Stretch);
			}
		Settings still;
		still.Solver = solver;
		still.Gravity = Vector3();
		still.Damping = 1.0f;
		still.Substeps = 8;
		const float dt = 1.0f / 60.0f;
		Collider thrown;
		thrown.Size = Vector3(0.8f, 0, 0);
		thrown.Frame = CFrame(Vector3(0, 1.0f, 0));
		thrown.Mass = 5.0f;
		detail::StepEnergy energy;
		free.Energy = &energy;
		Vector3 v(0, -10.0f, 0);
		auto kinetic = [&](const Vector3 &speed) {
			return 0.5 * double(thrown.Mass) * double(speed.MagnitudeSquared());
		};
		const double entry = kinetic(v);
		double most = -INFINITY, sum = 0.0;
		int contacts = 0;
		for (int i = 0; i < 30; ++i) {
			thrown.From = thrown.Frame;
			thrown.Frame = CFrame(thrown.Frame.Position + v * dt);
			free.Step(dt, still, std::span(&thrown, 1));
			const Vector3 after = v + free.ColliderImpulses[0] / thrown.Mass;
			const double remainder = energy.Remainder() + kinetic(after) - kinetic(v);
			if (!(after == v) || !(free.ColliderShoves[0] == Vector3())) {
				++contacts;
				most = std::max(most, remainder / entry);
			}
			sum += remainder / entry;
			v = after;
			thrown.Frame = CFrame(thrown.Frame.Position + free.ColliderShoves[0]);
		}
		WARN(
			"free sheet solver " << int(solver) << ": entry " << entry << "; " << contacts
								 << " contact steps, the most made " << most << ", summed " << sum
								 << "; at the end ball " << kinetic(v) / entry << ", sheet kinetic "
								 << energy.End.Kinetic / entry << ", stored "
								 << energy.End.ElasticTotal() / entry << ", momentum "
								 << energy.End.Momentum[1] + double(v.Y * thrown.Mass)
								 << (energy.Inputs.Any() ? " (uncounted inputs)" : "")
		);
	}
}

TEST_CASE("a collider with mass is told the momentum the cloth gave it", "[deform]") {
	// A ball lying in a sheet held at its rim, moved as the scene moves it:
	// once it has settled the sheet holds its weight, giving it each step
	// the momentum gravity took, and no more.
	const float dt = 1.0f / 60.0f;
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
	ball.Frame = CFrame(Vector3(0, 0.86f, 0));
	ball.Mass = 0.5f;
	Settings settings;
	settings.Solver = EachSolver();
	settings.Substeps = 8;
	settings.Damping = 0.1f;
	// Carried through the substeps too, told what the scene gives it
	// between steps as `ClothSystem` tells it.
	ball.Carried = GENERATE(false, true);
	ball.Gained = settings.Gravity * dt;
	Vector3 v, held;
	for (int i = 0; i < 180; ++i) {
		v = v + settings.Gravity * dt;
		ball.From = ball.Frame;
		ball.Frame = CFrame(ball.Frame.Position + v * dt);
		system.Step(dt, settings, std::span(&ball, 1));
		REQUIRE(system.ColliderImpulses.size() == 1);
		v = v + system.ColliderImpulses[0] / ball.Mass;
		ball.Frame = CFrame(ball.Frame.Position + system.ColliderShoves[0]);
		if (i >= 150) held = held + system.ColliderImpulses[0];
	}
	const float weight = -settings.Gravity.Y * ball.Mass * dt * 30.0f;
	UNSCOPED_INFO(
		"solver " << int(settings.Solver) << (ball.Carried ? " carried" : "") << " held " << held.Y << " of "
				  << weight << " speed " << Length(v)
	);
	CHECK(held.Y == Approx(weight).epsilon(0.03));
	// It stays where it lies, still rocking a little on the sheet (0.07
	// studs/s under XPBD, 0.21 carried and under VBD).
	CHECK(Length(v) < 0.3f);
	// A collider without mass is told nothing.
	ball.Mass = 0.0f;
	system.Step(1.0f / 60.0f, settings, std::span(&ball, 1));
	CHECK(system.ColliderImpulses[0].MagnitudeSquared() == 0.0f);
}

TEST_CASE("cloth pressed between a cup and a table holds the cup and no more", "[deform]") {
	// A sheet lying on a fixed slab, a 0.5 kg ball dropped on it and moved by
	// what the cloth gives it, as the scene does. The solver meets the ball on
	// every pass while the slab undoes it; the ball comes to rest on the cloth,
	// neither thrown off nor sinking through.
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
	ball.Frame = CFrame(Vector3(0, 0.6f, 0));
	ball.Mass = 0.5f;
	Settings settings;
	settings.Solver = EachSolver();
	settings.Substeps = 10;
	settings.Iterations = settings.Solver == SolverKind::VBD ? 2 : 3;
	settings.Thickness = 0.05f;
	settings.Friction = 0.8f;
	const float dt = 1.0f / 60.0f, g = 196.2f;
	Vector3 v;
	float highest = 0.0f;
	for (int i = 0; i < 120; ++i) {
		v = v + Vector3(0, -g * dt, 0);
		ball.From = ball.Frame;
		ball.Frame = CFrame(ball.Frame.Position + v * dt);
		const std::array colliders{slab, ball};
		system.Step(dt, settings, colliders);
		v = v + system.ColliderImpulses[1] / ball.Mass;
		// The scene moves the ball where the solver left it.
		ball.Frame = CFrame(ball.Frame.Position + system.ColliderShoves[1]);
		if (i > 30) highest = std::max(highest, ball.Frame.Position.Y);
	}
	// Resting on the cloth: sheet top 0.05 + thickness + radius.
	CHECK(highest < 0.6f);
	CHECK(ball.Frame.Position.Y > 0.4f);
	CHECK(std::abs(v.Y) < 2.0f);
	CHECK(system.ColliderImpulses[0].MagnitudeSquared() == 0.0f);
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
	settings.Solver = EachSolver();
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

TEST_CASE("bricks fired into a trampoline are caught and thrown back", "[deform]") {
	// Light bricks, smaller than a cell, fired down at a taut sheet held at
	// its rim and moved by what the cloth gives them. However fast, and
	// wherever one meets the cells, it stays on the side it came from and the
	// sheet throws it back up. All six fall at once, each on a stretch of the
	// sheet of its own.
	ParticleSystem system;
	const int side = 30;
	const float span = 10.0f, gap = span / float(side - 1);
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c) {
			const bool rim = r == 0 || c == 0 || r == side - 1 || c == side - 1;
			system.AddParticle(
				Vector3(float(c) * gap - span / 2, 0, float(r) * gap - span / 2),
				rim ? 0.0f : float(side * side)
			);
		}
	for (int r = 0; r < side; ++r)
		for (int c = 0; c < side; ++c) {
			const uint32_t p = uint32_t(r * side + c);
			if (c + 1 < side) system.Connect(p, p + 1, 1e-4f, LinkKind::Stretch);
			if (r + 1 < side) system.Connect(p, p + uint32_t(side), 1e-4f, LinkKind::Stretch);
		}
	for (int r = 0; r + 1 < side; ++r)
		for (int c = 0; c + 1 < side; ++c) {
			const uint32_t a = uint32_t(r * side + c);
			system.Faces.push_back({a, a + 1, a + uint32_t(side) + 1});
			system.Faces.push_back({a, a + uint32_t(side) + 1, a + uint32_t(side)});
		}
	struct Shot {
		float Speed;
		Vector3 Velocity;
		bool Thrown = false;
	};
	std::vector<Shot> shots;
	std::vector<Collider> bricks;
	// Whole cells apart, so every speed meets the cells in the same two ways.
	for (int column = 0; column < 3; ++column)
		for (int row = 0; row < 2; ++row) {
			const float speed = 30.0f * float(1 << column);
			const Vector3 over = row == 0 ? Vector3(0.1f, 1, 0.13f) : Vector3(0.35f, 1, 0.27f);
			Collider brick;
			brick.Shape = ColliderShape::Box;
			brick.Size = Vector3(0.3f, 0.15f, 0.2f);
			brick.Frame =
				CFrame(over + Vector3(float(column - 1) * 8 * gap, 0, (row == 0 ? -5.0f : 4.0f) * gap));
			brick.Mass = 0.05f;
			bricks.push_back(brick);
			shots.push_back({speed, Vector3(0, -speed, 0)});
		}
	Settings settings;
	settings.Solver = EachSolver();
	settings.Substeps = 12;
	// At 2 the links beside a 120 studs/s brick stretch to near three times
	// their rest under XPBD, opening cells wider than the brick; VBD holds
	// them within a sixth at 2.
	settings.Iterations = settings.Solver == SolverKind::VBD ? 2 : 3;
	settings.Thickness = 0.08f;
	settings.EdgeCollision = true;
	const float dt = 1.0f / 60.0f;
	for (int i = 0; i < 90; ++i) {
		for (size_t k = 0; k < bricks.size(); ++k) {
			Vector3 &v = shots[k].Velocity;
			v = v + Vector3(0, -196.2f * dt, 0);
			bricks[k].From = bricks[k].Frame;
			bricks[k].Frame = CFrame(bricks[k].Frame.Position + v * dt);
		}
		system.Step(dt, settings, bricks);
		for (size_t k = 0; k < bricks.size(); ++k) {
			Vector3 &v = shots[k].Velocity;
			v = v + system.ColliderImpulses[k] / bricks[k].Mass;
			bricks[k].Frame = CFrame(bricks[k].Frame.Position + system.ColliderShoves[k]);
			if (v.Y > 1.0f) shots[k].Thrown = true;
			// Through the sheet, it would spring back above the brick. Thrown off
			// at a slant it may land past the frame.
			const Vector3 &at = bricks[k].Frame.Position;
			float lowest = 1e9f;
			for (const Vector3 &p : system.Positions)
				if (std::abs(p.X - at.X) < 1.0f && std::abs(p.Z - at.Z) < 1.0f)
					lowest = std::min(lowest, p.Y);
			INFO(
				"solver " << int(settings.Solver) << " speed " << shots[k].Speed << " brick " << k << " step "
						  << i
			);
			if (std::abs(at.X) < span / 2 && std::abs(at.Z) < span / 2) REQUIRE(lowest < at.Y);
		}
	}
	for (const Shot &shot : shots) {
		INFO("speed " << shot.Speed);
		CHECK(shot.Thrown);
	}
}

namespace {
	// A level sheet of `side` by `side` particles held at its rim.
	ParticleSystem RimmedSheet(int side, float gap) {
		ParticleSystem system;
		for (int r = 0; r < side; ++r)
			for (int c = 0; c < side; ++c) {
				const bool rim = r == 0 || c == 0 || r == side - 1 || c == side - 1;
				system.AddParticle(
					Vector3(float(c - side / 2) * gap, 0, float(r - side / 2) * gap), rim ? 0.0f : 900.0f
				);
			}
		for (int r = 0; r < side; ++r)
			for (int c = 0; c < side; ++c) {
				const uint32_t p = uint32_t(r * side + c);
				if (c + 1 < side) system.Connect(p, p + 1, 1e-4f, LinkKind::Stretch);
				if (r + 1 < side) system.Connect(p, p + uint32_t(side), 1e-4f, LinkKind::Stretch);
			}
		for (int r = 0; r + 1 < side; ++r)
			for (int c = 0; c + 1 < side; ++c) {
				const uint32_t a = uint32_t(r * side + c);
				system.Faces.push_back({a, a + 1, a + uint32_t(side) + 1});
				system.Faces.push_back({a, a + uint32_t(side) + 1, a + uint32_t(side)});
			}
		return system;
	}

	// A trampoline's settings under each solver, and a brick that fits it.
	Settings TrampolineSettings() {
		Settings settings;
		settings.Solver = EachSolver();
		settings.Gravity = Vector3(0, -9.81f, 0);
		settings.Substeps = 12;
		settings.Iterations = 3;
		settings.Thickness = 0.08f;
		settings.EdgeCollision = true;
		return settings;
	}

	Collider TrampolineBrick(const Vector3 &at) {
		Collider brick;
		brick.Shape = ColliderShape::Box;
		brick.Size = Vector3(0.3f, 0.15f, 0.2f);
		brick.Frame = CFrame(at);
		brick.Mass = 1.0f;
		brick.Turns = true;
		return brick;
	}
}

TEST_CASE("a brick set a little into a taut sheet is cleared of it, not thrown", "[deform]") {
	// With no speed and no gravity, a brick a millimetre and a half, or four
	// centimetres, inside the thickness of a sheet at its stretch limit. The
	// sheet gives a little and the limit clears the rest in one substep;
	// carried on over the rest of the step as speed, that would move the brick
	// further than it was ever in. The brick is told no speed for it: what
	// clears an overlap is a place, not a push (four centimetres in, it was
	// thrown at 0.95 studs/s under XPBD and 1.31 under VBD).
	const float overlap = GENERATE(0.0015f, 0.04f);
	ParticleSystem system = RimmedSheet(13, 0.35f);
	Settings settings = TrampolineSettings();
	settings.Gravity = Vector3();
	settings.StretchLimit = 1e-6f;
	const Collider brick = TrampolineBrick(Vector3(0.05f, 0.15f + settings.Thickness - overlap, 0.03f));
	system.Step(1.0f / 60.0f, settings, std::span(&brick, 1));
	INFO("solver " << int(settings.Solver) << " overlap " << overlap);
	CHECK(system.ColliderShoves[0].Y > 0.0f);
	CHECK(system.ColliderShoves[0].Y < overlap);
	// VBD's soft contacts leave the brick a little inside after the first
	// substep, and the solve after that is speed (0.10 studs/s, 0.015 spin).
	const bool vbd = settings.Solver == SolverKind::VBD;
	CHECK(Length(system.ColliderImpulses[0]) / brick.Mass < (vbd ? 0.15f : 0.01f));
	CHECK(Length(system.ColliderSpins[0]) < (vbd ? 0.03f : 0.01f));
}

TEST_CASE("a brick on a taut sheet rides it drawn sideways", "[deform]") {
	// The sheet's own motion takes the brick with it, whatever is left out of
	// the rubbing to keep one at rest from being walked along.
	const int side = 13;
	const float gap = 0.35f, dt = 1.0f / 60.0f;
	ParticleSystem system = RimmedSheet(side, gap);
	Settings settings = TrampolineSettings();
	settings.StretchLimit = 0.02f;
	Collider brick = TrampolineBrick(Vector3(0.05f, 0.24f, 0.03f));
	Vector3 v, w;
	auto step = [&] {
		v = v + settings.Gravity * dt;
		brick.From = brick.Frame;
		const Vector3 half = w * (dt * 0.5f);
		const glm::quat turn = glm::normalize(glm::quat(1.0f, half.X, half.Y, half.Z));
		brick.Frame = CFrame(brick.Frame.Position + v * dt, glm::normalize(turn * brick.Frame.Rotation()));
		system.Step(dt, settings, std::span(&brick, 1));
		v = v + system.ColliderImpulses[0] / brick.Mass;
		// A solid box's inertia about each of its own axes.
		const Vector3 spin = brick.Frame.VectorToObjectSpace(system.ColliderSpins[0]), &h = brick.Size;
		const float third = brick.Mass / 3.0f;
		w = w + brick.Frame.VectorToWorldSpace(Vector3(
					spin.X / (third * (h.Y * h.Y + h.Z * h.Z)),
					spin.Y / (third * (h.X * h.X + h.Z * h.Z)),
					spin.Z / (third * (h.X * h.X + h.Y * h.Y))
				));
		brick.Frame = CFrame(
			brick.Frame.Position + system.ColliderShoves[0],
			glm::normalize(system.ColliderTurns[0] * brick.Frame.Rotation())
		);
	};
	for (int i = 0; i < 480; ++i)
		step();
	const float settled = brick.Frame.Position.X;
	INFO("solver " << int(settings.Solver));
	float drawn = 0.0f;
	for (int i = 0; i < 300; ++i) {
		drawn += std::min(2.0f, float(i) * dt * 2.0f) * dt;
		for (int r = 0; r < side; ++r)
			for (int c = 0; c < side; ++c) {
				const size_t p = size_t(r * side + c);
				if (system.InverseMasses[p] > 0.0f) continue;
				system.Positions[p] = system.Previous[p] =
					Vector3(float(c - side / 2) * gap + drawn, 0, float(r - side / 2) * gap);
			}
		step();
	}
	CHECK(std::abs(brick.Frame.Position.X - settled - drawn) < 3.0f);
	CHECK(brick.Frame.Position.Y > -0.5f);
}

TEST_CASE("links searched together against a box answer as each does alone, to the bit", "[deform]") {
	// The plain search, one link at a time.
	auto alone = [](const Vector3 &half, const Vector3 &a, const Vector3 &b) {
		auto distance = [&](const Vector3 &p) {
			const Vector3 q(std::abs(p.X) - half.X, std::abs(p.Y) - half.Y, std::abs(p.Z) - half.Z);
			const Vector3 outside(std::max(q.X, 0.0f), std::max(q.Y, 0.0f), std::max(q.Z, 0.0f));
			return Length(outside) + std::min(std::max({q.X, q.Y, q.Z}), 0.0f);
		};
		auto at = [&](float t) { return a + (b - a) * t; };
		float low = 0.0f, high = 1.0f;
		for (int k = 0; k < 24; ++k) {
			const float near = low + (high - low) / 3.0f, far = high - (high - low) / 3.0f;
			if (distance(at(near)) <= distance(at(far)))
				high = far;
			else
				low = near;
		}
		const float t = (low + high) * 0.5f;
		return std::pair(t, distance(at(t)));
	};
	std::mt19937 random(7);
	auto between = [&](float low, float high) {
		return low + (high - low) * float(random() % 100001) / 100000.0f;
	};
	constexpr float REACH = 0.05f;
	size_t wrong = 0, reached = 0, level = 0, skippedWrongly = 0;
	for (int batch = 0; batch < 4000; ++batch) {
		// A table, a brick and a thin board, with links through, past, round
		// the edge of and lying along the top of each, right at the reach.
		const Vector3 half = batch % 3 == 0	  ? Vector3(4, 2, 2.5f)
							 : batch % 3 == 1 ? Vector3(0.3f, 0.15f, 0.2f)
											  : Vector3(1, 0.02f, 0.5f);
		detail::LinkSearch search;
		std::vector<std::pair<Vector3, Vector3>> links;
		for (int lane = 0; lane <= batch % int(detail::LinkSearch::LANES); ++lane) {
			Vector3 a(
				between(-1.3f, 1.3f) * half.X, between(-1.5f, 1.5f) * half.Y, between(-1.3f, 1.3f) * half.Z
			);
			Vector3 b = a + Vector3(between(-0.4f, 0.4f), between(-0.4f, 0.4f), between(-0.4f, 0.4f));
			if (random() % 3 == 0) a.Y = b.Y = half.Y + REACH;
			links.push_back({a, b});
			search.Add(a, b);
		}
		search.Run(half);
		for (size_t lane = 0; lane < links.size(); ++lane) {
			const auto &[a, b] = links[lane];
			const auto [t, distance] = alone(half, a, b);
			if (search.At[lane] != t || search.Distance[lane] != distance) ++wrong;
			if (distance < REACH) ++reached;
			if (detail::LevelBeyond(half, REACH, a, b)) {
				++level;
				if (distance < REACH) ++skippedWrongly;
			}
		}
	}
	CHECK(wrong == 0);
	CHECK(skippedWrongly == 0);
	// The links covered both sides of the reach and the level ones at it.
	CHECK(reached > 1000);
	CHECK(level > 1000);
}

TEST_CASE("links and faces a shape's codes pass over are clear of it wherever the codes hold", "[deform]") {
	std::mt19937 random(5);
	auto between = [&](float low, float high) {
		return low + (high - low) * float(random() % 100001) / 100000.0f;
	};
	auto anywhere = [&](float most) {
		return Vector3(between(-most, most), between(-most, most), between(-most, most));
	};
	using Past = detail::ShapeCodes::Past;
	constexpr float SKIN = 0.2f;
	constexpr size_t COUNT = 61;
	detail::ShapeCodes codes;
	size_t passed = 0, touched = 0, held = 0, crossed = 0;
	for (int round = 0; round < 300; ++round) {
		Collider box;
		box.Shape = ColliderShape::Box;
		box.Size = Vector3(between(0.2f, 2.0f), between(0.2f, 2.0f), between(0.2f, 2.0f));
		box.Mass = round % 2 == 0 ? 1.0f : 0.0f;
		const CFrame placed =
			CFrame(anywhere(40.0f)) * CFrame::FromAxisAngle(Vector3(0, 1, 0), between(0, 3));
		const detail::FrameMath end(placed), start(placed * CFrame(anywhere(0.3f)));
		const Vector3 still;
		std::vector<Vector3> now(COUNT), before(COUNT);
		std::vector<uint32_t> list(COUNT);
		for (uint32_t i = 0; i < COUNT; ++i) {
			list[i] = COUNT - 1 - i;
			now[i] = placed.Position + anywhere(4.0f);
			// One in flight, the rest hardly moving.
			before[i] = now[i] + anywhere(i == 7 ? 9.0f : 0.05f);
		}
		const detail::ShapePlace place{end, still, start, still};
		const Vector3 half = detail::HalfBox(box);
		const Past past = std::array{Past::Now, Past::Throughout, Past::Crossing}[round % 3];
		codes.Around(box, place, list, now, before, half, SKIN, past);
		const Vector3 shove = anywhere(0.07f);
		const bool holds = codes.Hold(end, shove);
		held += holds;
		auto within = [&](const Vector3 &p, const detail::FrameMath &frame, const Vector3 &by, float room) {
			const Vector3 q = frame.PointToObjectSpace(p - by);
			return std::abs(q.X) < half.X + room && std::abs(q.Y) < half.Y + room &&
				   std::abs(q.Z) < half.Z + room;
		};
		for (uint32_t a = 0; a + 1 < COUNT; ++a) {
			if ((codes[a] & codes[a + 1]) == 0) continue;
			++passed;
			float room = SKIN;
			if (past == Past::Crossing) {
				for (const uint32_t i : {a, a + 1})
					room = std::max(
						room,
						detail::FaceCrossing(
							detail::ParticleLength(
								end.PointToObjectSpace(now[i]) - start.PointToObjectSpace(before[i])
							)
						)
					);
				crossed += room > SKIN;
			}
			for (int step = 0; step <= 20; ++step) {
				const float t = float(step) / 20.0f;
				touched += within(now[a] + (now[a + 1] - now[a]) * t, end, holds ? shove : still, room);
				if (past == Past::Throughout)
					touched += within(before[a] + (before[a + 1] - before[a]) * t, start, still, room);
			}
		}
	}
	CHECK(touched == 0);
	// The rounds passed over plenty, some held through a push, and some of
	// the faces could have crossed the box further out than its skin.
	CHECK(passed > 3000);
	CHECK(held > 20);
	CHECK(crossed > 100);
}

TEST_CASE("what lies near a moving shape is always on its list", "[deform]") {
	std::mt19937 random(11);
	auto between = [&](float low, float high) {
		return low + (high - low) * float(random() % 100001) / 100000.0f;
	};
	constexpr int SIDE = 24;
	constexpr float CELL = 0.4f, GROW = 0.15f;
	ParticleSystem sheet;
	for (int z = 0; z < SIDE; ++z)
		for (int x = 0; x < SIDE; ++x)
			sheet.AddParticle(Vector3(x * CELL, 0, z * CELL), 1.0f);
	for (int z = 0; z < SIDE; ++z)
		for (int x = 0; x < SIDE; ++x) {
			const uint32_t i = uint32_t(z * SIDE + x);
			if (x + 1 < SIDE) sheet.Connect(i, i + 1, 0.0f, LinkKind::Stretch);
			if (z + 1 < SIDE) sheet.Connect(i, i + SIDE, 0.0f, LinkKind::Stretch);
			if (x + 1 == SIDE || z + 1 == SIDE) continue;
			sheet.Faces.push_back({i, i + 1, i + SIDE});
			sheet.Faces.push_back({i + 1, i + SIDE + 1, i + SIDE});
		}
	std::vector<Collider> shapes(4);
	shapes[0].Shape = ColliderShape::Box, shapes[0].Size = Vector3(0.6f, 0.2f, 0.3f);
	// Longer than the sheet's cells by far: listed from its own faces.
	shapes[3].Shape = ColliderShape::Box, shapes[3].Size = Vector3(4.0f, 0.2f, 0.1f);
	shapes[1].Shape = ColliderShape::Sphere, shapes[1].Size = Vector3(0.4f, 0, 0);
	shapes[2].Shape = ColliderShape::Capsule, shapes[2].Size = Vector3(0.2f, 0.5f, 0);
	std::vector<Vector3> places(shapes.size()), turns(shapes.size());
	for (Vector3 &place : places)
		place = Vector3(between(1, 8), 0, between(1, 8));

	detail::NearLists lists;
	lists.Reset(sheet, shapes.size(), true, false);
	std::vector<Vector3> before = sheet.Positions;
	size_t missed = 0, met = 0, listed = 0, asked = 0;
	for (int step = 0; step < 300; ++step) {
		// Everything drifts a little, and now and then one shape jumps.
		before = sheet.Positions;
		for (Vector3 &p : sheet.Positions)
			p = p + Vector3(between(-1, 1), between(-1, 1), between(-1, 1)) * 0.004f;
		// One torn scrap is flung about.
		sheet.Positions[300] =
			sheet.Positions[300] + Vector3(between(-1, 1), between(-1, 1), between(-1, 1)) * 2.0f;
		lists.Follow(sheet.Positions, before);
		for (uint32_t c = 0; c < shapes.size(); ++c) {
			const CFrame was = CFrame(places[c]) * CFrame::Angles(turns[c].X, turns[c].Y, turns[c].Z);
			places[c] = places[c] + Vector3(between(-1, 1), between(-1, 1), between(-1, 1)) * 0.01f;
			turns[c] = turns[c] + Vector3(between(-1, 1), between(-1, 1), between(-1, 1)) * 0.01f;
			if (random() % 60 == 0) places[c] = Vector3(between(1, 8), 0, between(1, 8));
			const CFrame now = CFrame(places[c]) * CFrame::Angles(turns[c].X, turns[c].Y, turns[c].Z);
			const detail::FrameMath start(was), end(now);
			const detail::Near &near = lists.Of(c, shapes[c], {end, {}, start, {}}, GROW, {});
			++asked;
			listed += near.Faces.size();
			auto touches = [&](const Vector3 &p) {
				Vector3 surface, normal;
				float depth = 0.0f;
				detail::ClosestLocal(
					shapes[c].Shape, shapes[c].Size, end.PointToObjectSpace(p), surface, normal, depth
				);
				return depth > -GROW;
			};
			auto check = [&](const std::vector<uint32_t> &list, uint32_t index, bool touched) {
				if (!touched) return;
				++met;
				missed += std::binary_search(list.begin(), list.end(), index) ? 0 : 1;
			};
			const std::vector<Vector3> &p = sheet.Positions;
			// Nothing further off than this can touch: the shape's own reach,
			// and a face's far corner lies under two cells from its first unless
			// the scrap is one.
			const float round = c == 3 ? 4.1f : 0.7f;
			auto clear = [&](uint32_t i) {
				if (i == 300 || i + 1 == 300 || i + SIDE == 300 || i + SIDE - 1 == 300) return false;
				const float most = round + GROW + 2.0f * CELL;
				return (p[i] - places[c]).MagnitudeSquared() > most * most;
			};
			for (uint32_t i = 0; i < p.size(); ++i)
				check(near.Particles, i, !clear(i) && touches(p[i]));
			for (uint32_t l = 0; l < sheet.Links.size(); ++l) {
				if (clear(sheet.Links[l].A)) continue;
				bool any = false;
				for (int k = 0; k <= 4; ++k)
					any = any ||
						  touches(p[sheet.Links[l].A] * (1.0f - k / 4.0f) + p[sheet.Links[l].B] * (k / 4.0f));
				check(near.Links, l, any);
			}
			for (uint32_t f = 0; f < sheet.Faces.size(); ++f) {
				const auto &[a, b, d] = sheet.Faces[f];
				if (clear(a)) continue;
				bool any = false;
				for (int u = 0; u <= 3; ++u)
					for (int v = 0; u + v <= 3; ++v)
						any = any ||
							  touches((p[a] * float(u) + p[b] * float(v) + p[d] * float(3 - u - v)) / 3.0f);
				check(near.Faces, f, any);
			}
		}
	}
	CHECK(missed == 0);
	CHECK(met > 10000);
	// Lists are short, and kept while little has moved.
	CHECK(listed < asked * sheet.Faces.size() / 4);
	CHECK(lists.Builds < asked / 2);
}

TEST_CASE("links solved four at a time answer as one after another, to the bit", "[deform]") {
	std::mt19937 random(5);
	auto between = [&](float low, float high) {
		return low + (high - low) * float(random() % 100001) / 100000.0f;
	};
	constexpr uint32_t COUNT = 200;
	std::vector<Vector3> start(COUNT);
	std::vector<float> weights(COUNT);
	for (uint32_t i = 0; i < COUNT; ++i) {
		start[i] = Vector3(between(-2, 2), between(-2, 2), between(-2, 2));
		weights[i] = random() % 8 == 0 ? 0.0f : between(0.5f, 4.0f);
	}
	start[7] = start[8];
	std::vector<Link> links;
	for (int l = 0; l < 900; ++l) {
		const uint32_t a = random() % COUNT, b = (a + 1 + random() % (COUNT - 1)) % COUNT;
		const LinkKind kind = l % 5 == 0 ? LinkKind::Tether : l % 2 == 0 ? LinkKind::Stretch : LinkKind::Bend;
		links.push_back({a, b, between(0.2f, 3.0f), l % 3 == 0 ? 0.0f : between(0.0f, 1e-3f), kind});
		links.back().Torn = random() % 10 == 0;
	}
	links.push_back({7, 8, 0.5f, 0.0f, LinkKind::Stretch});
	constexpr float H = 0.01f, H2 = H * H, RELAX = 1.85f;
	// Every other link with a dashpot of up to 0.05 s, and the substep begun
	// from places near the start, so damped links have stretching to resist.
	std::vector<float> dampings(links.size());
	for (size_t l = 0; l < links.size(); l += 2)
		dampings[l] = between(0.0f, 0.05f);
	std::vector<Vector3> begun(COUNT);
	for (uint32_t i = 0; i < COUNT; ++i)
		begun[i] = start[i] + Vector3(between(-0.1f, 0.1f), between(-0.1f, 0.1f), between(-0.1f, 0.1f));

	auto batched = [&](bool stretchOnly, std::span<const float> damp, auto &&pass) {
		detail::LinkBatches batches;
		batches.Follow(links, stretchOnly, damp);
		REQUIRE(batches.Ready(weights));
		batches.Begin(H);
		std::vector<detail::Place4> places, previous;
		detail::ToPlaces(start, places);
		detail::ToPlaces(begun, previous);
		pass(batches, places, previous);
		std::vector<Vector3> out(COUNT);
		detail::FromPlaces(places, out);
		return out;
	};
	auto alone = [&](bool stretchOnly, auto &&change) {
		std::vector<Vector3> p = start;
		std::vector<float> lambdas(links.size(), 0.0f);
		for (int pass = 0; pass < 4; ++pass)
			for (size_t l = 0; l < links.size(); ++l) {
				const Link &link = links[l];
				const float wa = weights[link.A], wb = weights[link.B];
				if (link.Torn || wa + wb == 0.0f || (stretchOnly && link.Kind != LinkKind::Stretch)) continue;
				const Vector3 d = p[link.B] - p[link.A];
				const float length = detail::ParticleLength(d);
				if (length < 1e-9f) continue;
				const float by = change(l, d, length, wa + wb, lambdas[l]);
				p[link.A] = p[link.A] - d * by * wa;
				p[link.B] = p[link.B] + d * by * wb;
			}
		return p;
	};
	auto pull = [](detail::LinkBatches &batches,
				   std::vector<detail::Place4> &places,
				   const std::vector<detail::Place4> &previous) {
		for (int pass = 0; pass < 4; ++pass)
			batches.Pull(places, previous);
	};
	// `ParticleSystem::PullLinks` one by one, with `damp`'s dashpots.
	auto pulled = [&](std::span<const float> damp) {
		return alone(false, [&](size_t l, const Vector3 &d, float length, float w, float &lambda) {
			const Link &link = links[l];
			const float alpha = link.Compliance / H2;
			float by = (-(length - link.Rest) - alpha * lambda) / (w + alpha);
			if (!damp.empty() && damp[l] > 0.0f) {
				const float gamma = damp[l] / H;
				const float stretching = (d - (begun[link.B] - begun[link.A])).Dot(d) / length;
				by = (-(length - link.Rest) - alpha * lambda - gamma * stretching) /
					 ((1.0f + gamma) * w + alpha);
			}
			if (link.Kind == LinkKind::Tether) by = std::min(lambda + by, 0.0f) - lambda;
			lambda += by;
			return by / length;
		});
	};

	CHECK(batched(false, {}, pull) == pulled({}));
	CHECK(batched(false, dampings, pull) == pulled(dampings));
	CHECK(pulled(dampings) != pulled({}));
	CHECK(
		batched(
			false,
			{},
			[](detail::LinkBatches &batches,
			   std::vector<detail::Place4> &places,
			   const std::vector<detail::Place4> &) {
				for (int pass = 0; pass < 4; ++pass)
					batches.Tether(places);
			}
		) == alone(false, [&](size_t l, const Vector3 &, float length, float w, float &lambda) {
			const float by = std::min(lambda + (-(length - links[l].Rest)) / w, 0.0f) - lambda;
			lambda += by;
			return by / length;
		})
	);
	CHECK(
		batched(
			true,
			{},
			[&](detail::LinkBatches &batches,
				std::vector<detail::Place4> &places,
				const std::vector<detail::Place4> &) {
				batches.BeginLimit(0.0f);
				for (int pass = 0; pass < 4; ++pass)
					batches.Limit(places, RELAX, 0.0f);
			}
		) == alone(true, [&](size_t l, const Vector3 &, float length, float w, float &pull) {
			const float before = pull;
			pull = std::max(0.0f, before + RELAX * (length - links[l].Rest));
			return (before - pull) / (length * w);
		})
	);
}

TEST_CASE("links of a mesh in colours are every link once, a short chain deep", "[deform]") {
	// A strip of triangles, its edges in corner order as a body builds them:
	// each link then shares a particle with the one before it.
	constexpr uint32_t COLUMNS = 200;
	std::vector<std::pair<uint32_t, uint32_t>> edges;
	for (uint32_t c = 0; c + 1 < COLUMNS; ++c) {
		const uint32_t a = c, b = c + 1, d = COLUMNS + c, e = COLUMNS + c + 1;
		edges.insert(edges.end(), {{a, b}, {a, d}, {b, d}, {d, e}, {b, e}, {a, e}});
	}
	std::sort(edges.begin(), edges.end());
	edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
	std::vector<Link> links;
	for (const auto &[a, b] : edges)
		links.push_back({a, b, 1.0f, 0.0f, LinkKind::Stretch});
	// How many links each must wait for, one after another.
	auto depth = [&](std::span<const uint32_t> order) {
		std::vector<uint32_t> at(2 * COLUMNS, 0);
		uint32_t deepest = 0;
		for (const uint32_t l : order) {
			const uint32_t d = std::max(at[links[l].A], at[links[l].B]) + 1;
			at[links[l].A] = at[links[l].B] = d;
			deepest = std::max(deepest, d);
		}
		return deepest;
	};
	std::vector<uint32_t> given(links.size());
	std::iota(given.begin(), given.end(), 0u);
	const std::vector<uint32_t> order = detail::ColourOrder(links, 2 * COLUMNS);
	std::vector<uint32_t> sorted = order;
	std::sort(sorted.begin(), sorted.end());
	CHECK(sorted == given);
	CHECK(depth(given) > COLUMNS);
	// No particle has more than six links here.
	CHECK(depth(order) <= 11);
}

TEST_CASE("sheets nothing joins are solved at the same time as each would be alone, to the bit", "[deform]") {
	// Each big enough for a worker of its own, and the last too small to be.
	constexpr int SIDES[] = {30, 34, 31, 8};
	auto sheet = [](ParticleSystem &system, int side, float x) {
		const uint32_t first = uint32_t(system.Count());
		for (int r = 0; r < side; ++r)
			for (int c = 0; c < side; ++c)
				system.AddParticle(
					Vector3(x + float(c) * 0.1f, float(-r) * 0.1f, float(c % 3) * 0.01f), r == 0 ? 0.0f : 1.0f
				);
		auto at = [&](int r, int c) { return first + uint32_t(r * side + c); };
		for (int r = 0; r < side; ++r)
			for (int c = 0; c < side; ++c) {
				if (c + 1 < side) system.Connect(at(r, c), at(r, c + 1), 1e-5f, LinkKind::Stretch);
				if (r + 1 < side) system.Connect(at(r, c), at(r + 1, c), 1e-5f, LinkKind::Stretch);
				if (c + 1 < side && r + 1 < side) {
					system.Connect(at(r, c), at(r + 1, c + 1), 1e-4f, LinkKind::Shear);
					system.Connect(at(r, c + 1), at(r + 1, c), 1e-4f, LinkKind::Shear);
				}
				if (r > 0) system.Tethers.push_back({at(0, c), at(r, c), float(r) * 0.1f, 0.0f});
			}
	};
	Settings settings;
	settings.Gravity = Vector3(3, -60, 5);
	settings.Substeps = 6;
	settings.Iterations = 3;
	auto run = [&](ParticleSystem &system) {
		for (int step = 0; step < 20; ++step)
			(void)system.Step(1.0f / 60.0f, settings, {});
	};
	engine::parallel::Jobs::Start(3);
	ParticleSystem together;
	std::vector<Vector3> alone;
	float x = 0.0f;
	for (const int side : SIDES) {
		sheet(together, side, x);
		ParticleSystem one;
		sheet(one, side, x);
		run(one);
		alone.insert(alone.end(), one.Positions.begin(), one.Positions.end());
		x += 10.0f;
	}
	run(together);
	engine::parallel::Jobs::Stop();
	CHECK(together.Positions == alone);
}

TEST_CASE("the self grid gives every later particle in reach once, where the pass has left it", "[deform]") {
	std::mt19937 random(3);
	auto between = [&](float low, float high) {
		return low + (high - low) * float(random() % 100001) / 100000.0f;
	};
	constexpr float CELL = 0.5f;
	ParticleSystem system;
	// A dense block across the origin, and a few strays far out.
	for (int i = 0; i < 700; ++i) {
		const float most = i % 50 == 0 ? 4000.0f : 2.0f;
		system.AddParticle(Vector3(between(-most, most), between(-most, most), between(-most, most)), 1.0f);
	}
	std::vector<Vector3> &p = system.Positions;
	detail::SelfGrid grid;
	grid.Follow(system);
	grid.Sort(p, CELL);
	size_t wrong = 0, met = 0;
	auto reaches = [&](uint32_t i, uint32_t j) { return (p[j] - p[i]).MagnitudeSquared() <= CELL * CELL; };
	for (uint32_t i = 0; i < p.size(); ++i) {
		std::vector<uint32_t> found, wanted;
		grid.Each(i, p, CELL * CELL, [&](uint32_t j) {
			found.push_back(j);
			return false;
		});
		for (uint32_t j = i + 1; j < p.size(); ++j)
			if (reaches(i, j)) wanted.push_back(j);
		std::sort(found.begin(), found.end());
		wrong += found == wanted ? 0 : 1;
		met += wanted.size();
	}
	CHECK(wrong == 0);
	CHECK(met > 1000);
	for (uint32_t i = 0; i < p.size(); ++i)
		grid.Each(i, p, CELL * CELL, [&](uint32_t j) {
			wrong += reaches(i, j) ? 0 : 1;
			p[j] = p[j] + (p[j] - p[i]) * 0.2f;
			grid.Moved(i, p[i]);
			grid.Moved(j, p[j]);
			return true;
		});
	CHECK(wrong == 0);
}

// The free sheet above at 1 to 32 substeps and 1 and 4 iterations
// (cloth-remake.md, the S12 diagnosis): the momentum the ball and sheet carry
// after 30 steps, against the 50 thrown, and their kinetic energy as shares of
// the 250 thrown. Hidden: prints a row a run and judges nothing.
TEST_CASE("fling probe: a ball thrown at a free sheet at each substep count", "[.][fling-probe]") {
	for (const SolverKind solver : {SolverKind::XPBD, SolverKind::VBD})
		for (const int substeps : {1, 2, 4, 8, 16, 32})
			for (const int iterations : {1, 4}) {
				ParticleSystem free;
				const int across = 17;
				for (int r = 0; r < across; ++r)
					for (int c = 0; c < across; ++c)
						free.AddParticle(Vector3(float(c - 8) * 0.25f, 0, float(r - 8) * 0.25f), 100.0f);
				for (int r = 0; r < across; ++r)
					for (int c = 0; c < across; ++c) {
						const uint32_t p = uint32_t(r * across + c);
						if (c + 1 < across) free.Connect(p, p + 1, 1e-3f, LinkKind::Stretch);
						if (r + 1 < across) free.Connect(p, p + uint32_t(across), 1e-3f, LinkKind::Stretch);
					}
				Settings still;
				still.Solver = solver;
				still.Gravity = Vector3();
				still.Damping = 1.0f;
				still.Substeps = substeps;
				still.Iterations = iterations;
				const float dt = 1.0f / 60.0f, h = dt / float(still.Substeps);
				Collider thrown;
				thrown.Size = Vector3(0.8f, 0, 0);
				thrown.Frame = CFrame(Vector3(0, 1.0f, 0));
				thrown.Mass = 5.0f;
				Vector3 v(0, -10.0f, 0);
				for (int i = 0; i < 30; ++i) {
					thrown.From = thrown.Frame;
					thrown.Frame = CFrame(thrown.Frame.Position + v * dt);
					free.Step(dt, still, std::span(&thrown, 1));
					v = v + free.ColliderImpulses[0] / thrown.Mass;
					thrown.Frame = CFrame(thrown.Frame.Position + free.ColliderShoves[0]);
				}
				Vector3 sheet;
				double sheetKinetic = 0.0;
				for (size_t p = 0; p < free.Positions.size(); ++p) {
					const Vector3 u = (free.Positions[p] - free.Previous[p]) * (1.0f / h);
					sheet = sheet + u * 0.01f;
					sheetKinetic += 0.5 * 0.01 * double(u.MagnitudeSquared());
				}
				std::printf(
					"| %s | %d | %d | ball %.3f | sheet %.3f | total %.3f | energy ball %.4f sheet %.4f of "
					"250 |\n",
					solver == SolverKind::VBD ? "VBD" : "XPBD",
					substeps,
					iterations,
					double(v.Y * thrown.Mass),
					double(sheet.Y),
					double(v.Y * thrown.Mass + sheet.Y),
					0.5 * 5.0 * double(v.MagnitudeSquared()) / 250.0,
					sheetKinetic / 250.0
				);
			}
}
