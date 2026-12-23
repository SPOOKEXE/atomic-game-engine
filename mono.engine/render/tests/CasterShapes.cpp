// The coarse copies heavy meshes cast into the sun's wide maps: that each covers about
// as much as its mesh, takes far fewer triangles, and is refused when it cannot do both.
//
// Headless. A copy is arithmetic on a mesh.

#include "nodes/CasterShapes.hpp"

#include "foliage/FoliageShapes.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.castershapes")

namespace {
	GeometryMesh ShapeOf(const test::FoliageShape &shape) {
		GeometryMesh mesh;
		for (const assets::MeshVertex &vertex : shape.Mesh.Vertices)
			mesh.Positions.emplace_back(vertex.Position[0], vertex.Position[1], vertex.Position[2]);
		mesh.Indices = shape.Mesh.Indices;
		return mesh;
	}

	float OutlineOf(const GeometryMesh &mesh, const test::FoliageShape &within) {
		const core::Vector3 low = within.Mesh.Minimum, size = within.Mesh.Maximum - low;
		return CasterOutline(mesh, {low.X, low.Y, low.Z}, std::max({size.X, size.Y, size.Z}));
	}
}

TEST_CASE("an outline is what a mesh covers from its three sides", "[render][shadow]") {
	test::FoliageShape box;
	box.Box({-1.0f, -2.0f, -4.0f}, {1.0f, 2.0f, 4.0f}, {1.0f, 1.0f, 1.0f});
	box.Finish();
	// Four by eight, two by eight and two by four.
	CHECK(OutlineOf(ShapeOf(box), box) == Catch::Approx(32.0f + 16.0f + 8.0f).epsilon(0.02));
}

TEST_CASE("a coarse caster covers as much as its mesh or is refused", "[render][shadow]") {
	const auto check = [](const char *name, const test::FoliageShape &shape, bool must) {
		const GeometryMesh whole = ShapeOf(shape);
		for (const uint32_t cells : CasterShapes::CELLS) {
			const GeometryMesh coarse = CoarseCaster(whole, cells);
			INFO(
				name << " in " << cells << " cells: " << coarse.Indices.size() / 3 << " of "
					 << whole.Indices.size() / 3 << " triangles"
			);
			if (must) CHECK_FALSE(coarse.Indices.empty());
			if (coarse.Indices.empty()) continue;
			CHECK(coarse.Indices.size() * 4 <= whole.Indices.size());
			const float share = OutlineOf(coarse, shape) / OutlineOf(whole, shape);
			CHECK(share >= 0.92f);
			CHECK(share <= 1.2f);
		}
	};
	check("a tree", test::FoliageTreeShape(9), true);
	check("a ring", test::FoliageRingShape(), true);
	// Its bars are far thinner than a cell of a cheap copy.
	check("a tower of bars", test::FoliageTowerShape(), false);
	CHECK(CoarseCaster({}, 7).Indices.empty());
}
