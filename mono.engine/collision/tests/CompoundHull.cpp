#include "fixtures/ConcaveMeshes.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.collision.compoundhull")
TEST_DEPENDS("engine.collision.convexhull")

using Catch::Approx;
using concave_fixture::Mesh;
using engine::collision::BuildCompoundHull;
using engine::collision::CompoundHull;
using engine::collision::ConvexHull;
using engine::collision::HullFace;
using engine::collision::MAXIMUM_COMPOUND_HULL_POINTS;
using engine::collision::MAXIMUM_COMPOUND_HULLS;
using engine::collision::MAXIMUM_HULL_POINTS;
using engine::collision::OverlapHulls;
using engine::core::AABB;
using engine::core::Vector3;

namespace {
	CompoundHull Build(const Mesh &mesh) {
		return BuildCompoundHull(mesh.Vertices, mesh.Indices);
	}

	float OutsideHull(const ConvexHull &hull, const Vector3 &point) {
		float outside = -std::numeric_limits<float>::infinity();
		for (const HullFace &face : hull.Faces) {
			outside = std::max(outside, face.Normal.Dot(point) - face.Offset);
		}
		return outside;
	}

	// How far the furthest vertex of the mesh sticks out of every hull.
	float Uncovered(const CompoundHull &compound, const Mesh &mesh) {
		float worst = 0.0f;
		for (const Vector3 &point : mesh.Vertices) {
			float least = std::numeric_limits<float>::infinity();
			for (const ConvexHull &hull : compound.Hulls) {
				least = std::min(least, OutsideHull(hull, point));
			}
			worst = std::max(worst, least);
		}
		return worst;
	}

	// The furthest that points spread through every hull lie from the solid.
	template <class Outside> float Filled(const CompoundHull &compound, Outside outside) {
		float worst = 0.0f;
		uint32_t state = 1;
		const auto next = [&state] {
			state = state * 1664525u + 1013904223u;
			return float(state >> 8) / float(1u << 24);
		};
		for (const ConvexHull &hull : compound.Hulls) {
			for (int sample = 0; sample < 4000; sample++) {
				// Raising the weights favours the hull's surface and edges, where
				// a filled hollow is deepest.
				Vector3 sum;
				float total = 0.0f;
				for (const Vector3 &point : hull.Points) {
					const float weight = std::pow(next(), 12.0f);
					sum = sum + point * weight;
					total += weight;
				}
				worst = std::max(worst, outside(sum / total));
			}
		}
		return worst;
	}

	std::vector<uint32_t> Words(const CompoundHull &compound) {
		std::vector<uint32_t> words;
		const auto real = [&words](float value) { words.push_back(std::bit_cast<uint32_t>(value)); };
		const auto vector = [&real](const Vector3 &value) {
			real(value.X);
			real(value.Y);
			real(value.Z);
		};
		for (const ConvexHull &hull : compound.Hulls) {
			for (const Vector3 &point : hull.Points) {
				vector(point);
			}
			for (const HullFace &face : hull.Faces) {
				vector(face.Normal);
				real(face.Offset);
			}
			words.insert(words.end(), hull.Loops.begin(), hull.Loops.end());
		}
		for (const auto &node : compound.Nodes) {
			words.insert(words.end(), {node.First, node.Right});
			vector(node.Bounds.Minimum);
			vector(node.Bounds.Maximum);
		}
		vector(compound.Mass.Centre);
		vector(compound.Mass.Squared);
		vector(compound.Mass.Products);
		real(compound.Mass.Volume);
		real(compound.Error);
		return words;
	}

	// The limits every compound keeps, whatever it was built from.
	void CheckBounded(const CompoundHull &compound) {
		CHECK(compound.Hulls.size() <= MAXIMUM_COMPOUND_HULLS);
		const size_t corners =
			compound.Hulls.size() == 1 ? MAXIMUM_HULL_POINTS : MAXIMUM_COMPOUND_HULL_POINTS;
		for (const ConvexHull &hull : compound.Hulls) {
			CHECK(hull.Solid());
			CHECK(hull.Points.size() <= corners);
			for (const Vector3 &point : hull.Points) {
				CHECK(std::isfinite(point.X + point.Y + point.Z));
				CHECK(compound.Bounds.Contains(point));
			}
		}
		CHECK(std::isfinite(compound.Mass.Volume));
		CHECK(std::isfinite(compound.Mass.Centre.Magnitude()));
	}
}

