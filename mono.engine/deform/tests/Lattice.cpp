// Lattices: the grid's layout, edges and triangles, a pinned sheet that hangs
// without stretching apart, seams that join two sheets, spring sheets that
// stretch by their strength, and the two UV layouts.

#include <engine/deform/Lattice.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

TEST_SUITE_ID("engine.deform.lattice")
TEST_DEPENDS("engine.deform.particles")
TEST_TIER("fast")

using namespace engine::deform;
using Catch::Approx;

namespace {
	// Each case that applies to both solvers runs once under each.
	SolverKind EachSolver() {
		return GENERATE(SolverKind::XPBD, SolverKind::VBD);
	}
}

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
	CHECK(system.Faces.size() == 2 * 3 * 2);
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
	settings.Solver = EachSolver();
	settings.Iterations = 4;
	for (int i = 0; i < 180; ++i)
		system.Step(1.0f / 60.0f, settings, {});
	for (const Vector3 &p : system.Positions)
		REQUIRE(std::isfinite(p.X + p.Y + p.Z));
	const float drop = system.Positions[lattice.Particle(6, 0)].Y;
	CHECK(drop == Approx(-2).margin(0.25));
}

TEST_CASE("a seam pulls two edges together end to end", "[deform]") {
	// Seven particles along one edge sewn to four along the other: they cannot
	// all meet. XPBD, projecting seams in turn, closes the last one exactly;
	// VBD settles where the seams and links balance, a fifth of a stud apart
	// on average.
	const SolverKind solver = EachSolver();
	ParticleSystem system;
	LatticeShape left, right;
	left.Columns = left.Rows = right.Columns = 4;
	right.Rows = 7;
	left.Frame = CFrame(Vector3(-3, 0, 0));
	right.Frame = CFrame(Vector3(3, 0, 0));
	const Lattice a = BuildLattice(system, left), b = BuildLattice(system, right);
	Seam(system, a.Edge(LatticeEdge::Right), b.Edge(LatticeEdge::Left), false, 0.0f, true);
	Settings settings;
	settings.Solver = solver;
	settings.Gravity = Vector3();
	settings.Iterations = 8;
	for (int i = 0; i < 120; ++i)
		system.Step(1.0f / 60.0f, settings, {});
	const Vector3 gap = system.Positions[a.Particle(3, 3)] - system.Positions[b.Particle(0, 6)];
	float mean = 0.0f;
	int seams = 0;
	for (const Link &link : system.Links)
		if (link.Kind == LinkKind::Seam) {
			mean += std::sqrt((system.Positions[link.B] - system.Positions[link.A]).MagnitudeSquared());
			++seams;
		}
	mean /= float(seams);
	UNSCOPED_INFO("gap " << std::sqrt(gap.MagnitudeSquared()) << " mean " << mean);
	// From two studs apart.
	CHECK(mean < (solver == SolverKind::VBD ? 0.3f : 0.05f));
	if (solver == SolverKind::XPBD) CHECK(std::sqrt(gap.MagnitudeSquared()) < 0.05f);
}

namespace {
	// 64 rows pinned along the top at one iteration: its largest link
	// stretch after four seconds.
	float HangLong(SolverKind solver) {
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
		settings.Solver = solver;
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
		return worst;
	}

	// How far a 4 x 4 sheet of `columns` a side and `mass`, Elasticity 0.6,
	// sags below its pinned top edge at its bottom middle.
	float Sag(SolverKind solver, uint32_t columns, float mass) {
		ParticleSystem system;
		LatticeShape shape;
		shape.Columns = shape.Rows = columns;
		shape.Mass = mass;
		shape.Elasticity = 0.6f;
		const Lattice lattice = BuildLattice(system, shape);
		for (uint32_t p : lattice.Edge(LatticeEdge::Top))
			system.Anchors.push_back({p, system.Positions[p], 1.0f, {}});
		Settings settings;
		settings.Solver = solver;
		settings.Substeps = 12;
		settings.Iterations = 2;
		settings.Damping = 0.2f;
		// Settled to a hundredth of a stud well before this.
		for (int i = 0; i < 180; ++i)
			system.Step(1.0f / 60.0f, settings, {});
		return system.Positions[lattice.Particle(columns / 2, 0)].Y;
	}

	void CheckSameShare(SolverKind solver) {
		const float reference = Sag(solver, 16, 1.0f);
		CHECK(reference < -2.1f);
		CHECK(Sag(solver, 32, 1.0f) == Approx(reference).margin(0.15));
		CHECK(Sag(solver, 16, 8.0f) == Approx(reference).margin(0.15));
	}
}

