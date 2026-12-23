#include <engine/collision/TriangleMesh.hpp>
#include <engine/collision/TriangleSweep.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <numeric>
#include <vector>

TEST_SUITE_ID("engine.collision.trianglemesh")
TEST_DEPENDS("engine.core.types.vector3")
TEST_DEPENDS("engine.core.types.aabb")

using Catch::Approx;
using engine::collision::BuildTriangleMesh;
using engine::collision::OverlapTriangles;
using engine::collision::TriangleMesh;
using engine::core::AABB;
using engine::core::Vector3;
using engine::core::math::Triangle;

namespace {
	// A flat grid of quads on the XZ plane, `side` quads on an edge, each one
	// metre across, with its corner at the origin.
	TriangleMesh Ground(uint32_t side) {
		std::vector<Vector3> vertices;
		for (uint32_t z = 0; z <= side; z++) {
			for (uint32_t x = 0; x <= side; x++) {
				vertices.push_back(Vector3{static_cast<float>(x), 0.0f, static_cast<float>(z)});
			}
		}

		std::vector<uint32_t> indices;
		for (uint32_t z = 0; z < side; z++) {
			for (uint32_t x = 0; x < side; x++) {
				const uint32_t corner = z * (side + 1) + x;
				indices.push_back(corner);
				indices.push_back(corner + side + 1);
				indices.push_back(corner + 1);
				indices.push_back(corner + 1);
				indices.push_back(corner + side + 1);
				indices.push_back(corner + side + 2);
			}
		}

		return BuildTriangleMesh(vertices, indices);
	}

	AABB Around(const Vector3 &centre, float half) {
		return AABB{
			Vector3{centre.X - half, centre.Y - half, centre.Z - half},
			Vector3{centre.X + half, centre.Y + half, centre.Z + half},
		};
	}
}

TEST_CASE("a mesh keeps its triangles and derives its bound", "[trianglemesh]") {
	const TriangleMesh mesh = Ground(4);
	CHECK(mesh.TriangleCount() == 32);
	CHECK(mesh.TriangleBounds.size() == 32);
	CHECK_FALSE(mesh.Hierarchy.empty());
	CHECK(mesh.HierarchyTriangles.size() == 32);
	CHECK(mesh.Bounds.Minimum == Vector3::Zero);
	CHECK(mesh.Bounds.Maximum == Vector3{4.0f, 0.0f, 4.0f});
}

TEST_CASE("an index past the end drops its triangle", "[trianglemesh]") {
	// The one failure here that is not merely a bad answer - it is a read of
	// somebody else's memory, from a file.
	const std::vector<Vector3> vertices{
		Vector3{0.0f, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 0.0f, 1.0f},
	};
	const std::vector<uint32_t> indices{0, 1, 2, 0, 1, 99};

	const TriangleMesh mesh = BuildTriangleMesh(vertices, indices);
	CHECK(mesh.TriangleCount() == 1);
}

