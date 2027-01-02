#include "fixtures/ConvexHullParity.hpp"

#include <engine/collision/ConvexHull.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.collision.convexhull")
// The points, the planes and the bound are all core arithmetic.
TEST_DEPENDS("engine.core.types.vector3")
TEST_DEPENDS("engine.core.types.aabb")

using Catch::Approx;
using engine::collision::BuildConvexHull;
using engine::collision::ConvexHull;
using engine::collision::HullFace;
using engine::collision::MAXIMUM_HULL_POINTS;
using engine::collision::SupportDistance;
using engine::collision::SupportPoint;
using engine::core::Vector3;

namespace {
	// The eight corners of an axis-aligned box, in an order that is not the
	// order a hull builder would like.
	std::vector<Vector3> BoxCorners(float half) {
		return {
			Vector3{half, half, half},
			Vector3{-half, -half, -half},
			Vector3{half, -half, half},
			Vector3{-half, half, -half},
			Vector3{half, half, -half},
			Vector3{-half, -half, half},
			Vector3{half, -half, -half},
			Vector3{-half, half, half},
		};
	}

	// The corners of a small cut crystal, in hundredths of a millimetre. Several
	// lie close to the line of an edge, so a hull grown over them meets slivers.
	constexpr int CRYSTAL[][3] = {
		{5200, -153, -2271},   {5188, -232, -2283},	 {3906, -4254, -3021},	{501, -4254, -4608},
		{61, -3076, -4773},	   {897, -153, -4279},	 {897, -79, -4266},		{2612, 12115, -1233},
		{5762, 1776, -1660},   {794, 12183, 85},	 {-3021, 671, 1800},	{-2161, 671, 2209},
		{-134, 3619, 2258},	   {1404, 13171, 73},	 {-4333, -5414, -781},	{-4083, -5414, -1770},
		{-2368, -9992, -1160}, {-4181, -5157, -220}, {-1306, -11841, -769}, {-92, -13818, -763},
		{85, -13153, -488},	   {-2258, 67, 2167},	 {-3149, 67, 1752},		{-879, -769, 1489},
		{3656, 3009, 1147},	   {3943, 3284, 1086},	 {3955, 3302, 1068},	{4132, 3723, 732},
		{4102, 4987, -812},	   {3833, 5133, -1239},	 {1502, 4358, -2466},	{971, 4010, -2539},
		{-1141, 1971, -2045},  {-1575, 1416, -1776}, {-2863, -1251, 226},	{-2679, -1441, 629},
		{-1312, -1019, 1385},  {3809, 2808, 983},	 {-726, -970, 1324},	{-1160, -1221, 1221},
		{-2527, -1636, 464},   {-2710, -1446, 61},	 {-1416, 1215, -1941},	{-989, 1776, -2209},
		{1123, 3815, -2704},   {1654, 4162, -2631},	 {3986, 4938, -1404},	{4254, 4785, -977},
		{4285, 3528, 568},	   {4108, 3107, 903},	 {4095, 3088, 922},
	};

	// `count` of them, a tenth of a metre apart.
	std::vector<Vector3> Crystals(int count) {
		std::vector<Vector3> points;
		for (int copy = 0; copy < count; copy++) {
			for (const auto &corner : CRYSTAL) {
				points.push_back(
					Vector3{
						static_cast<float>(corner[0]) * 1e-5f + static_cast<float>(copy) * 0.1f,
						static_cast<float>(corner[1]) * 1e-5f,
						static_cast<float>(corner[2]) * 1e-5f + static_cast<float>(copy * copy % 5) * 0.1f,
					}
				);
			}
		}
		return points;
	}

