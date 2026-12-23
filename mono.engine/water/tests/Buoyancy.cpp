// Shapes cut into cells, laid in still water.

#include "WaterWorld.hpp"

#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/Buoyancy.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>

TEST_SUITE_ID("engine.water.buoyancy")
TEST_DEPENDS("engine.water.field")

using namespace engine;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using water::testing::Calm;
using water::testing::WaterWorld;

TEST_CASE("cells hold the whole volume and wet it by depth", "[water][buoyancy]") {
	WaterWorld world;
	world.Lake({100.0f, 40.0f, 100.0f}, Calm());
	const water::WaterField field = water::CompileWater(world.Store, 0.0);
	std::vector<water::FloatCell> cells;
	for (const auto shape :
		 {scene::ShapeKind::Box,
		  scene::ShapeKind::Sphere,
		  scene::ShapeKind::Capsule,
		  scene::ShapeKind::Cylinder}) {
		scene::Collider collider;
		collider.Shape = shape;
		collider.Extent = {0.8f, 1.1f, 0.6f};
		if (shape == scene::ShapeKind::Sphere) collider.Extent = {0.8f, 0.8f, 0.8f};
		const float whole = scene::VolumeOf(collider);
		INFO("shape " << static_cast<int>(shape));
		water::CutIntoCells(collider, {}, ecs::NULL_ENTITY, cells);
		float held = 0.0f;
		for (const water::FloatCell &cell : cells)
			held += cell.Volume;
		CHECK_THAT(held, WithinRel(whole, 1.0e-4f));

		float last = 0.0f, jump = 0.0f;
		for (float height = 3.0f; height > -3.0f; height -= 0.02f) {
			const water::WetPart part = water::Submerge(field, core::CFrame{{0.0f, height, 0.0f}}, cells);
			CHECK(part.Submerged >= last - 1.0e-4f);
			jump = std::max(jump, part.Submerged - last);
			last = part.Submerged;
		}
		CHECK_THAT(last, WithinRel(whole, 1.0e-3f));
		// Never more in a step than the widest slice of it holds.
		CHECK(jump < whole * 0.05f);
		const water::WetPart half = water::Submerge(field, core::CFrame{}, cells);
		CHECK_THAT(half.Submerged, WithinRel(whole * 0.5f, 0.02f));
		CHECK(half.Centre.Y < 0.0f);
		CHECK_THAT(half.DisplacedMass, WithinRel(half.Submerged * 1000.0f, 1.0e-4f));
	}
}

TEST_CASE("a hull modelled away from its origin floats where it is drawn", "[water][buoyancy]") {
	WaterWorld world;
	// An open boat's floor and one side, four metres off the origin of its file.
	const core::Name boat("water_buoyancy.boat");
	const auto corners = [](const core::Vector3 &low, const core::Vector3 &high) {
		std::vector<core::Vector3> points;
		for (int corner = 0; corner < 8; corner++)
			points.push_back(
				{(corner & 1) != 0 ? high.X : low.X,
				 (corner & 2) != 0 ? high.Y : low.Y,
				 (corner & 4) != 0 ? high.Z : low.Z}
			);
		return points;
	};
	std::vector<core::Vector3> points = corners({4.0f, 0.0f, 0.0f}, {8.0f, 0.5f, 2.0f});
	const std::vector<core::Vector3> side = corners({4.0f, 0.5f, 0.0f}, {8.0f, 1.0f, 0.5f});
	points.insert(points.end(), side.begin(), side.end());
	std::vector<uint32_t> indices;
	for (const uint32_t first : {0u, 8u})
		for (const uint32_t index : {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
									 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5})
			indices.push_back(first + index);
	scene::CollisionShapes shapes;
	scene::BakeCollisionShapes(shapes, boat, points, indices);
	world.Store.SetResource(shapes);

	const ecs::Entity part = world.Store.Create();
	scene::Visual visual;
	visual.Mesh = boat;
	world.Store.Set(part, visual);
	scene::Collider collider;
	collider.Shape = scene::ShapeKind::Compound;
	collider.Geometry = boat;
	collider.Extent = {2.0f, 0.5f, 1.0f};
	world.Store.Set(part, scene::Bounds{collider.Extent});
	world.Store.Set(part, collider);
	scene::RefreshCompoundShapes(world.Store);
	scene::RefreshFittedShapes(world.Store);

	std::vector<water::FloatCell> cells;
	water::CutIntoCells(collider, scene::ColliderShapes(world.Store), part, cells);
	REQUIRE(cells.size() > 1);
	float held = 0.0f;
	core::Vector3 middle;
	for (const water::FloatCell &cell : cells) {
		held += cell.Volume;
		middle = middle + cell.Centre * cell.Volume;
		CHECK(std::fabs(cell.Centre.X) + cell.HalfSize.X < 2.01f);
		CHECK(std::fabs(cell.Centre.Y) + cell.HalfSize.Y < 0.51f);
		CHECK(std::fabs(cell.Centre.Z) + cell.HalfSize.Z < 1.01f);
	}
	CHECK_THAT(held, WithinRel(5.0f, 0.02f));
	CHECK_THAT(middle.X / held, WithinAbs(0.0, 0.05));
}

TEST_CASE("the push rights a tilted box and never adds energy", "[water][buoyancy]") {
	WaterWorld world;
	world.Lake({100.0f, 40.0f, 100.0f}, Calm());
	const water::WaterField field = water::CompileWater(world.Store, 0.0);
	scene::Collider collider;
	collider.Extent = {2.0f, 0.4f, 1.0f};
	std::vector<water::FloatCell> cells;
	water::CutIntoCells(collider, {}, ecs::NULL_ENTITY, cells);
	// Turned about X: the low side is the deeper one, so it is pushed harder.
	const core::CFrame tilted = core::CFrame::Angles(0.2f, 0.0f, 0.0f);
	const water::WetPart part = water::Submerge(field, tilted, cells);
	const core::Vector3 moment = part.Centre.Cross({0.0f, part.DisplacedMass * 9.81f, 0.0f});
	CHECK(moment.X < 0.0f);

	CHECK_THAT(water::FrontalArea(collider, core::CFrame{}, {1.0f, 0.0f, 0.0f}), WithinRel(1.6f, 1.0e-4f));
	CHECK_THAT(water::FrontalArea(collider, core::CFrame{}, {0.0f, 1.0f, 0.0f}), WithinRel(8.0f, 1.0e-4f));

	// Drag and stiffness far past what an explicit step survives.
	water::WaterLoad load;
	load.Drag = 1.0e7f;
	load.Stiffness = 1.0e8f;
	load.SpinDrag = 1.0e4f;
	load.DragArm = {3.0f, 0.0f, 0.0f};
	const float inverse[6] = {0.1f, 0.1f, 0.1f, 0.0f, 0.0f, 0.0f};
	const core::Vector3 linear{4.0f, -3.0f, 2.0f}, angular{1.0f, 2.0f, 3.0f};
	const water::MotionChange change =
		water::IntegrateLoad(load, 1.0f, inverse, linear, angular, 1.0f / 60.0f);
	CHECK((linear + change.Linear).Magnitude() < linear.Magnitude());
	CHECK((angular + change.Angular).Magnitude() < angular.Magnitude());
	// A weightless body and a stopped clock feel nothing.
	CHECK(water::IntegrateLoad(load, 0.0f, inverse, linear, angular, 0.1f).Linear.Magnitude() == 0.0f);
	CHECK(water::IntegrateLoad(load, 1.0f, inverse, linear, angular, 0.0f).Linear.Magnitude() == 0.0f);
}
