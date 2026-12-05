// A posed surface for contact: inside and outside told apart however deep,
// part-way poses between two steps, the walk from a hint finding what the tree
// finds, and a query that skips a region.

#include <engine/deform/BodySurface.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>

TEST_SUITE_ID("engine.deform.bodysurface")
TEST_TIER("fast")

using namespace engine::deform;
using Catch::Approx;

namespace {
	constexpr float PI = 3.14159265f;

	// A UV sphere of `radius` at `centre`, with a duplicated seam column the
	// way an exported mesh has one, so welding is exercised.
	void Sphere(
		float radius,
		const Vector3 &centre,
		std::vector<Vector3> &positions,
		std::vector<uint32_t> &indices,
		int columns = 24,
		int rows = 12
	) {
		positions.clear();
		indices.clear();
		for (int r = 0; r <= rows; ++r)
			for (int c = 0; c <= columns; ++c) {
				const float theta = PI * float(r) / float(rows), phi = 2.0f * PI * float(c) / float(columns);
				positions.push_back(
					centre +
					Vector3(
						std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi)
					) * radius
				);
			}
		const uint32_t stride = uint32_t(columns + 1);
		for (int r = 0; r < rows; ++r)
			for (int c = 0; c < columns; ++c) {
				const uint32_t a = uint32_t(r) * stride + uint32_t(c);
				indices.insert(indices.end(), {a, a + 1, a + stride, a + 1, a + stride + 1, a + stride});
			}
	}

	float Length(const Vector3 &v) {
		return std::sqrt(v.MagnitudeSquared());
	}
}

TEST_CASE("a closed surface tells inside from outside however deep", "[deform]") {
	std::vector<Vector3> positions;
	std::vector<uint32_t> indices;
	Sphere(2.0f, Vector3(), positions, indices);
	BodySurface surface;
	surface.Update(positions, indices, {});
	for (const float depth : {0.05f, 0.5f, 1.5f}) {
		const auto inside = surface.Nearest(Vector3(0.3f, 2.0f - depth, 0.1f), 1.0f);
		REQUIRE(inside);
		CHECK(inside->Distance < 0.0f);
		CHECK(inside->Normal.Y > 0.7f);
	}
	const auto outside = surface.Nearest(Vector3(0, 3, 0), 1.0f);
	REQUIRE(outside);
	CHECK(outside->Distance == Approx(1.0f).margin(0.05));
	// On the seam column too.
	const auto seam = surface.Nearest(Vector3(1.9f, 0, 0.0f), 1.0f);
	REQUIRE(seam);
	CHECK(seam->Distance < 0.0f);
	CHECK(seam->Normal.X > 0.9f);
}

TEST_CASE("a surface between two poses is where it would be part way, and knows how it moves", "[deform]") {
	std::vector<Vector3> was, now;
	std::vector<uint32_t> indices;
	Sphere(1.0f, Vector3(0, 0, 0), was, indices);
	Sphere(1.0f, Vector3(2, 0, 0), now, indices);
	BodySurface surface;
	surface.Update(was, indices, {});
	surface.Update(now, indices, {});
	const auto half = surface.Nearest(Vector3(1, 1.5f, 0), 0.5f);
	REQUIRE(half);
	CHECK(half->Distance == Approx(0.5f).margin(0.05));
	CHECK(half->Motion.X == Approx(2.0f).margin(1e-4));
}

TEST_CASE("the walk from a hint finds the triangle the tree finds", "[deform]") {
	// A capsule-like stretched sphere bending between two poses; random points
	// near it, each asked once from the triangle it was nearest a moment ago
	// and once from nothing.
	std::vector<Vector3> was, now;
	std::vector<uint32_t> indices;
	Sphere(1.0f, Vector3(), was, indices, 32, 16);
	now = was;
	for (Vector3 &p : was)
		p.Y *= 3.0f;
	for (Vector3 &p : now) {
		p.Y *= 3.0f;
		p.X += 0.3f * p.Y * p.Y / 9.0f;
	}
	BodySurface surface;
	surface.Update(was, indices, {});
	surface.Update(now, indices, {});
	std::mt19937 random(7);
	std::uniform_real_distribution<float> spread(-2.0f, 2.0f), height(-4.0f, 4.0f), time(0.0f, 1.0f);
	int differ = 0;
	for (int i = 0; i < 4000; ++i) {
		const Vector3 p(spread(random), height(random), spread(random));
		const float t = time(random);
		const auto start = surface.Nearest(p + Vector3(0.05f, 0.05f, 0), t * 0.9f);
		REQUIRE(start);
		const auto hinted = surface.Nearest(p, t, start->Triangle);
		const auto plain = surface.Nearest(p, t);
		REQUIRE(hinted);
		REQUIRE(plain);
		if (std::abs(hinted->Distance - plain->Distance) > 1e-5f) ++differ;
	}
	CHECK(differ == 0);
}

TEST_CASE("a query can leave out a region and find the other side of a fold", "[deform]") {
	// Two spheres overlapping 0.5, labelled 1 and 2, as one surface.
	std::vector<Vector3> a, b;
	std::vector<uint32_t> ia, ib;
	Sphere(1.0f, Vector3(-0.75f, 0, 0), a, ia);
	Sphere(1.0f, Vector3(0.75f, 0, 0), b, ib);
	std::vector<Vector3> positions = a;
	positions.insert(positions.end(), b.begin(), b.end());
	std::vector<uint32_t> indices = ia;
	for (uint32_t i : ib)
		indices.push_back(i + uint32_t(a.size()));
	std::vector<uint16_t> labels(a.size(), 1);
	labels.resize(positions.size(), 2);
	BodySurface surface;
	surface.Update(positions, indices, labels);
	CHECK(surface.RegionCount() == 2);
	const auto first = surface.Nearest(Vector3(0.1f, 0, 0), 1.0f);
	REQUIRE(first);
	const auto other = surface.Nearest(Vector3(0.1f, 0, 0), 1.0f, UINT32_MAX, first->Region);
	REQUIRE(other);
	CHECK(other->Region != first->Region);
	// Inside both, with normals facing apart: a crease.
	CHECK(first->Distance < 0.0f);
	CHECK(other->Distance < 0.0f);
	CHECK(first->Normal.Dot(other->Normal) < -0.3f);
}