TEST_CASE("a long hanging lattice keeps its links within two percent", "[deform]") {
	// The links alone would not converge down a column in one iteration, but
	// accumulated multipliers and tethers do.
	CHECK(HangLong(SolverKind::XPBD) < 0.02f);
}

TEST_CASE("under VBD a long hanging lattice keeps its links within two percent", "[deform][slow]") {
	CHECK(HangLong(SolverKind::VBD) < 0.02f);
}

TEST_CASE("a sheet stretches by the same share at any resolution and mass", "[deform]") {
	CheckSameShare(SolverKind::XPBD);
}

TEST_CASE("under VBD a sheet stretches by the same share at any resolution and mass", "[deform][slow]") {
	// Its links are soft enough for the substep to keep their compliance.
	CheckSameShare(SolverKind::VBD);
}

namespace {
	// What a sawn strip did: its largest stretch once sawing, how far its
	// middle slid along the bar, and its middle's height at the end.
	struct Sawn {
		float Stretch = 0.0f;
		float Travel = 0.0f;
		float Middle = 0.0f;
	};

	// ClothBench's rubbing station: a 2.5 x 14 strip over a bar of radius
	// 1.25, its ends held below on either side and worked up and down 2 studs
	// in turn, a stroke a second, at 16 substeps.
	Sawn SawStrip(SolverKind solver, int substeps, int iterations) {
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
		const std::vector<uint32_t> ends[2] = {
			lattice.Edge(LatticeEdge::Top), lattice.Edge(LatticeEdge::Bottom)
		};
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
		settings.Solver = solver;
		settings.Substeps = substeps;
		settings.Iterations = iterations;
		settings.Thickness = 0.06f;
		settings.Friction = 0.3f;
		std::vector<Vector3> last[2];
		Sawn sawn;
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
			sawn.Travel =
				std::max(sawn.Travel, std::abs(system.Positions[lattice.Particle(5, 28)].Z - marked.Z));
			if (t < 3.0f) continue;
			for (const Link &link : system.Links) {
				if (link.Kind != LinkKind::Stretch) continue;
				const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
				sawn.Stretch = std::max(sawn.Stretch, std::sqrt(d.MagnitudeSquared()) / link.Rest - 1.0f);
			}
		}
		sawn.Middle = system.Positions[lattice.Particle(5, 28)].Y - bar.Y;
		return sawn;
	}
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
			system.Anchors.push_back({p, system.Positions[p], 1.0f, {}});
		Settings settings;
		settings.Substeps = 12;
		settings.Iterations = 2;
		settings.Damping = 0.2f;
		// Settled to a hundredth of its height well before this.
		for (int i = 0; i < 280; ++i)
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
	// It slides over the bar rather than being held there, so its links
	// stretch by a bounded share: XPBD's two iterations cannot carry the
	// changing pull down 28 links and it stretches by up to 15%.
	const Sawn sawn = SawStrip(SolverKind::XPBD, 16, 2);
	UNSCOPED_INFO("stretch " << sawn.Stretch << " travel " << sawn.Travel << " middle " << sawn.Middle);
	CHECK(sawn.Stretch < 0.15f);
	// It slides: the middle moves along the bar with the strokes.
	CHECK(sawn.Travel > 0.5f);
	// Still over the bar.
	CHECK(sawn.Middle > 0.0f);
}

TEST_CASE("under VBD a sawn strip stays within two percent", "[deform][slow]") {
	// VBD holds its links hard, their multipliers carried from substep to
	// substep: 1.8% at six iterations, still sliding and still on the bar.
	// (2.4% at four, 4.5% at XPBD's two: the multipliers are leaked a little
	// each substep to stay stable, so iterations still matter.)
	const Sawn sawn = SawStrip(SolverKind::VBD, 16, 6);
	UNSCOPED_INFO("stretch " << sawn.Stretch << " travel " << sawn.Travel << " middle " << sawn.Middle);
	CHECK(sawn.Stretch < 0.02f);
	CHECK(sawn.Travel > 0.5f);
	CHECK(sawn.Middle > 0.0f);
}