	// Checks what every solid hull owes its caller: a surface with no hole, no more
	// faces than its corners allow, and no corner in front of a face.
	void CheckClosed(const ConvexHull &hull) {
		REQUIRE(hull.Solid());
		CHECK(hull.Points.size() <= MAXIMUM_HULL_POINTS);
		CHECK(hull.Faces.size() <= 2 * hull.Points.size() - 4);
		std::vector<std::pair<uint32_t, uint32_t>> edges;
		for (const HullFace &face : hull.Faces)
			for (uint32_t at = 0; at < face.IndexCount; at++)
				edges.emplace_back(
					hull.Loops[face.FirstIndex + at], hull.Loops[face.FirstIndex + (at + 1) % face.IndexCount]
				);
		const auto unmatched = std::count_if(edges.begin(), edges.end(), [&](const auto &edge) {
			return std::count(edges.begin(), edges.end(), std::pair{edge.second, edge.first}) != 1;
		});
		CHECK(unmatched == 0);
	}

	// Whether every point lies on or inside every face's plane, which is the
	// definition of the answer being a hull of the input.
	bool Encloses(const ConvexHull &hull, const std::vector<Vector3> &points, float slack) {
		for (const Vector3 &point : points) {
			for (const HullFace &face : hull.Faces) {
				if (face.Normal.Dot(point) - face.Offset > slack) {
					return false;
				}
			}
		}
		return true;
	}
}

TEST_CASE("a box hulls to eight corners and six faces", "[convexhull]") {
	// The case that says the merge works. Quickhull produces twelve triangles
	// for a box; six quads is what comes out only if coplanar facets are joined,
	// and it is what a visualiser and a manifold both want.
	const std::vector<Vector3> corners = BoxCorners(1.0f);
	const ConvexHull hull = BuildConvexHull(corners);

	CHECK(hull.Solid());
	CHECK(hull.Points.size() == 8);
	CHECK(hull.Faces.size() == 6);
	for (const HullFace &face : hull.Faces) {
		CHECK(face.IndexCount == 4);
	}

	CHECK(hull.Bounds.Minimum.X == Approx(-1.0f));
	CHECK(hull.Bounds.Maximum.Z == Approx(1.0f));
}

TEST_CASE("interior points are discarded", "[convexhull]") {
	// **Most of what the builder is for.** A support query is a scan, so the
	// cost of every narrow-phase question is the length of `Points` - and a
	// baked mesh is mostly interior vertices.
	std::vector<Vector3> cloud = BoxCorners(1.0f);
	for (int step = 0; step < 200; step++) {
		const auto drift = static_cast<float>(step) * 0.004f - 0.4f;
		cloud.push_back(Vector3{drift, drift * 0.5f, -drift * 0.25f});
	}

	const ConvexHull hull = BuildConvexHull(cloud);
	CHECK(hull.Points.size() == 8);
	CHECK(Encloses(hull, cloud, 1e-3f));
}

TEST_CASE("a support query answers the cloud, not the hull's own corners", "[convexhull]") {
	// The property everything else rests on: the support of a point set and the
	// support of its hull are the same number, so a coarse build costs a worse
	// manifold and never a missed contact.
	const std::vector<Vector3> cloud = BoxCorners(2.0f);
	const ConvexHull hull = BuildConvexHull(cloud);

	const Vector3 directions[] = {
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, -1.0f, 0.0f},
		Vector3{1.0f, 1.0f, 1.0f},
		Vector3{-0.3f, 0.7f, -0.2f},
	};

	for (const Vector3 &direction : directions) {
		float furthest = -std::numeric_limits<float>::infinity();
		for (const Vector3 &point : cloud) {
			furthest = std::max(furthest, point.Dot(direction));
		}
		CHECK(SupportDistance(hull, direction) == Approx(furthest));
		CHECK(SupportPoint(hull, direction).Dot(direction) == Approx(furthest));
	}
}

