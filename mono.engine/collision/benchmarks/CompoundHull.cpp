// What one decomposition costs at bake, by shape and by triangle count. The
// triangle count should only cost the reading of the triangles: the cuts run on
// a grid whose size does not depend on it.
#include "../tests/fixtures/ConcaveMeshes.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/testing/Bench.hpp>

TEST_SUITE_ID("engine.collision.bench.compoundhull")

namespace {
	void Bake(const concave_fixture::Mesh &mesh) {
		const auto compound = engine::collision::BuildCompoundHull(mesh.Vertices, mesh.Indices);
		engine::testing::Consume(compound.Hulls.size());
	}
}

BENCH("Compound box 12 triangles", 1) {
	static const auto mesh = concave_fixture::Box({1.0f, 0.5f, 0.25f});
	Bake(mesh);
}
BENCH("Compound L 20 triangles", 1) {
	static const auto mesh = concave_fixture::Corner(2.0f, 0.5f, 0.7f);
	Bake(mesh);
}
BENCH("Compound torus 1536 triangles", 1) {
	static const auto mesh = concave_fixture::Torus(1.0f, 0.25f);
	Bake(mesh);
}
BENCH("Compound torus 98304 triangles", 1) {
	static const auto mesh = concave_fixture::Torus(1.0f, 0.25f, 384, 128);
	Bake(mesh);
}
BENCH("Compound bowl 1280 triangles", 1) {
	static const auto mesh = concave_fixture::Bowl(1.0f, 0.12f);
	Bake(mesh);
}