namespace {
	// ClothBench's spinner: strips 0.5 x 4 (3 x 20 particles, mass 0.08) held
	// by their inner edge round a ball of radius 1, each with a weight
	// (3 x 3, mass 0.6, seven times the strip) sewn to its outer edge; still
	// for a second, spun up to two turns a second over two, held for two. The
	// largest stretch of a strip's row or column link while spinning.
	float SpinStrips(SolverKind solver, int strips, int iterations) {
		constexpr float PI = 3.14159265f;
		const Vector3 centre(0, 8, 0);
		ParticleSystem system;
		std::vector<Lattice> grids;
		std::vector<uint32_t> held;
		std::vector<Vector3> offsets;
		const CFrame flat = CFrame::FromAxisAngle(Vector3(1, 0, 0), -PI / 2);
		for (int k = 0; k < strips; ++k) {
			const CFrame turn = CFrame::FromAxisAngle(Vector3(0, 1, 0), float(k) * 2 * PI / float(strips));
			const Vector3 out = turn.VectorToWorldSpace(Vector3(0, 0, -1));
			LatticeShape strip;
			strip.Columns = 3;
			strip.Rows = 20;
			strip.Width = 0.5f;
			strip.Height = 4.0f;
			strip.Mass = 0.08f;
			strip.Elasticity = 0.05f;
			strip.Rigidity = 0.05f;
			strip.Frame = CFrame(centre + out * 3.0f) * turn * flat;
			grids.push_back(BuildLattice(system, strip));
			LatticeShape weight;
			weight.Columns = weight.Rows = 3;
			weight.Width = 0.5f;
			weight.Height = 0.6f;
			weight.Mass = 0.6f;
			weight.Elasticity = 0.0f;
			weight.Frame = CFrame(centre + out * 5.35f) * turn * flat;
			const Lattice weightGrid = BuildLattice(system, weight);
			Seam(
				system,
				grids.back().Edge(LatticeEdge::Top),
				weightGrid.Edge(LatticeEdge::Bottom),
				false,
				0.0f,
				true
			);
			for (const uint32_t p : grids.back().Edge(LatticeEdge::Bottom)) {
				held.push_back(p);
				offsets.push_back(system.Positions[p] - centre);
			}
		}
		system.Tether(held, TetherSlack(0.05f), true);
		Collider ball;
		ball.Size = Vector3(1, 0, 0);
		ball.Frame = CFrame(centre);
		Settings settings;
		settings.Solver = solver;
		settings.Substeps = 10;
		settings.Iterations = iterations;
		settings.Thickness = 0.04f;
		float angle = 0.0f, worst = 0.0f;
		std::vector<Vector3> last;
		for (int frame = 0; frame < 5 * 60; ++frame) {
			const float t = float(frame + 1) / 60.0f;
			const float rate = 2.0f * std::clamp((t - 1.0f) / 2.0f, 0.0f, 1.0f);
			angle += rate * 2 * PI / 60.0f;
			const CFrame spun = CFrame::FromAxisAngle(Vector3(0, 1, 0), angle);
			system.Anchors.clear();
			for (size_t i = 0; i < held.size(); ++i) {
				Anchor anchor{held[i], centre + spun.VectorToWorldSpace(offsets[i]), 1.0f, {}};
				if (!last.empty()) anchor.From = last[i];
				system.Anchors.push_back(anchor);
			}
			last.clear();
			for (const Anchor &anchor : system.Anchors)
				last.push_back(anchor.Target);
			ball.From = ball.Frame;
			ball.Frame = CFrame(centre) * spun;
			system.Step(1.0f / 60.0f, settings, std::span(&ball, 1));
			if (t < 3.0f) continue;
			for (const Lattice &grid : grids)
				for (const Link &link : system.Links) {
					if (link.Kind != LinkKind::Stretch || link.A < grid.First || link.A >= grid.First + 60)
						continue;
					const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
					worst = std::max(worst, std::sqrt(d.MagnitudeSquared()) / link.Rest - 1.0f);
				}
		}
		return worst;
	}
}

TEST_CASE("heavy weights sewn to light strips stretch them little when flung", "[deform][slow]") {
	// XPBD cannot carry a weight seven times the strip's mass down twenty
	// links in a few iterations (42% here, 23 to 36% in ClothBench); VBD holds
	// the strips' links hard and keeps them near 5% at three iterations. The
	// worst link of a flung strip is chaotic: changing the strips' mass by one
	// part in 100,000 moves it between 4.5% and 5.3% (XPBD 42% to 45%), so the
	// bound leaves room for rounding.
	const float xpbd = SpinStrips(SolverKind::XPBD, 2, 2);
	const float vbd = SpinStrips(SolverKind::VBD, 2, 3);
	UNSCOPED_INFO("XPBD " << xpbd << " VBD " << vbd);
	CHECK(vbd < 0.06f);
	CHECK(vbd < xpbd);
}