TEST_CASE("every face points outward", "[convexhull]") {
	// A face wound the wrong way is a plane whose "outside" is the inside, and
	// the symptom is a shape that repels along one face and swallows along
	// another - which reads as the solver being unstable rather than as a
	// winding mistake.
	const ConvexHull hull = BuildConvexHull(BoxCorners(1.5f));
	REQUIRE(hull.Solid());

	Vector3 centre;
	for (const Vector3 &point : hull.Points) {
		centre = centre + point;
	}
	centre = centre * (1.0f / static_cast<float>(hull.Points.size()));

	for (const HullFace &face : hull.Faces) {
		CHECK(face.Normal.Dot(centre) < face.Offset);

		// And the winding agrees with the stored normal, which is what a
		// triangle fan for drawing relies on.
		const Vector3 &a = hull.Points[hull.Loops[face.FirstIndex]];
		const Vector3 &b = hull.Points[hull.Loops[face.FirstIndex + 1]];
		const Vector3 &c = hull.Points[hull.Loops[face.FirstIndex + 2]];
		CHECK((b - a).Cross(c - a).Unit().Dot(face.Normal) > 0.9f);
	}
}

TEST_CASE("a tetrahedron keeps its four triangles", "[convexhull]") {
	// The merge must not join faces that only nearly share a plane. Four
	// triangles at real angles to each other is the case that would fail if the
	// plane test compared normals without comparing offsets, or compared
	// neither closely enough.
	const std::vector<Vector3> cloud{
		Vector3{0.0f, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 1.0f, 0.0f},
		Vector3{0.0f, 0.0f, 1.0f},
	};

	const ConvexHull hull = BuildConvexHull(cloud);
	CHECK(hull.Solid());
	CHECK(hull.Points.size() == 4);
	CHECK(hull.Faces.size() == 4);
}

TEST_CASE("two parallel faces are not merged into one", "[convexhull]") {
	// The half of the plane test that is easy to leave out. The top and the
	// bottom of a box have normals that differ only in sign, so a merge keyed on
	// `abs(dot)` joins them - and the result is one face whose boundary is two
	// disjoint squares, which does not chain and falls back to triangles.
	const ConvexHull hull = BuildConvexHull(BoxCorners(1.0f));
	REQUIRE(hull.Faces.size() == 6);

	size_t upward = 0;
	size_t downward = 0;
	for (const HullFace &face : hull.Faces) {
		upward += face.Normal.Y > 0.9f ? 1 : 0;
		downward += face.Normal.Y < -0.9f ? 1 : 0;
	}
	CHECK(upward == 1);
	CHECK(downward == 1);
}

TEST_CASE("a flat cloud keeps its points and grows no faces", "[convexhull]") {
	// **The ordinary case, not the hostile one.** A baked mesh is very often a
	// single quad or a plane, and the contract is that the result still answers
	// every support query exactly - `Solid()` is how a caller asks whether there
	// is a face to draw or a plane to separate along.
	const std::vector<Vector3> flat{
		Vector3{-1.0f, 0.0f, -1.0f},
		Vector3{1.0f, 0.0f, -1.0f},
		Vector3{1.0f, 0.0f, 1.0f},
		Vector3{-1.0f, 0.0f, 1.0f},
		Vector3{0.0f, 0.0f, 0.0f},
	};

	const ConvexHull hull = BuildConvexHull(flat);
	CHECK_FALSE(hull.Solid());
	CHECK(hull.Faces.empty());
	CHECK(hull.Points.size() == 5);
	CHECK(SupportDistance(hull, Vector3{1.0f, 0.0f, 0.0f}) == Approx(1.0f));
	CHECK(SupportDistance(hull, Vector3{0.0f, 1.0f, 0.0f}) == Approx(0.0f));
	CHECK(hull.Bounds.Maximum.Y == Approx(0.0f));
}