TEST_CASE(
	"a decomposition keeps its mesh's hollows, repeats to the byte and is searched by box", "[compoundhull]"
) {
	const Mesh torus = concave_fixture::Torus(1.0f, 0.25f);
	const Mesh bowl = concave_fixture::Bowl(1.0f, 0.12f);
	const Mesh corner = concave_fixture::Corner(2.0f, 0.5f, 0.7f);

	const CompoundHull ring = Build(torus);
	const CompoundHull dish = Build(bowl);
	const CompoundHull ell = Build(corner);

	const float ringFilled =
		Filled(ring, [](const Vector3 &at) { return concave_fixture::OutsideTorus(at, 1.0f, 0.25f); });
	const float dishFilled =
		Filled(dish, [](const Vector3 &at) { return concave_fixture::OutsideBowl(at, 1.0f, 0.12f); });
	const float ellFilled =
		Filled(ell, [](const Vector3 &at) { return concave_fixture::OutsideCorner(at, 2.0f, 0.5f, 0.7f); });
	INFO("hulls " << ring.Hulls.size() << " " << dish.Hulls.size() << " " << ell.Hulls.size());
	INFO("filled " << ringFilled << " " << dishFilled << " " << ellFilled);
	INFO("bound " << ring.Error << " " << dish.Error << " " << ell.Error);

	for (const CompoundHull *compound : {&ring, &dish, &ell}) {
		CheckBounded(*compound);
	}
	CHECK(ell.Hulls.size() == 2);

	// The reported bound holds, and the error is a small share of the mesh.
	CHECK(ringFilled <= ring.Error);
	CHECK(dishFilled <= dish.Error);
	CHECK(ellFilled <= ell.Error);
	CHECK(ringFilled <= 2.5f * 0.04f);
	CHECK(dishFilled <= 2.0f * 0.04f);
	CHECK(ellFilled <= 2.0f * 0.02f);

	// Nothing of the mesh is left bare.
	CHECK(Uncovered(ring, torus) <= 2.5f * 0.02f);
	CHECK(Uncovered(dish, bowl) <= 2.0f * 0.02f);
	CHECK(Uncovered(ell, corner) <= 1e-3f);

	// The weight comes from the hulls, which overlap a little where a hollow was
	// filled, and sits where the solid's does.
	const float ringVolume = 2.0f * 9.8696f * 1.0f * 0.25f * 0.25f;
	CHECK(ring.Mass.Volume == Approx(ringVolume).epsilon(0.3));
	CHECK(ring.Mass.Centre.Magnitude() < 0.06f);
	CHECK(dish.Mass.Centre.Y < -0.4f);
	CHECK(dish.Mass.Centre.Y > -0.55f);
	const float ellVolume = (2.0f * 0.5f + 1.5f * 0.5f) * 0.7f;
	CHECK(ell.Mass.Volume == Approx(ellVolume).epsilon(0.02));
	const float lean = (1.0f * 1.0f + 0.75f * 0.25f) / 1.75f;
	CHECK(ell.Mass.Centre.X == Approx(lean).epsilon(0.02));
	CHECK(ell.Mass.Centre.Y == Approx(lean).epsilon(0.02));
	CHECK(ell.Mass.Products.X < -0.05f);

	// The same mesh gives the same bytes, and bad triangles among good ones are
	// dropped and change nothing.
	CHECK(Words(Build(torus)) == Words(ring));
	CHECK(Words(Build(bowl)) == Words(dish));
	constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
	constexpr float ENDLESS = std::numeric_limits<float>::infinity();
	Mesh dirty = torus;
	const auto base = static_cast<uint32_t>(dirty.Vertices.size());
	dirty.Vertices.insert(dirty.Vertices.end(), {{NOT_A_NUMBER, 0, 0}, {0, ENDLESS, 0}, {0, 0, 1e20f}});
	dirty.Indices.insert(
		dirty.Indices.end(), {base, 0, 1, base + 1, 1, 2, base + 2, 2, 3, 5, 5, 6, 900000, 1, 2, 4}
	);
	CHECK(Words(Build(dirty)) == Words(ring));

	// The hull tree finds exactly the hulls a box reaches.
	std::array<uint32_t, MAXIMUM_COMPOUND_HULLS> found{};
	for (int step = 0; step < 64; step++) {
		const Vector3 middle{
			float(step % 4) * 0.8f - 1.2f, float((step / 4) % 4) * 0.2f - 0.3f, float(step / 16) * 0.8f - 1.2f
		};
		const Vector3 half{0.2f, 0.1f, 0.3f};
		const AABB box{middle - half, middle + half};
		std::vector<uint32_t> expected;
		for (uint32_t hull = 0; hull < ring.Hulls.size(); hull++) {
			if (ring.Hulls[hull].Bounds.Overlaps(box)) {
				expected.push_back(hull);
			}
		}
		const size_t count = OverlapHulls(ring, box, found);
		CHECK(std::vector<uint32_t>(found.begin(), found.begin() + count) == expected);
	}
	// The hole is empty.
	CHECK(OverlapHulls(ring, AABB{{-0.3f, -0.3f, -0.3f}, {0.3f, 0.3f, 0.3f}}, found) == 0);
	// A short buffer is filled and not overrun.
	CHECK(OverlapHulls(ring, ring.Bounds, std::span(found).first(3)) == 3);
}

