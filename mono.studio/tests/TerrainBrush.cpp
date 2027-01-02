// The terrain brush: what each dab does to smooth ground, where a pointer meets
// ground no collider stands for, and undo.

#include "TerrainBrush.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <studio/Commands.hpp>
#include <vector>

TEST_SUITE_ID("studio.terrain_brush")
TEST_DEPENDS("engine.scene.smoothterrain")

using engine::core::Name;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Store;
using studio::TerrainBrushMode;

TEST_CASE("a terrain stroke shapes ground no part stands for and undo takes it back", "[studio][terrain]") {
	engine::parallel::Jobs::Start(1);
	engine::game::RegisterGameClasses();
	engine::physics::RegisterPhysicsComponents();
	{
		engine::world::Universe universe;
		const auto world = universe.Create({.Name = Name("Hill")});
		studio::CommandLog commands(universe);
		universe.Enter(world, [&](Store &store) {
			engine::physics::PreparePhysicsWorld(store);
			engine::scene::InstallServices(store);
			const Ray down({3.0f, 60.0f, -2.0f}, {0.0f, -1.0f, 0.0f});
			const auto top = [&] {
				const auto hit = studio::GroundUnderRay(store, down, 200.0f);
				return hit ? hit->Position.Y : -1000.0f;
			};
			CHECK(top() == -1000.0f);
			// The grid takes no dab.
			CHECK_FALSE(studio::DabTerrain(store, {}, {}, 0.0f));
			const auto terrain = engine::scene::TerrainInstanceOf(store);
			const bool on = true;
			REQUIRE(store.SetProperty(terrain, Name("Smooth"), &on, sizeof(on)));
			REQUIRE(
				engine::scene::EditTerrain(
					store,
					{.Shape = engine::scene::TerrainBrushShape::Box,
					 .Centre = {0.0, -4.0, 0.0},
					 .Extent = {40.0f, 4.0f, 40.0f}}
				)
			);
			CHECK(top() == Catch::Approx(0.0f).margin(0.05f));
			const auto flat = engine::scene::TerrainSnapshotOf(store).Volume;

			studio::TerrainBrushSettings brush{.Radius = 6.0f, .Strength = 0.5f, .Layer = 4};
			const auto dab = [&] {
				const auto under = studio::GroundUnderRay(store, down, 200.0f);
				REQUIRE(under);
				REQUIRE(studio::DabTerrain(store, *under, brush, 0.0f));
			};
			dab();
			const float raised = top();
			CHECK(raised > 2.0f);
			CHECK(raised < 5.0f);
			CHECK(engine::scene::TerrainSnapshotOf(store).Field().MaterialAt(3, 2, -2) == 4);
			dab();
			CHECK(top() > raised + 1.0f);
			const float peak = top();
			brush.Mode = TerrainBrushMode::Smooth;
			brush.Strength = 1.0f;
			dab();
			CHECK(top() < peak);
			brush.Mode = TerrainBrushMode::Flatten;
			brush.Radius = 12.0f;
			for (int at = 0; at < 12; ++at)
				dab();
			CHECK(top() == Catch::Approx(0.0f).margin(0.5f));
			brush.Mode = TerrainBrushMode::Dig;
			brush.Strength = 0.5f;
			brush.Radius = 3.0f;
			dab();
			CHECK(top() < -0.8f);
			const float hole = top();

			// All of that is one step back and one forward.
			CHECK(commands.RecordTerrain(store, world, *flat, "Sculpt terrain") > 0);
			CHECK(
				commands.RecordTerrain(
					store, world, *engine::scene::TerrainSnapshotOf(store).Volume, "Sculpt terrain"
				) == 0
			);
			CHECK(top() == hole);
		});
		const auto height = [&] {
			float at = 0.0f;
			universe.Enter(world, [&](Store &store) {
				const auto hit = studio::SmoothGroundUnderRay(
					store, Ray({3.0f, 60.0f, -2.0f}, {0.0f, -1.0f, 0.0f}), 200.0f
				);
				REQUIRE(hit);
				at = hit->Position.Y;
			});
			return at;
		};
		REQUIRE(commands.Undo());
		CHECK(height() == Catch::Approx(0.0f).margin(0.05f));
		REQUIRE(commands.Redo());
		CHECK(height() < -0.8f);

		// Water is a matter of its own: put, taken and undone without touching the ground.
		const engine::scene::TerrainMatter wet = engine::scene::TerrainMatter::Water;
		const Ray beside({-20.0f, 60.0f, -2.0f}, {0.0f, -1.0f, 0.0f});
		const auto water = [&] {
			float at = -1000.0f;
			universe.Enter(world, [&](Store &store) {
				engine::scene::PaintedWaterSpan span;
				if (engine::scene::PaintedWaterAt(
						engine::scene::PaintedWaterOf(store), {-20.0, 60.0, -2.0}, span
					))
					at = float(span.Top);
			});
			return at;
		};
		universe.Enter(world, [&](Store &store) {
			const auto ground = engine::scene::TerrainSnapshotOf(store).Volume;
			const auto dry = engine::scene::PaintedWaterOf(store).Volume;
			studio::TerrainBrushSettings brush{.Matter = wet, .Radius = 6.0f, .Strength = 0.5f};
			const auto dab = [&](float level) {
				const auto under = studio::SmoothGroundUnderRay(store, beside, 200.0f, wet);
				REQUIRE(under);
				REQUIRE(studio::DabTerrain(store, *under, brush, level));
			};
			dab(0.0f);
			const float first = water();
			CHECK(first > 2.0f);
			// The next dab lies on the water, which the ground's own brush looks through.
			CHECK(
				studio::SmoothGroundUnderRay(store, beside, 200.0f, wet)->Position.Y ==
				Catch::Approx(first).margin(0.05f)
			);
			CHECK(
				studio::SmoothGroundUnderRay(store, beside, 200.0f)->Position.Y ==
				Catch::Approx(0.0f).margin(0.05f)
			);
			dab(0.0f);
			CHECK(water() > first + 1.0f);
			brush.Mode = TerrainBrushMode::Paint;
			CHECK_FALSE(studio::DabTerrain(store, {}, brush, 0.0f));
			// One dab levels it, however weak the brush is.
			brush.Mode = TerrainBrushMode::Flatten;
			brush.Radius = 14.0f;
			dab(1.0f);
			CHECK(water() == Catch::Approx(1.0f).margin(0.1f));
			CHECK(commands.RecordTerrain(store, world, *dry, "Paint water", wet) > 0);
			CHECK(engine::scene::TerrainSnapshotOf(store).Volume == ground);
		});
		REQUIRE(commands.Undo());
		CHECK(water() == -1000.0f);
		CHECK(height() < -0.8f);
		REQUIRE(commands.Redo());
		CHECK(water() == Catch::Approx(1.0f).margin(0.1f));
		CHECK(height() < -0.8f);
	}
	engine::parallel::Jobs::Stop();
}