TEST_CASE("a line, a point and nothing all build something answerable", "[convexhull]") {
	// Each of these reaches the builder from a real file, and each of them used
	// to be a division by a zero-length edge.
	const std::vector<Vector3> line{Vector3{-1.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}};
	const ConvexHull straight = BuildConvexHull(line);
	CHECK_FALSE(straight.Solid());
	CHECK(SupportDistance(straight, Vector3{1.0f, 0.0f, 0.0f}) == Approx(1.0f));

	const std::vector<Vector3> one{Vector3{3.0f, 4.0f, 5.0f}};
	const ConvexHull dot = BuildConvexHull(one);
	CHECK(dot.Points.size() == 1);
	CHECK(SupportPoint(dot, Vector3{-1.0f, -1.0f, -1.0f}) == Vector3{3.0f, 4.0f, 5.0f});

	const ConvexHull nothing = BuildConvexHull({});
	CHECK(nothing.Points.empty());
	CHECK(SupportPoint(nothing, Vector3{1.0f, 0.0f, 0.0f}) == Vector3::Zero);
	CHECK(SupportDistance(nothing, Vector3{1.0f, 0.0f, 0.0f}) == 0.0f);
}

TEST_CASE("coincident points are welded before anything counts them", "[convexhull]") {
	// A mesh whose vertices were split for texture seams has three copies of
	// every corner. A builder that treated them as three points would spend its
	// seed search deciding they are the same one, and would report a box as
	// twenty-four corners.
	std::vector<Vector3> seams;
	for (const Vector3 &corner : BoxCorners(1.0f)) {
		seams.push_back(corner);
		seams.push_back(corner);
		seams.push_back(corner);
	}

	const ConvexHull hull = BuildConvexHull(seams);
	CHECK(hull.Points.size() == 8);
	CHECK(hull.Faces.size() == 6);
}

TEST_CASE("a near-coincident pair welds across a cell boundary", "[convexhull]") {
	// **The case the weld grid can get wrong and the scan could not.** Two points
	// closer together than the weld can still land in different cells, and a grid
	// that only looked in its own would keep both. A cell is a whole number of welds
	// across, so each corner here is snapped onto a weld line and its twin sits a
	// quarter of a weld below it: whichever lines are cell edges, a pair on one is in
	// two cells.
	//
	// A flat cloud is used deliberately: a coplanar set has no faces, so every
	// surviving point is a corner and `Points.size()` is the welded count
	// itself rather than something a hull build could have discarded for its
	// own reasons.
	const float weld = engine::collision::HULL_WELD_DISTANCE;
	const std::vector<Vector3> quad{
		Vector3{-1.0f, 0.0f, -1.0f},
		Vector3{1.0f, 0.0f, -1.0f},
		Vector3{1.0f, 0.0f, 1.0f},
		Vector3{-1.0f, 0.0f, 1.0f},
	};

	std::vector<Vector3> pairs;
	for (const Vector3 &corner : quad) {
		const Vector3 onEdge{
			std::floor(corner.X / weld) * weld,
			0.0f,
			std::floor(corner.Z / weld) * weld,
		};
		pairs.push_back(onEdge);
		pairs.push_back(Vector3{onEdge.X - weld * 0.25f, 0.0f, onEdge.Z - weld * 0.25f});
	}

	const ConvexHull hull = BuildConvexHull(pairs);
	CHECK(hull.Points.size() == 4);
}