TEST_CASE("a convex mesh becomes one hull", "[compoundhull]") {
	const Mesh box = concave_fixture::Box({1.0f, 0.5f, 0.25f});
	const CompoundHull compound = Build(box);
	REQUIRE(compound.Hulls.size() == 1);
	CHECK(compound.Hulls[0].Points.size() == 8);
	CHECK(compound.Hulls[0].Faces.size() == 6);
	CHECK(Uncovered(compound, box) <= 1e-5f);
	CHECK(compound.Mass.Volume == Approx(1.0f));
	CHECK(compound.Mass.Squared.X == Approx(1.0f / 3.0f));
	CHECK(compound.Mass.Squared.Y == Approx(0.25f / 3.0f));
	CHECK(std::abs(compound.Mass.Products.X) < 1e-5f);

	// Scale does not change the cut: a speck and a mountain decompose alike.
	for (const float scale : {1e-3f, 1e5f}) {
		Mesh corner = concave_fixture::Corner(2.0f, 0.5f, 0.7f);
		for (Vector3 &point : corner.Vertices) {
			point = point * scale;
		}
		CHECK(Build(corner).Hulls.size() == 2);
	}
}

TEST_CASE("a hostile mesh decomposes to something bounded", "[compoundhull]") {
	// Nothing usable gives nothing solid.
	CHECK_FALSE(Build(Mesh{}).Solid());
	CHECK_FALSE(Build(Mesh{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {0, 1}}).Solid());
	CHECK_FALSE(Build(Mesh{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {0, 1, 7, 0, 0, 0}}).Solid());
	CHECK_FALSE(Build(Mesh{{{0, 0, 0}, {1, 1, 1}, {2, 2, 2}}, {0, 1, 2}}).Solid());
	CHECK_FALSE(Build(Mesh{{{0, 0, 0}, {1e30f, 0, 0}, {0, 1e30f, 0}}, {0, 1, 2}}).Solid());

	// A sheet, an open bowl, a mesh through itself and a cloud of loose crossing
	// triangles all stay in bounds and collide.
	const Mesh sheet{{{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}}, {0, 1, 2, 0, 2, 3}};
	const Mesh open = concave_fixture::Bowl(1.0f, 0.0f);
	const Mesh torus = concave_fixture::Torus(1.0f, 0.25f);
	Mesh crossed = torus;
	crossed.Append(concave_fixture::Box({0.9f, 0.1f, 0.1f}), {0.3f, 0.05f, 0.0f});
	crossed.Append(torus, {0.6f, 0.1f, 0.2f});
	Mesh shards;
	uint32_t state = 7;
	for (uint32_t at = 0; at < 900; at++) {
		float value[3];
		for (float &axis : value) {
			state = state * 1664525u + 1013904223u;
			axis = float(state >> 8) / float(1u << 24) * 100.0f - 50.0f;
		}
		shards.Vertices.push_back({value[0], value[1], value[2]});
		shards.Indices.push_back(at);
	}
	for (const Mesh *mesh : std::initializer_list<const Mesh *>{&sheet, &crossed, &shards}) {
		const CompoundHull compound = Build(*mesh);
		REQUIRE(compound.Solid());
		CheckBounded(compound);
	}

	// An open bowl still holds its hollow.
	const CompoundHull dish = Build(open);
	REQUIRE(dish.Solid());
	CheckBounded(dish);
	CHECK(dish.Hulls.size() > 4);
	for (const ConvexHull &hull : dish.Hulls) {
		CHECK(OutsideHull(hull, {0.0f, -0.4f, 0.0f}) > 0.1f);
	}
}