TEST_CASE("a stroke over packed ground of a planet goes on from it and undo leaves it", "[studio][terrain]") {
	using namespace engine::scene;
	engine::parallel::Jobs::Start(1);
	engine::game::RegisterGameClasses();
	{
		engine::world::Universe universe;
		const auto world = universe.Create({.Name = Name("Ball")});
		studio::CommandLog commands(universe);
		constexpr float RADIUS = 200'000.0f;
		// Two sites that are more than a world keeps. With nobody near, those furthest along -X go.
		const auto site = [](float side) {
			auto brick = std::make_shared<TerrainBrick>();
			for (size_t corner = 0; corner < brick->Distance.size(); ++corner)
				brick->Distance[corner] = int8_t(int(corner / 16 % 16) * 16 - 127);
			std::vector<TerrainPlacedBrick> bricks;
			const auto level = int32_t(side * RADIUS / 16.0f);
			for (int32_t x = -90; x < 90; ++x)
				for (int32_t z = -90; z < 90; ++z)
					bricks.push_back({{x, level, z}, brick, 0});
			return bricks;
		};
		const auto brickAt = [&](Store &store, float side) {
			const auto volume = TerrainSnapshotOf(store).Volume;
			const TerrainPlacedBrick *const placed =
				volume->FindPlaced({-80, int32_t(side * RADIUS / 16.0f), 0});
			return placed != nullptr ? placed->Signature : 0;
		};
		uint64_t dug = 0;
		universe.Enter(world, [&](Store &store) {
			InstallServices(store);
			const auto terrain = TerrainInstanceOf(store);
			store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
			const auto planet =
				store.CreateInstance(engine::ecs::Classes::Find(Name("TerrainPlanet")), "Planet");
			store.GetMutable<TerrainPlanet>(planet)->Radius = RADIUS;
			store.SetParent(planet, terrain);
			REQUIRE(SetTerrainBricks(store, site(1.0f)));
			dug = brickAt(store, 1.0f);
			REQUIRE(dug != 0);
			REQUIRE(SetTerrainBricks(store, site(-1.0f)));
			for (int tick = 0; tick < 400; ++tick)
				PageTerrainEdits(store);
			REQUIRE(brickAt(store, 1.0f) == 0);
			REQUIRE(TerrainEditsStatisticsOf(store).Bricks <= TERRAIN_BRICKS_KEPT);

			std::shared_ptr<const TerrainVolume> before = TerrainSnapshotOf(store).Volume;
			HoldTerrainEdits(store, true);
			const studio::TerrainBrushSettings brush{.Mode = TerrainBrushMode::Raise, .Radius = 5.0f};
			const studio::BrushGround under{{-1272.0f, RADIUS + 8.0f, 8.0f}, {0.0f, 1.0f, 0.0f}};
			studio::BringUnderBrush(store, under, brush, before);
			CHECK(brickAt(store, 1.0f) == dug);
			REQUIRE(studio::DabTerrain(store, under, brush, 0.0f));
			HoldTerrainEdits(store, false);
			CHECK(brickAt(store, 1.0f) != dug);
			const size_t changed = commands.RecordTerrain(store, world, *before, "Sculpt terrain");
			CHECK(changed > 0);
			CHECK(changed < 20);
		});
		REQUIRE(commands.Undo());
		universe.Enter(world, [&](Store &store) { CHECK(brickAt(store, 1.0f) == dug); });
	}
	engine::parallel::Jobs::Stop();
}
