// Lattices: the grid's layout, edges and triangles, a pinned sheet that hangs
// without stretching apart, seams that join two sheets, spring sheets that
// stretch by their strength, and the two UV layouts.

#include <engine/deform/Lattice.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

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
		system.Anchors.push_back({p, system.Positions[p], 1.0f, {}});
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

TEST_CASE("a long hanging lattice keeps its links within two percent", "[deform]") {
	// 64 rows pinned along the top, few iterations: the links alone would not
	// converge down a column, but accumulated multipliers and tethers do.
	ParticleSystem system;
	LatticeShape shape;
	shape.Columns = 16;
	shape.Rows = 64;
	shape.Width = 4.0f;
	shape.Height = 16.0f;
	shape.Elasticity = 0.0f;
	const Lattice lattice = BuildLattice(system, shape);
	std::vector<uint32_t> held = lattice.Edge(LatticeEdge::Top);
	for (uint32_t p : held)
		system.Anchors.push_back({p, system.Positions[p], 1.0f, {}});
	system.Tether(held, TetherSlack(shape.Elasticity), false);
	Settings settings;
	settings.Substeps = 10;
	settings.Iterations = 1;
	for (int i = 0; i < 240; ++i)
		system.Step(1.0f / 60.0f, settings, {});
	float worst = 0.0f;
	for (const Link &link : system.Links) {
		if (link.Kind != LinkKind::Stretch) continue;
		const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
		worst = std::max(worst, std::sqrt(d.MagnitudeSquared()) / link.Rest - 1.0f);
	}
	CHECK(worst < 0.02f);
}

TEST_CASE("a sheet stretches by the same share at any resolution and mass", "[deform]") {
	auto sag = [](uint32_t columns, float mass) {
		ParticleSystem system;
		LatticeShape shape;
		shape.Columns = shape.Rows = columns;
		shape.Mass = mass;
		shape.Elasticity = 0.6f;
		const Lattice lattice = BuildLattice(system, shape);
		for (uint32_t p : lattice.Edge(LatticeEdge::Top))
			system.Anchors.push_back({p, system.Positions[p], 1.0f, {}});
		Settings settings;
		settings.Substeps = 12;
		settings.Iterations = 2;
		settings.Damping = 0.2f;
		for (int i = 0; i < 300; ++i)
			system.Step(1.0f / 60.0f, settings, {});
		return system.Positions[lattice.Particle(columns / 2, 0)].Y;
	};
	const float reference = sag(16, 1.0f);
	CHECK(reference < -2.1f);
	CHECK(sag(32, 1.0f) == Approx(reference).margin(0.15));
	CHECK(sag(16, 8.0f) == Approx(reference).margin(0.15));
}

namespace {
	// Each row and column edge's UV distance per stud of cloth, over a grid.
	std::vector<float> UVPerStud(
		const std::vector<engine::core::Vector3> &points,
		const std::vector<engine::core::Vector2> &uvs,
		uint32_t columns,
		uint32_t rows
	) {
		std::vector<float> rates;
		auto edge = [&](size_t a, size_t b) {
			const float du = uvs[b].X - uvs[a].X, dv = uvs[b].Y - uvs[a].Y;
			rates.push_back(
				std::sqrt(du * du + dv * dv) / std::sqrt((points[b] - points[a]).MagnitudeSquared())
			);
		};
		for (uint32_t r = 0; r < rows; ++r)
			for (uint32_t c = 0; c < columns; ++c) {
				const size_t i = size_t(r) * columns + c;
				if (c + 1 < columns) edge(i, i + 1);
				if (r + 1 < rows) edge(i, i + columns);
			}
		return rates;
	}
}