TEST_CASE("a fully extended strip held at both ends stays finite at one iteration", "[deform]") {
	// 128 rows laid flat and pinned at both ends exactly their length apart:
	// gravity can only sag it by stretching every link, which needs a tension
	// no finite force gives. One XPBD iteration lets that run away (its
	// positions are not finite within four seconds); VBD stays finite.
	ParticleSystem system;
	LatticeShape shape;
	shape.Columns = 4;
	shape.Rows = 128;
	shape.Width = 1.0f;
	shape.Height = 8.0f;
	shape.Elasticity = 0.0f;
	shape.Frame = CFrame(Vector3(0, 5, 0)) * CFrame::FromAxisAngle(Vector3(1, 0, 0), -3.14159265f / 2);
	const Lattice lattice = BuildLattice(system, shape);
	for (const LatticeEdge edge : {LatticeEdge::Top, LatticeEdge::Bottom})
		for (const uint32_t p : lattice.Edge(edge))
			system.Anchors.push_back({p, system.Positions[p], 1.0f, {}});
	Settings settings;
	settings.Solver = SolverKind::VBD;
	settings.Iterations = 1;
	settings.Substeps = 4;
	float worst = 0.0f;
	for (int i = 0; i < 240; ++i) {
		system.Step(1.0f / 60.0f, settings, {});
		for (const Vector3 &p : system.Positions)
			REQUIRE(std::isfinite(p.X + p.Y + p.Z));
		for (const Link &link : system.Links) {
			if (link.Kind != LinkKind::Stretch) continue;
			const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
			worst = std::max(worst, std::sqrt(d.MagnitudeSquared()) / link.Rest - 1.0f);
		}
	}
	UNSCOPED_INFO("largest stretch " << worst);
	CHECK(worst < 3.0f);
	CHECK(system.Positions[lattice.Particle(2, 64)].Y < 5.0f);
}

namespace {
	// Particles of `a` that crossed a face of `b` since the last call: each
	// particle over a face of `b` (its projection inside it) and within
	// `band` of it remembers which side it was on, and a crossing is a
	// particle found on the other side of the same face. Brute force, for
	// tests.
	struct Crossings {
		std::map<std::pair<uint32_t, size_t>, bool> Sides;

		size_t Count(const ParticleSystem &system, const Lattice &a, const Lattice &b, float band) {
			std::map<std::pair<uint32_t, size_t>, bool> now;
			size_t crossed = 0;
			const auto &x = system.Positions;
			for (uint32_t p = a.First; p < a.First + a.Columns * a.Rows; ++p)
				for (size_t t = 0; t + 2 < b.Triangles.size(); t += 3) {
					const Vector3 &p0 = x[b.Triangles[t]], &p1 = x[b.Triangles[t + 1]],
								  &p2 = x[b.Triangles[t + 2]];
					const Vector3 n = (p1 - p0).Cross(p2 - p0);
					const float area = n.MagnitudeSquared();
					if (area < 1e-18f) continue;
					const float d = (x[p] - p0).Dot(n) / std::sqrt(area);
					if (std::abs(d) > band) continue;
					// Barycentric coordinates of the projection.
					const Vector3 q = x[p] - n * ((x[p] - p0).Dot(n) / area);
					const float u = (p1 - q).Cross(p2 - q).Dot(n) / area;
					const float v = (p2 - q).Cross(p0 - q).Dot(n) / area;
					if (u < 0.0f || v < 0.0f || u + v > 1.0f) continue;
					const auto key = std::pair(p, t);
					now[key] = d > 0.0f;
					const auto was = Sides.find(key);
					if (was != Sides.end() && was->second != (d > 0.0f)) ++crossed;
				}
			Sides = std::move(now);
			return crossed;
		}
	};
}