TEST_CASE("welding keeps the points a scan of every pair keeps", "[convexhull]") {
	// Clumps of points a little nearer and a little further than the weld, on each
	// side of zero and far from it, where a float has few digits left. Flat, so the
	// hull's points are the welded ones, and few enough that none is cut.
	const float weld = engine::collision::HULL_WELD_DISTANCE;
	uint32_t state = 1;
	const auto random = [&state] {
		state = state * 1664525u + 1013904223u;
		return static_cast<float>(state >> 8) / static_cast<float>(1u << 24) * 2.0f - 1.0f;
	};
	for (const float centre : {0.0f, -3.0f, 250.0f, -900.0f}) {
		for (int flat = 0; flat < 3; flat++) {
			std::vector<Vector3> cloud;
			for (int index = 0; index < 400; index++) {
				const float x = centre + (index % 2 == 0 ? 1.0f : -1.0f) + random() * weld * 1.5f;
				const float y = centre + (index % 4 < 2 ? 1.0f : -1.0f) + random() * weld * 1.5f;
				cloud.push_back(
					flat == 0	? Vector3{0.0f, x, y}
					: flat == 1 ? Vector3{x, 0.0f, y}
								: Vector3{x, y, 0.0f}
				);
			}
			std::vector<Vector3> scanned;
			for (const Vector3 &point : cloud)
				if (std::none_of(scanned.begin(), scanned.end(), [&](const Vector3 &seen) {
						return (seen - point).MagnitudeSquared() <= weld * weld;
					}))
					scanned.push_back(point);
			REQUIRE(scanned.size() > 4);
			REQUIRE(scanned.size() <= MAXIMUM_HULL_POINTS);

			const ConvexHull hull = BuildConvexHull(cloud);
			INFO("centre " << centre << ", flat axis " << flat);
			REQUIRE_FALSE(hull.Solid());
			CHECK(hull.Points == scanned);
		}
	}
}

TEST_CASE("points past the weld distance are both kept", "[convexhull]") {
	// The other side of the same boundary. Welding is a distance test and the
	// grid only decides which candidates to test, so a pair further apart than
	// the weld has to survive - otherwise the grid would be rounding geometry to
	// its own cells, which is a collider that does not match the model.
	const float weld = engine::collision::HULL_WELD_DISTANCE;
	const std::vector<Vector3> spread{
		Vector3{-1.0f, 0.0f, -1.0f},
		Vector3{1.0f, 0.0f, -1.0f},
		Vector3{1.0f, 0.0f, 1.0f},
		Vector3{-1.0f, 0.0f, 1.0f},
		Vector3{-1.0f + weld * 4.0f, 0.0f, -1.0f},
	};

	const ConvexHull hull = BuildConvexHull(spread);
	CHECK(hull.Points.size() == 5);
}

TEST_CASE("a large distinct cloud still welds", "[convexhull]") {
	// **The size the quadratic weld could not survive.** Every point here is
	// distinct, so the scan it replaced compared each against everything kept
	// before it - twenty thousand points is two hundred million distance tests,
	// which measured at over a tenth of a second inside the frame a model
	// arrived in. This case is here so the shape of that loop cannot come back
	// unnoticed; the assertion is on the answer, and the runner's timing on the
	// suite is what shows the cost.
	std::vector<Vector3> cloud;
	cloud.reserve(20000);
	for (uint32_t index = 0; index < 20000; index++) {
		// A deterministic spiral on a sphere - no two points coincide, and the
		// hull of it is the sphere.
		const float t = static_cast<float>(index) / 20000.0f;
		const float z = 1.0f - 2.0f * t;
		const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
		const float angle = static_cast<float>(index) * 2.399963f;
		cloud.push_back(Vector3{radius * std::cos(angle), radius * std::sin(angle), z});
	}

	const ConvexHull hull = BuildConvexHull(cloud);
	CHECK(hull.Points.size() > 3);
	CHECK(hull.Points.size() <= MAXIMUM_HULL_POINTS);
	CHECK(SupportDistance(hull, Vector3{1.0f, 0.0f, 0.0f}) == Approx(1.0f).margin(0.05f));
}