TEST_CASE("unrolled UVs keep one UV per stud however the sheet stretches", "[deform]") {
	constexpr uint32_t COLUMNS = 9, ROWS = 7;
	constexpr float STUDS_PER_IMAGE = 2.0f;
	// Stretched twice as wide and half again as tall, sheared, and then
	// stretched unevenly: each column further right is further out.
	for (const float uneven : {0.0f, 0.15f}) {
		std::vector<engine::core::Vector3> points;
		for (uint32_t r = 0; r < ROWS; ++r)
			for (uint32_t c = 0; c < COLUMNS; ++c)
				points.emplace_back(
					float(c) * 0.5f + uneven * float(c * c) + float(r) * 0.2f, float(r) * 0.375f, 0.0f
				);
		const auto unrolled = LatticeUVs(points, COLUMNS, ROWS, LatticeUVLayout::Unrolled, STUDS_PER_IMAGE);
		for (const float rate : UVPerStud(points, unrolled, COLUMNS, ROWS))
			CHECK(rate == Approx(1.0f / STUDS_PER_IMAGE).epsilon(0.05));
		// The centre particle sits on the image's centre.
		CHECK(unrolled[3 * COLUMNS + 4].X == Approx(0.5f));
		CHECK(unrolled[3 * COLUMNS + 4].Y == Approx(0.5f));
		// Rest UVs stretch with the cloth: an uneven sheet's texels are not one size.
		const auto rest = LatticeUVs(points, COLUMNS, ROWS, LatticeUVLayout::Rest, STUDS_PER_IMAGE);
		const auto rates = UVPerStud(points, rest, COLUMNS, ROWS);
		const auto [low, high] = std::minmax_element(rates.begin(), rates.end());
		if (uneven > 0.0f) CHECK(*high / *low > 2.0f);
		CHECK(rest[0].X == 0.0f);
		CHECK(rest[0].Y == 1.0f);
	}
}

TEST_CASE("unrolled UVs match rest UVs along a sheet at rest one image wide", "[deform]") {
	ParticleSystem system;
	LatticeShape shape;
	shape.Columns = 6;
	shape.Rows = 5;
	shape.Width = 3;
	shape.Height = 2;
	BuildLattice(system, shape);
	const std::vector<engine::core::Vector3> points(system.Positions.begin(), system.Positions.end());
	const auto rest = LatticeUVs(points, 6, 5, LatticeUVLayout::Rest, 3.0f);
	const auto unrolled = LatticeUVs(points, 6, 5, LatticeUVLayout::Unrolled, 3.0f);
	for (size_t i = 0; i < points.size(); ++i)
		CHECK(unrolled[i].X == Approx(rest[i].X).margin(1e-5));
}

TEST_CASE("pins read how far they stretch a lattice's rows and columns", "[deform]") {
	ParticleSystem system;
	LatticeShape shape;
	shape.Columns = 5;
	shape.Rows = 4;
	const Lattice lattice = BuildLattice(system, shape);
	const float w = 0.5f, h = 0.25f;
	// Rest places in a frame turned about Y, then stretched 3 wide and 2 tall and sheared.
	const engine::core::CFrame frame = engine::core::CFrame::Angles(0.0f, 0.7f, 0.0f);
	const auto held = [&](uint32_t c, uint32_t r) {
		return LatticePin{
			lattice.Particle(c, r),
			frame.PointToWorldSpace(
				Vector3(float(c) * w * 3.0f + float(r) * h * 1.5f, float(r) * h * 2.0f, 0.0f)
			)
		};
	};
	const std::vector<LatticePin> corners{held(0, 0), held(4, 0), held(0, 3), held(4, 3)};
	const engine::core::Vector2 both = PinnedStretch(lattice, corners, w, h);
	CHECK(both.X == Approx(3.0f));
	// The columns lean: 1.5 across for every 2 up, so 2.5 times as long.
	CHECK(both.Y == Approx(2.5f));
	const std::vector<LatticePin> top{held(0, 3), held(2, 3), held(4, 3)};
	const engine::core::Vector2 row = PinnedStretch(lattice, top, w, h);
	CHECK(row.X == Approx(3.0f));
	CHECK(row.Y == 1.0f);
	const std::vector<LatticePin> one{held(2, 2)};
	CHECK(PinnedStretch(lattice, one, w, h).X == 1.0f);
}

TEST_CASE("a spring sheet hangs longer by one over its stretch strength", "[deform]") {
	auto stretch = [](float strength) {
		ParticleSystem system;
		LatticeShape shape;
		shape.Columns = shape.Rows = 16;
		const Lattice lattice = BuildLattice(system, shape);
		const float cell = shape.Width / 15.0f;
		ApplyMaterial(system, lattice, SpringMaterial(cell, cell, 256, shape.Mass, strength, 0.5f, 0.05f));
		for (uint32_t p : lattice.Edge(LatticeEdge::Top))
			system.Anchors.push_back({p, system.Positions[p], 1.0f});
		Settings settings;
		settings.Substeps = 12;
		settings.Iterations = 2;
		settings.Damping = 0.2f;
		for (int i = 0; i < 400; ++i)
			system.Step(1.0f / 60.0f, settings, {});
		// How much longer the middle column hangs than its rest.
		return (system.Positions[lattice.Particle(8, 15)].Y - system.Positions[lattice.Particle(8, 0)].Y) /
				   shape.Height -
			   1.0f;
	};
	CHECK(stretch(10.0f) == Approx(0.1f).margin(0.03));
	CHECK(stretch(4.0f) == Approx(0.25f).margin(0.06));
}