TEST_CASE("under VBD with self collision a sheet dropped on another never passes through it", "[deform]") {
	// A light sheet dropped from just above a springy one pinned along two
	// sides: offset contact keeps every particle of the upper one on its side
	// of the lower one's faces, checked each frame.
	ParticleSystem system;
	const CFrame flat = CFrame::FromAxisAngle(Vector3(1, 0, 0), -3.14159265f / 2);
	LatticeShape lower;
	lower.Columns = lower.Rows = 12;
	lower.Width = lower.Height = 3.0f;
	lower.Elasticity = 0.6f;
	lower.Frame = CFrame(Vector3(0, 5, 0)) * flat;
	const Lattice inner = BuildLattice(system, lower);
	for (const LatticeEdge edge : {LatticeEdge::Left, LatticeEdge::Right})
		for (const uint32_t p : inner.Edge(edge))
			system.Anchors.push_back({p, system.Positions[p], 1.0f, {}});
	LatticeShape upper = lower;
	upper.Columns = upper.Rows = 10;
	upper.Width = upper.Height = 2.4f;
	upper.Mass = 2.0f;
	upper.Elasticity = 0.1f;
	upper.Frame = CFrame(Vector3(0.1f, 5.6f, 0.05f)) * flat;
	const Lattice outer = BuildLattice(system, upper);
	Settings settings;
	settings.Solver = SolverKind::VBD;
	settings.SelfCollision = true;
	settings.Substeps = 6;
	settings.Iterations = 2;
	settings.Thickness = 0.05f;
	Crossings crossings;
	size_t crossed = 0;
	float lowest = INFINITY;
	for (int i = 0; i < 120; ++i) {
		system.Step(1.0f / 60.0f, settings, {});
		crossed += crossings.Count(system, outer, inner, 0.5f);
		for (uint32_t p = outer.First; p < outer.First + 100; ++p)
			lowest = std::min(lowest, system.Positions[p].Y);
	}
	UNSCOPED_INFO(
		"crossed " << crossed << " lowest outer " << lowest << " inner middle "
				   << system.Positions[inner.Particle(6, 6)].Y
	);
	CHECK(crossed == 0);
	// It landed on the inner sheet and the two sag together.
	CHECK(system.Positions[inner.Particle(6, 6)].Y < 4.9f);
	CHECK(system.Positions[outer.Particle(5, 5)].Y > system.Positions[inner.Particle(6, 6)].Y);
}

namespace {
	// What wringing two towels did: how many particles crossed the other
	// towel's faces, the largest stretch, and how far the towels' particles
	// ended from where they hung before the twist, at most.
	struct Wrung {
		size_t Crossed = 0;
		float Stretch = 0.0f;
		float Back = 0.0f;
	};

	// Two towels 8 x 0.8 (32 x 5 particles) one over the other, both held
	// along their short ends by two handles that turn about the towels'
	// length opposite ways, a turn and a half each (three turns between them)
	// over three seconds while coming in from 95% to 65% of the towels' length
	// apart (as hands wringing a towel do, or the twist would have to stretch
	// it), then back over three, so the towels twist round each other and come
	// apart again. Crossings are counted each frame.
	Wrung Wring(SolverKind solver) {
		constexpr float PI = 3.14159265f;
		const float length = 8.0f, width = 0.8f, apart = 0.2f;
		const Vector3 axis(0, 5, 0);
		ParticleSystem system;
		const CFrame flat = CFrame::FromAxisAngle(Vector3(1, 0, 0), -PI / 2);
		Lattice towels[2];
		for (int k = 0; k < 2; ++k) {
			LatticeShape shape;
			shape.Columns = 32;
			shape.Rows = 5;
			shape.Width = length;
			shape.Height = width;
			shape.Mass = 0.5f;
			shape.Elasticity = 0.05f;
			shape.Rigidity = 0.1f;
			shape.Frame = CFrame(axis + Vector3(0, k == 0 ? -apart / 2 : apart / 2, 0)) * flat;
			towels[k] = BuildLattice(system, shape);
		}
		struct Held {
			uint32_t Particle;
			int Side;
			Vector3 Offset;
		};
		std::vector<Held> held;
		std::vector<uint32_t> pinned;
		for (const Lattice &towel : towels)
			for (const LatticeEdge edge : {LatticeEdge::Left, LatticeEdge::Right})
				for (const uint32_t p : towel.Edge(edge)) {
					const int side = edge == LatticeEdge::Left ? -1 : 1;
					const Vector3 at = system.Positions[p];
					held.push_back({p, side, Vector3(0, at.Y - axis.Y, at.Z - axis.Z)});
					pinned.push_back(p);
				}
		system.Tether(pinned, TetherSlack(0.05f), false);
		Settings settings;
		settings.Solver = solver;
		settings.SelfCollision = true;
		settings.Substeps = 8;
		settings.Iterations = 2;
		settings.Thickness = 0.04f;
		settings.Friction = 0.3f;
		Wrung wrung;
		Crossings ab, ba;
		std::vector<Vector3> before, last;
		for (int frame = 0; frame < 7 * 60; ++frame) {
			const float t = float(frame + 1) / 60.0f;
			// Hang for a second, twist over three, untwist over three.
			const float turning = std::clamp(t - 1.0f, 0.0f, 6.0f);
			const float share = turning < 3.0f ? turning / 3.0f : 2.0f - turning / 3.0f;
			const float eased = 0.5f - 0.5f * std::cos(share * PI);
			system.Anchors.clear();
			for (size_t i = 0; i < held.size(); ++i) {
				const float angle = float(held[i].Side) * 1.5f * 2 * PI * eased;
				const Vector3 turned =
					CFrame::FromAxisAngle(Vector3(1, 0, 0), angle).VectorToWorldSpace(held[i].Offset);
				Anchor anchor{
					held[i].Particle,
					axis + Vector3(float(held[i].Side) * length / 2 * (0.95f - 0.3f * eased), 0, 0) + turned,
					1.0f,
					std::nullopt,
				};
				if (!last.empty()) anchor.From = last[i];
				system.Anchors.push_back(anchor);
			}
			last.clear();
			for (const Anchor &anchor : system.Anchors)
				last.push_back(anchor.Target);
			system.Step(1.0f / 60.0f, settings, {});
			const float band = 4.0f * settings.Thickness;
			wrung.Crossed +=
				ab.Count(system, towels[0], towels[1], band) + ba.Count(system, towels[1], towels[0], band);
			for (const Link &link : system.Links) {
				if (link.Kind != LinkKind::Stretch) continue;
				const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
				wrung.Stretch = std::max(wrung.Stretch, std::sqrt(d.MagnitudeSquared()) / link.Rest - 1.0f);
			}
			if (frame + 1 == 60) before = system.Positions;
		}
		for (size_t i = 0; i < before.size(); ++i)
			wrung.Back =
				std::max(wrung.Back, std::sqrt((system.Positions[i] - before[i]).MagnitudeSquared()));
		return wrung;
	}
}

