// What painting a surface, asking for its weight and scattering over it cost.
//
// The ground is a mesh of 32,768 triangles, 256 metres on a side, because a
// block hides the triangle search every real hill pays for.

#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/testing/Bench.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.bench.surfacemasks")

namespace {
	using engine::core::Name;
	using engine::core::Vector3;
	using namespace engine::scene;

	constexpr uint32_t SIDE = 128;
	constexpr float SPAN = 256.0f;

	float HeightAt(float x, float z) {
		return 6.0f * std::sin(x * 0.05f) * std::cos(z * 0.04f);
	}

	struct PaintedHill {
		engine::ecs::Store Store{"bench.surfacemasks"};
		engine::ecs::Entity Hill;
		Name Mask{"bench.Grass"};
		std::vector<MaskStamp> Stroke;

		PaintedHill() {
			RegisterSceneClasses();
			std::vector<Vector3> corners;
			std::vector<uint32_t> triangles;
			for (uint32_t row = 0; row <= SIDE; row++)
				for (uint32_t column = 0; column <= SIDE; column++) {
					const float x = (float(column) / SIDE - 0.5f) * SPAN,
								z = (float(row) / SIDE - 0.5f) * SPAN;
					corners.push_back({x, HeightAt(x, z), z});
				}
			for (uint32_t row = 0; row < SIDE; row++)
				for (uint32_t column = 0; column < SIDE; column++) {
					const uint32_t at = row * (SIDE + 1) + column, below = at + SIDE + 1;
					triangles.insert(triangles.end(), {at, below, at + 1, at + 1, below, below + 1});
				}
			const Name mesh("bench.hill");
			engine::collision::TriangleMesh ground = engine::collision::BuildTriangleMesh(corners, triangles);
			const engine::core::AABB box = ground.Bounds;
			CollisionShapes shapes;
			shapes.SetMesh(mesh, std::move(ground));
			Store.SetResource(std::move(shapes));

			PartDesc desc;
			desc.Size = box.Maximum - box.Minimum;
			desc.Mesh = mesh;
			Hill = MakePart(Store, desc);
			FillSurface(Store, Hill, Mask);
			for (int step = 0; step < 100; step++) {
				const float x = float(step) - 50.0f;
				Stroke.push_back({{x, HeightAt(x, 0.0f), 0.0f}, {0.0f, 1.0f, 0.0f}});
			}
		}
	};

	PaintedHill &Hill() {
		static PaintedHill hill;
		return hill;
	}
}

// Each round clears first, because a second press on the same place changes
// nothing.
BENCH("mask paint one stamp of 4 m on a 256 m hill", 100) {
	PaintedHill &world = Hill();
	const Name mask("bench.Dab");
	const MaskBrush brush{.Mask = mask, .Radius = 4.0f};
	for (int round = 0; round < 100; round++) {
		ClearSurface(world.Store, world.Hill, mask);
		engine::testing::Consume(
			PaintSurfaces(world.Store, brush, std::span(world.Stroke).first(1), {&world.Hill, 1}).Surfaces
		);
	}
	ClearSurface(world.Store, world.Hill, mask);
}

BENCH("mask paint a 100 m stroke of 100 stamps, 4 m, on a 256 m hill", 10) {
	PaintedHill &world = Hill();
	const Name mask("bench.Stroke");
	const MaskBrush brush{.Mask = mask, .Radius = 4.0f};
	for (int round = 0; round < 10; round++) {
		ClearSurface(world.Store, world.Hill, mask);
		engine::testing::Consume(PaintSurfaces(world.Store, brush, world.Stroke, {&world.Hill, 1}).Surfaces);
	}
	ClearSurface(world.Store, world.Hill, mask);
}

BENCH("mask fill a 256 m hill", 1) {
	PaintedHill &world = Hill();
	const Name mask("bench.Fill");
	engine::testing::Consume(FillSurface(world.Store, world.Hill, mask).Surfaces);
	ClearSurface(world.Store, world.Hill, mask);
}

BENCH_PER_ITEM("mask sample at a known normal", 10'000) {
	const PaintedHill &world = Hill();
	float sum = 0.0f;
	for (int at = 0; at < 10'000; at++) {
		const float x = float(at % 100) - 50.0f, z = float(at / 100) - 50.0f;
		sum += SampleSurfaceMask(
			world.Store, world.Hill, world.Mask, {x, HeightAt(x, z), z}, {0.0f, 1.0f, 0.0f}
		);
	}
	engine::testing::Consume(sum);
}

BENCH_PER_ITEM("mask sample that finds the surface itself", 10'000) {
	const PaintedHill &world = Hill();
	float sum = 0.0f;
	for (int at = 0; at < 10'000; at++) {
		const float x = float(at % 100) - 50.0f, z = float(at / 100) - 50.0f;
		sum += SampleSurfaceMask(world.Store, world.Hill, world.Mask, {x, HeightAt(x, z), z});
	}
	engine::testing::Consume(sum);
}

namespace {
	// One row per spacing, so points per second can be told from the cost of
	// walking the triangles.
	//
	// @param least Fewer points than this and the row would time something else.
	void Scatter(float spacing, float side, size_t least) {
		const PaintedHill &world = Hill();
		static std::vector<SurfacePoint> points;
		ScatterRequest request;
		request.Spacing = spacing;
		request.Bounds.Minimum = {-side * 0.5f, -1e6f, -side * 0.5f};
		request.Bounds.Maximum = {side * 0.5f, 1e6f, side * 0.5f};
		const size_t count = ScatterMask(world.Store, world.Mask, request, points);
		if (count < least) std::abort();
		engine::testing::Consume(count);
	}
}

// About 0.53 points in a square of the spacing, so these two give close to
// 10,000 and 1,000 points.
BENCH("mask scatter 10,000 points at 1.86 m over a 256 m hill", 1) {
	Scatter(1.86f, SPAN, 9'500);
}

BENCH("mask scatter 1,000 points at 0.73 m in one 32 m box", 1) {
	Scatter(0.73f, 32.0f, 950);
}

// What the Studio overlay asks for each time the view moves.
BENCH("mask overlay cells in a 64 m box", 1) {
	const PaintedHill &world = Hill();
	static std::vector<MaskCell> cells;
	cells.clear();
	CollectMaskCells(
		world.Store,
		world.Hill,
		world.Mask,
		{{-32.0f, -100.0f, -32.0f}, {32.0f, 100.0f, 32.0f}},
		1u << 15,
		cells
	);
	if (cells.size() < 16'000) std::abort();
	engine::testing::Consume(cells.size());
}