TEST_CASE("a strip sawn back and forth over a bar stays on it and slides", "[deform]") {
	// ClothBench's rubbing station: a 2.5 x 14 strip over a bar of radius
	// 1.25, its ends held below on either side and worked up and down 2 studs
	// in turn, a stroke a second. It slides over the bar rather than being
	// held there, so its links stretch by a bounded share; under 2% needs
	// hard constraints (AVBD, cloth-contact.md), more than XPBD substeps give.
	constexpr float PI = 3.14159265f;
	const float radius = 1.25f, length = 14.0f;
	const Vector3 bar(0, 9, 0);
	ParticleSystem system;
	LatticeShape shape;
	shape.Columns = 10;
	shape.Rows = 56;
	shape.Width = 2.5f;
	shape.Height = length;
	shape.Elasticity = 0.03f;
	shape.Rigidity = 0.05f;
	shape.Frame =
		CFrame(bar + Vector3(0, radius + 0.2f, 0)) * CFrame::FromAxisAngle(Vector3(1, 0, 0), -PI / 2);
	const Lattice lattice = BuildLattice(system, shape);
	const std::vector<uint32_t> ends[2] = {lattice.Edge(LatticeEdge::Top), lattice.Edge(LatticeEdge::Bottom)};
	std::vector<uint32_t> held = ends[0];
	held.insert(held.end(), ends[1].begin(), ends[1].end());
	system.Tether(held, TetherSlack(shape.Elasticity), false);
	std::vector<Vector3> offsets[2];
	for (int k = 0; k < 2; ++k)
		for (uint32_t p : ends[k])
			offsets[k].push_back(system.Positions[p] - system.Positions[ends[k][ends[k].size() / 2]]);
	const float drop = (length - PI * radius) / 2 - 0.4f;
	auto handle = [&](int k, float t) {
		const float side = k == 0 ? -1.0f : 1.0f;
		const float settle = std::clamp(t / 2, 0.0f, 1.0f);
		const float stroke = std::sin(std::max(t - 2, 0.0f) * 2 * PI) * 2 * (k == 0 ? 1.0f : -1.0f);
		const Vector3 flat = bar + Vector3(0, radius + 0.2f, side * length / 2);
		const Vector3 hung = bar + Vector3(0, -drop + stroke, side * (radius + 0.1f));
		return flat + (hung - flat) * settle;
	};
	Collider rod;
	rod.Shape = ColliderShape::Capsule;
	rod.Frame = CFrame(bar) * CFrame::FromAxisAngle(Vector3(0, 0, 1), PI / 2);
	rod.Size = Vector3(radius, 3.0f - radius, 0);
	Settings settings;
	settings.Substeps = 16;
	settings.Iterations = 2;
	settings.Thickness = 0.06f;
	settings.Friction = 0.3f;
	std::vector<Vector3> last[2];
	float worst = 0.0f;
	float travel = 0.0f;
	const Vector3 marked = system.Positions[lattice.Particle(5, 28)];
	for (int frame = 0; frame < 6 * 60; ++frame) {
		const float t = float(frame + 1) / 60.0f;
		system.Anchors.clear();
		for (int k = 0; k < 2; ++k) {
			const Vector3 centre = handle(k, t);
			for (size_t i = 0; i < ends[k].size(); ++i) {
				Anchor anchor{ends[k][i], centre + offsets[k][i], 1.0f, {}};
				if (!last[k].empty()) anchor.From = last[k][i];
				system.Anchors.push_back(anchor);
			}
			last[k].clear();
			for (size_t i = 0; i < ends[k].size(); ++i)
				last[k].push_back(centre + offsets[k][i]);
		}
		system.Step(1.0f / 60.0f, settings, std::span(&rod, 1));
		travel = std::max(travel, std::abs(system.Positions[lattice.Particle(5, 28)].Z - marked.Z));
		if (t < 3.0f) continue;
		for (const Link &link : system.Links) {
			if (link.Kind != LinkKind::Stretch) continue;
			const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
			worst = std::max(worst, std::sqrt(d.MagnitudeSquared()) / link.Rest - 1.0f);
		}
	}
	// The strip's motion is chaotic, so the worst link moves with the last bit
	// of rounding; this bounds XPBD's stretch here, which AVBD is to remove.
	CHECK(worst < 0.2f);
	// It slides: the middle moves along the bar with the strokes.
	CHECK(travel > 0.5f);
	// Still over the bar.
	CHECK(system.Positions[lattice.Particle(5, 28)].Y > bar.Y);
}