TEST_CASE("a refitted shape is the one built from the moved points", "[compoundhull]") {
	// Off its origin and stretched differently on each axis, one of them hard.
	const Vector3 centre{3.0f, -2.0f, 7.0f}, stretch{2.0f, 0.25f, 30.0f};
	concave_fixture::Mesh mesh, moved;
	mesh.Append(concave_fixture::Torus(1.0f, 0.3f, 24, 8), {4.0f, -1.0f, 6.0f});
	moved = mesh;
	for (Vector3 &point : moved.Vertices)
		point = (point - centre) * stretch;

	const auto soup = engine::collision::BuildTriangleMesh(mesh.Vertices, mesh.Indices);
	const auto fitted = engine::collision::RefitMesh(soup, centre, stretch);
	const auto built = engine::collision::BuildTriangleMesh(moved.Vertices, moved.Indices);
	CHECK(fitted.Vertices == built.Vertices);
	CHECK(fitted.Indices == built.Indices);
	CHECK(fitted.Bounds.Minimum == built.Bounds.Minimum);
	CHECK(fitted.Bounds.Maximum == built.Bounds.Maximum);
	// The tree was split for other proportions and still finds the same triangles.
	size_t met = 0;
	for (uint32_t draw = 0; draw < 200; draw++) {
		const auto unit = [&](uint32_t axis) { return engine::core::Random::Float(draw * 6 + axis, 0x51CE); };
		const Vector3 size = built.Bounds.Size();
		const Vector3 at = built.Bounds.Minimum + size * Vector3{unit(0), unit(1), unit(2)};
		const Vector3 half = size * Vector3{unit(3), unit(4), unit(5)} * 0.2f;
		std::vector<uint32_t> a, b;
		engine::collision::CollectOverlaps(fitted, {at - half, at + half}, a);
		engine::collision::CollectOverlaps(built, {at - half, at + half}, b);
		CHECK(a == b);
		met += a.size();
	}
	CHECK(met > 200);

	// Every face still has its own corners on it and no point outside it.
	const auto hull =
		engine::collision::RefitHull(engine::collision::BuildConvexHull(mesh.Vertices), centre, stretch);
	REQUIRE(hull.Solid());
	for (const auto &face : hull.Faces) {
		CHECK(face.Normal.Magnitude() == Catch::Approx(1.0f).margin(1e-5));
		for (const Vector3 &point : hull.Points)
			CHECK(face.Normal.Dot(point) <= face.Offset + 1e-3f);
		for (uint32_t at = 0; at < face.IndexCount; at++)
			CHECK(face.Normal.Dot(hull.Points[hull.Loops[face.FirstIndex + at]]) > face.Offset - 2e-3f);
	}

	// A compound keeps the numbers of its hulls and weighs what they now hold.
	const auto compound = engine::collision::BuildCompoundHull(mesh.Vertices, mesh.Indices);
	const auto placed = engine::collision::RefitCompound(compound, centre, stretch);
	REQUIRE(placed.Hulls.size() == compound.Hulls.size());
	REQUIRE(placed.Hulls.size() > 1);
	CHECK(placed.Mass.Volume == Catch::Approx(compound.Mass.Volume * 15.0f).epsilon(1e-3));
	const Vector3 middle = (compound.Mass.Centre - centre) * stretch;
	CHECK((placed.Mass.Centre - middle).Magnitude() < 1e-2f);
	CHECK(placed.Mass.Squared.Z == Catch::Approx(compound.Mass.Squared.Z * 900.0f).epsilon(1e-2));
	std::vector<uint32_t> found(placed.Hulls.size());
	for (uint32_t at = 0; at < placed.Hulls.size(); at++) {
		CHECK(placed.Hulls[at].Points.size() == compound.Hulls[at].Points.size());
		const size_t count = engine::collision::OverlapHulls(placed, placed.Hulls[at].Bounds, found);
		const std::span<const uint32_t> met(found.data(), count);
		CHECK(std::ranges::count(met, at) == 1);
	}
}
