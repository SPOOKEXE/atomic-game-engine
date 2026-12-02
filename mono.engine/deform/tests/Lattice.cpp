// Lattices: the grid's layout, edges and triangles, a pinned sheet that hangs
// without stretching apart, and seams that join two sheets.

#include <engine/deform/Lattice.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.deform.lattice")
TEST_DEPENDS("engine.deform.particles")
TEST_TIER("fast")

using namespace engine::deform;
using Catch::Approx;

TEST_CASE("a lattice lays its grid out column-major from the bottom left", "[deform]") {
	ParticleSystem system;
	LatticeShape shape;
	shape.Columns = 3;
	shape.Rows = 4;
	shape.Width = 2;
	shape.Height = 3;
	const Lattice lattice = BuildLattice(system, shape);
	CHECK(system.Count() == 12);
	CHECK(system.Positions[lattice.Particle(0, 0)].X == Approx(-1));
	CHECK(system.Positions[lattice.Particle(2, 3)].Y == Approx(1.5));
	CHECK(lattice.Triangles.size() == 2 * 3 * 2 * 3);
	CHECK(lattice.Edge(LatticeEdge::Right).size() == 4);
	CHECK(lattice.Edge(LatticeEdge::Top).front() == lattice.Particle(0, 3));
}

TEST_CASE("a sheet pinned along its top hangs without tearing loose", "[deform]") {
	ParticleSystem system;
	LatticeShape shape;
	shape.Columns = shape.Rows = 12;
	shape.Elasticity = 0.0f;
	const Lattice lattice = BuildLattice(system, shape);
	for (uint32_t p : lattice.Edge(LatticeEdge::Top))
		system.Anchors.push_back({p, system.Positions[p], 1.0f});
	Settings settings;
	settings.Iterations = 4;
	for (int i = 0; i < 180; ++i)
		system.Step(1.0f / 60.0f, settings, {});
	for (const Vector3 &p : system.Positions)
		REQUIRE(std::isfinite(p.X + p.Y + p.Z));
	const float drop = system.Positions[lattice.Particle(6, 0)].Y;
	CHECK(drop == Approx(-2).margin(0.25));
}

TEST_CASE("a seam pulls two edges together end to end", "[deform]") {
	ParticleSystem system;
	LatticeShape left, right;
	left.Columns = left.Rows = right.Columns = 4;
	right.Rows = 7;
	left.Frame = CFrame(Vector3(-3, 0, 0));
	right.Frame = CFrame(Vector3(3, 0, 0));
	const Lattice a = BuildLattice(system, left), b = BuildLattice(system, right);
	Seam(system, a.Edge(LatticeEdge::Right), b.Edge(LatticeEdge::Left), false, 0.0f, true);
	Settings settings;
	settings.Gravity = Vector3();
	settings.Iterations = 8;
	for (int i = 0; i < 120; ++i)
		system.Step(1.0f / 60.0f, settings, {});
	const Vector3 gap = system.Positions[a.Particle(3, 3)] - system.Positions[b.Particle(0, 6)];
	CHECK(std::sqrt(gap.MagnitudeSquared()) < 0.05f);
}