TEST_CASE("a degenerate triangle drops out", "[trianglemesh]") {
	// A contact against a triangle with no area has a normal of NaN, and one
	// NaN in a velocity is a body that leaves the world and never comes back.
	//
	// **Three collinear corners, not two equal ones**, because that is the case
	// a check for repeated indices misses.
	const std::vector<Vector3> vertices{
		Vector3{0.0f, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{2.0f, 0.0f, 0.0f},
		Vector3{0.0f, 0.0f, 1.0f},
	};
	const std::vector<uint32_t> indices{0, 1, 2, 0, 1, 3};

	const TriangleMesh mesh = BuildTriangleMesh(vertices, indices);
	CHECK(mesh.TriangleCount() == 1);
}

TEST_CASE("a vertex that is not a number drops its triangle", "[trianglemesh]") {
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const std::vector<Vector3> vertices{
		Vector3{0.0f, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 0.0f, 1.0f},
		Vector3{nan, nan, nan},
	};
	const std::vector<uint32_t> indices{0, 1, 2, 0, 1, 3};

	const TriangleMesh mesh = BuildTriangleMesh(vertices, indices);
	CHECK(mesh.TriangleCount() == 1);

	// **And the bound is the union of the triangles that survived**, not of the
	// vertices - a vertex no live triangle names is not part of this collider,
	// and a NaN in the bound is a shape the broad phase cannot reason about.
	CHECK(mesh.Bounds.Maximum.X == Approx(1.0f));
}

TEST_CASE("a stray index loses only the tail", "[trianglemesh]") {
	// A file with one stray index is a file with one stray index; refusing the
	// whole model over it is the less useful answer, and is not what
	// `assets::MeshData` does either.
	const std::vector<Vector3> vertices{
		Vector3{0.0f, 0.0f, 0.0f},
		Vector3{1.0f, 0.0f, 0.0f},
		Vector3{0.0f, 0.0f, 1.0f},
	};
	const std::vector<uint32_t> indices{0, 1, 2, 0, 1};

	CHECK(BuildTriangleMesh(vertices, indices).TriangleCount() == 1);
}

TEST_CASE("an overlap reports the triangles under the box and no others", "[trianglemesh]") {
	const TriangleMesh mesh = Ground(8);

	uint32_t found[64] = {};
	const size_t written = OverlapTriangles(mesh, Around(Vector3{0.5f, 0.0f, 0.5f}, 0.4f), found);

	// The two triangles of the first quad, and nothing from the quads beside it.
	REQUIRE(written == 2);
	CHECK(found[0] == 0);
	CHECK(found[1] == 1);

	// Ascending, which is what lets a caller merge the answer against a list
	// ordered the same way rather than search it.
	CHECK(found[0] < found[1]);
}

TEST_CASE("an overlap nowhere near the mesh costs one box test", "[trianglemesh]") {
	// Not observable as a count, but the answer is: the whole-mesh bound is
	// tested before any triangle is.
	const TriangleMesh mesh = Ground(8);

	uint32_t found[8] = {};
	CHECK(OverlapTriangles(mesh, Around(Vector3{500.0f, 500.0f, 500.0f}, 1.0f), found) == 0);
	CHECK(OverlapTriangles(mesh, Around(Vector3{4.0f, 40.0f, 4.0f}, 1.0f), found) == 0);
}

TEST_CASE("an overlap stops at the span it was given", "[trianglemesh]") {
	// The output span is the caller's and is often on the stack, so overrunning
	// it is the one outcome that is not a wrong answer.
	const TriangleMesh mesh = Ground(8);

	uint32_t found[3] = {};
	CHECK(OverlapTriangles(mesh, mesh.Bounds, found) == 3);
	CHECK(found[0] == 0);
	CHECK(found[1] == 1);
	CHECK(found[2] == 2);
}

TEST_CASE("hierarchy overlap matches a complete bounds scan", "[trianglemesh]") {
	const TriangleMesh mesh = Ground(32);
	const AABB query = Around(Vector3{17.25f, 0.0f, 11.75f}, 3.4f);
	std::vector<uint32_t> expected;
	for (size_t triangle = 0; triangle < mesh.TriangleBounds.size(); triangle++) {
		if (mesh.TriangleBounds[triangle].Overlaps(query)) {
			expected.push_back(static_cast<uint32_t>(triangle));
		}
	}
	std::vector<uint32_t> found(expected.size());
	const size_t written = OverlapTriangles(mesh, query, found);
	found.resize(written);
	CHECK(found == expected);

	// Asked for all of them, it needs no size and forgets what was there.
	std::vector<uint32_t> all{7, 7, 7};
	engine::collision::CollectOverlaps(mesh, query, all);
	CHECK(all == expected);
	engine::collision::CollectOverlaps(mesh, mesh.Bounds, all);
	CHECK(all.size() == mesh.TriangleCount());
	engine::collision::CollectOverlaps(mesh, Around(Vector3{500.0f, 500.0f, 500.0f}, 1.0f), all);
	CHECK(all.empty());
}

TEST_CASE("a sweep visits what its path meets and nothing past where it is told to stop", "[trianglemesh]") {
	const TriangleMesh mesh = Ground(40);
	const AABB box = Around(Vector3{2.5f, 0.5f, 3.5f}, 0.3f);
	const auto sweep = [&](const Vector3 &direction, float distance, auto &&visit) {
		std::vector<uint32_t> met;
		engine::collision::SweepTriangles(mesh, box, direction, distance, [&](uint32_t index, float entry) {
			met.push_back(index);
			return visit(entry);
		});
		std::ranges::sort(met);
		return met;
	};
	// Level above the ground, down onto it, and standing still in it.
	CHECK(sweep(Vector3::XAxis, 30.0f, [](float) { return 30.0f; }).empty());
	const Vector3 slant = Vector3{0.95f, -0.02f, 0.3f}.Unit();
	const auto all = sweep(slant, 30.0f, [](float) { return 30.0f; });
	std::vector<uint32_t> expected;
	for (uint32_t index = 0; index < mesh.TriangleCount(); index++) {
		const auto window = engine::core::math::raycast::BoxWindow(
			{box.Centre(), slant},
			engine::core::math::raycast::Reciprocal{slant},
			AABB{
				mesh.TriangleBounds[index].Minimum - box.Size() * 0.5f,
				mesh.TriangleBounds[index].Maximum + box.Size() * 0.5f
			},
			30.0f
		);
		if (window.Touched) expected.push_back(index);
	}
	CHECK(expected.size() > 64);
	CHECK(all == expected);
	// The first one ends the walk, but for those that begin at the same place.
	float nearest = 30.0f;
	const auto few = sweep(slant, 30.0f, [&](float entry) { return nearest = std::min(nearest, entry); });
	CHECK(few.size() >= 1);
	CHECK(few.size() < 12);
	CHECK(sweep(slant, 1.0f, [](float) { return 1.0f; }).empty());
	CHECK(sweep(Vector3::Zero, 0.0f, [](float) { return 0.0f; }).empty());
}

TEST_CASE("an empty mesh answers nothing rather than reading past its arrays", "[trianglemesh]") {
	const TriangleMesh mesh = BuildTriangleMesh({}, {});
	CHECK(mesh.TriangleCount() == 0);

	uint32_t found[4] = {};
	CHECK(OverlapTriangles(mesh, Around(Vector3::Zero, 10.0f), found) == 0);
}

TEST_CASE("median hierarchy preserves the canonical full-sort layout", "[trianglemesh]") {
	for (const uint32_t side : {1u, 2u, 3u, 7u, 16u, 64u}) {
		const auto ground = Ground(side);
		if (side == 64) {
			CHECK(ground.Hierarchy.size() == 4095);
			CHECK(ground.Hierarchy.capacity() == 4095);
		}
		for (const bool folded : {false, true}) {
			CAPTURE(side, folded);
			auto vertices = ground.Vertices;
			if (folded) {
				for (size_t index = 0; index < vertices.size(); ++index) {
					vertices[index].Y = float((index * 7919) % 37) / 8;
					vertices[index].X = float(index % 7);
				}
			}
			const auto mesh = BuildTriangleMesh(vertices, ground.Indices);
			std::vector<uint32_t> sorted(mesh.TriangleCount());
			std::iota(sorted.begin(), sorted.end(), 0u);
			uint32_t nextNode = 0;
			const auto visit = [&](auto &&self, size_t begin, size_t end) -> void {
				REQUIRE(nextNode < mesh.Hierarchy.size());
				const auto &node = mesh.Hierarchy[nextNode++];
				auto bounds = mesh.TriangleBounds[sorted[begin]];
				const auto first = (bounds.Minimum + bounds.Maximum) * .5f;
				AABB centres{first, first};
				for (size_t index = begin + 1; index < end; ++index) {
					const auto &triangle = mesh.TriangleBounds[sorted[index]];
					bounds = bounds.Union(triangle);
					const auto centre = (triangle.Minimum + triangle.Maximum) * .5f;
					centres = centres.Union({centre, centre});
				}
				CHECK(node.Bounds.Minimum == bounds.Minimum);
				CHECK(node.Bounds.Maximum == bounds.Maximum);
				if (end - begin <= 4) {
					CHECK(node.First == begin);
					CHECK(node.Count == end - begin);
					for (size_t index = begin; index < end; ++index)
						CHECK(mesh.HierarchyTriangles[index] == sorted[index]);
					return;
				}
				CHECK(node.Count == 0);
				const auto extent = centres.Size();
				const size_t axis = extent.X >= extent.Y && extent.X >= extent.Z ? 0
									: extent.Y >= extent.Z						 ? 1
																				 : 2;
				std::stable_sort(
					sorted.begin() + begin, sorted.begin() + end, [&](uint32_t left, uint32_t right) {
						const auto &a = mesh.TriangleBounds[left], &b = mesh.TriangleBounds[right];
						const auto aCentre = (a.Minimum + a.Maximum) * .5f,
								   bCentre = (b.Minimum + b.Maximum) * .5f;
						const float aValue = axis == 0 ? aCentre.X : axis == 1 ? aCentre.Y : aCentre.Z;
						const float bValue = axis == 0 ? bCentre.X : axis == 1 ? bCentre.Y : bCentre.Z;
						return aValue != bValue ? aValue < bValue : left < right;
					}
				);
				const size_t middle = begin + (end - begin) / 2;
				CHECK(node.Left == nextNode);
				self(self, begin, middle);
				CHECK(node.Right == nextNode);
				self(self, middle, end);
			};
			visit(visit, 0, sorted.size());
			CHECK(nextNode == mesh.Hierarchy.size());
		}
	}
}