TEST_CASE("slivers neither tear a hull open nor multiply its faces", "[convexhull]") {
	// A facet used to be turned to face away from the seed's centre. A sliver's
	// plane can face anywhere, so some were turned against their neighbours, and
	// from there each corner added more facets than it took away: 2546 for this one
	// crystal, and past 14000 with corners still to come for two.
	const auto began = std::chrono::steady_clock::now();
	for (const int count : {1, 2, 3, 8}) {
		CAPTURE(count);
		const std::vector<Vector3> cloud = Crystals(count);
		const ConvexHull hull = BuildConvexHull(cloud);
		CheckClosed(hull);
		CHECK(Encloses(hull, hull.Points, 2e-4f));
		// Slivers cost no reach: what the corner cap leaves out is a chip.
		CHECK(Encloses(hull, cloud, 0.01f));

		// The other machine builds the same one.
		CHECK(hull_fixture::Canonical(BuildConvexHull(cloud)) == hull_fixture::Canonical(hull));
	}
	CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(2));

	// Any order of the points, and any size of the model. Three crystals at the
	// largest size reach the corner cap, which leaves points out by contract.
	for (const float size : {0.05f, 1.0f, 40.0f}) {
		std::vector<Vector3> cloud = Crystals(3);
		std::reverse(cloud.begin(), cloud.end());
		for (Vector3 &point : cloud)
			point = point * size;
		CAPTURE(size);
		const ConvexHull hull = BuildConvexHull(cloud);
		CheckClosed(hull);
		CHECK(Encloses(hull, hull.Points, std::max(0.001f * size, 2e-4f)));
	}
}

TEST_CASE("a sliver that tilts without turning cuts nothing off", "[convexhull]") {
	// A shard in tenths of a millimetre, every point a corner of it. Grown in this
	// order no facet faces the inside and the surface closes, and yet one plane
	// tilts enough to leave a corner 11 mm outside.
	constexpr int SHARD[][3] = {{-308, 1014, -524}, {-236, 2420, -272}, {480, 15, -323},
								{480, 5, -325},		{-51, 5, -565},		{-950, 1011, -355},
								{-662, 2302, -191}, {-355, 2805, -186}, {-295, 2565, -250},
								{-374, 1016, -527}, {-375, 1011, -528}, {-413, -2385, -103},
								{-856, -412, 154},	{-1037, 444, -7},	{-1025, 444, -272},
								{-859, -312, -295}, {-811, -440, 203},	{-334, -2558, -73},
								{-178, -2806, -81}, {-110, -2588, -25}, {-243, -440, 339}};
	std::vector<Vector3> cloud;
	for (const auto &corner : SHARD) {
		cloud.push_back(
			Vector3{
				static_cast<float>(corner[0]) * 1e-4f,
				static_cast<float>(corner[1]) * 1e-4f,
				static_cast<float>(corner[2]) * 1e-4f,
			}
		);
	}
	const ConvexHull hull = BuildConvexHull(cloud);
	CheckClosed(hull);
	CHECK(Encloses(hull, cloud, 2e-4f));
}

TEST_CASE("a point that is not a number never reaches the build", "[convexhull]") {
	// One infinity makes every plane test meaningless: the offset becomes a NaN,
	// every point compares "not outside" against it, and the result is a hull
	// that swallows the world without anything having failed.
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float huge = std::numeric_limits<float>::infinity();

	std::vector<Vector3> cloud = BoxCorners(1.0f);
	cloud.push_back(Vector3{nan, 0.0f, 0.0f});
	cloud.push_back(Vector3{0.0f, huge, 0.0f});

	const ConvexHull hull = BuildConvexHull(cloud);
	CHECK(hull.Points.size() == 8);
	CHECK(hull.Bounds.Maximum.Y == Approx(1.0f));
}

TEST_CASE("a cloud past the point cap stops growing", "[convexhull]") {
	// A support query is linear in the point count and runs several times per
	// contact per iteration, so an unbounded hull is not a detailed collider, it
	// is a frame that does not finish.
	std::vector<Vector3> sphere;
	for (int index = 0; index < 4000; index++) {
		// A deterministic spiral over the sphere - every point is a corner of
		// its own hull, which is the worst case the cap exists for.
		const auto step = static_cast<float>(index);
		const float y = 1.0f - 2.0f * step / 3999.0f;
		const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
		const float angle = step * 2.39996f;
		sphere.push_back(Vector3{radius * std::cos(angle), y, radius * std::sin(angle)});
	}

	const ConvexHull hull = BuildConvexHull(sphere);
	CHECK(hull.Points.size() <= MAXIMUM_HULL_POINTS);
	CHECK(hull.Solid());
}