TEST_CASE("under VBD two towels wrung together never pass through each other", "[deform][slow]") {
	// Particle against particle self collision lets XPBD's towels pass through
	// each other between particles once twisted tight (2850 crossings here);
	// offset contact keeps every particle on its side of the other towel's
	// faces, and the towels stretch under 10% (8% measured; XPBD 28%).
	const Wrung vbd = Wring(SolverKind::VBD);
	const Wrung xpbd = Wring(SolverKind::XPBD);
	UNSCOPED_INFO("VBD crossed " << vbd.Crossed << " stretch " << vbd.Stretch << " back " << vbd.Back);
	UNSCOPED_INFO("XPBD crossed " << xpbd.Crossed << " stretch " << xpbd.Stretch << " back " << xpbd.Back);
	CHECK(vbd.Crossed == 0);
	CHECK(vbd.Stretch < 0.1f);
}

TEST_CASE("under VBD two runs agree, on one thread or on the job system", "[deform][slow]") {
	// A 128 x 128 sheet (colours of about 1300 particles, past the job
	// system's floor) draped on a ball with self contact: a colour reads only
	// committed positions, so how its particles are split between threads
	// changes nothing.
	uint32_t threads = 0;
	auto run = [&threads] {
		ParticleSystem system;
		LatticeShape shape;
		shape.Columns = shape.Rows = 128;
		shape.Width = shape.Height = 6.0f;
		shape.Elasticity = 0.1f;
		shape.Frame = CFrame(Vector3(0, 3.2f, 0)) * CFrame::FromAxisAngle(Vector3(1, 0, 0), -3.14159265f / 2);
		BuildLattice(system, shape);
		Collider ball;
		ball.Size = Vector3(2, 0, 0);
		Settings settings;
		settings.Solver = SolverKind::VBD;
		settings.SelfCollision = true;
		settings.Thickness = 0.02f;
		settings.Substeps = 1;
		settings.Iterations = 2;
		for (int i = 0; i < 2; ++i)
			system.Step(1.0f / 60.0f, settings, std::span(&ball, 1));
		threads = engine::parallel::Jobs::LastBatch().Participants;
		return system.Positions;
	};
	engine::parallel::Jobs::Start(4);
	engine::parallel::SetForceSerialCompute(true);
	const auto serial = run();
	engine::parallel::SetForceSerialCompute(false);
	const auto pooled = run();
	// The last colour was handed to the pool.
	CHECK(threads > 1);
	const auto again = run();
	engine::parallel::Jobs::Stop();
	CHECK(pooled == serial);
	CHECK(again == serial);
}