TEST_CASE("two builds of one cloud agree", "[convexhull]") {
	// **Deterministic, which is what lets a baked hull be compared between
	// machines.** Quickhull is usually written to take the furthest outside
	// point next, which makes the result depend on a floating-point maximum;
	// this one takes them in input order for exactly that reason.
	std::vector<Vector3> cloud;
	for (int index = 0; index < 300; index++) {
		const auto step = static_cast<float>(index);
		cloud.push_back(Vector3{std::sin(step), std::cos(step * 1.7f), std::sin(step * 0.3f)});
	}

	const ConvexHull first = BuildConvexHull(cloud);
	const ConvexHull second = BuildConvexHull(cloud);

	REQUIRE(first.Points.size() == second.Points.size());
	for (size_t index = 0; index < first.Points.size(); index++) {
		CHECK(first.Points[index] == second.Points[index]);
	}
	REQUIRE(first.Loops.size() == second.Loops.size());
	for (size_t index = 0; index < first.Loops.size(); index++) {
		CHECK(first.Loops[index] == second.Loops[index]);
	}
}

TEST_CASE("the hull encloses the cloud it was built from", "[convexhull]") {
	// The one property that makes the whole thing a hull rather than a shape
	// near one. Checked over a cloud with no symmetry, because a box passes this
	// even when the horizon walk is wrong.
	std::vector<Vector3> cloud;
	for (int index = 0; index < 120; index++) {
		const auto step = static_cast<float>(index);
		cloud.push_back(
			Vector3{
				std::sin(step * 0.7f) * 2.0f,
				std::cos(step * 1.1f) * 0.5f,
				std::sin(step * 1.9f + 1.0f) * 1.25f,
			}
		);
	}

	const ConvexHull hull = BuildConvexHull(cloud);
	REQUIRE(hull.Solid());
	CHECK(Encloses(hull, cloud, 1e-3f));
}

TEST_CASE(
	"full hull topology matches independent analytic clouds across ordered permutations", "[convexhull]"
) {
	CHECK_NOTHROW(hull_fixture::Preflight());
}

TEST_CASE(
	"weld representatives preserve authored order through overlapping "
	"neighborhoods",
	"[convexhull]"
) {
	const float weld = engine::collision::HULL_WELD_DISTANCE;
	std::vector<Vector3> cloud;
	std::vector<Vector3> expected;
	SECTION("a dropped bridge does not weld later points") {
		cloud = {{0, 0, 0}, {weld * .75f, 0, 0}, {weld * 1.5f, 0, 0}};
		expected = {cloud[0], cloud[2]};
	}
	SECTION("a newer same-cell member cannot hide an older nearby representative") {
		cloud = {
			{weld * .05f, weld * .05f, weld * .05f},
			{weld * .95f, weld * .95f, weld * .95f},
			{weld * .1f, weld * .05f, weld * .05f}
		};
		expected = {cloud[0], cloud[1]};
	}
	const auto first = BuildConvexHull(cloud);
	REQUIRE_FALSE(first.Solid());
	REQUIRE(first.Points.size() == expected.size());
	for (size_t index = 0; index < expected.size(); ++index) {
		CHECK(first.Points[index].X == expected[index].X);
		CHECK(first.Points[index].Y == expected[index].Y);
		CHECK(first.Points[index].Z == expected[index].Z);
	}
	// Reordering can choose different representatives. Check each complete
	// ordered result against the independent quadratic first-match oracle.
	std::reverse(cloud.begin(), cloud.end());
	hull_fixture::Input reversed;
	reversed.Points = cloud;
	reversed.Flat = true;
	CHECK_NOTHROW(hull_fixture::Verify(reversed, BuildConvexHull(cloud)));
}
