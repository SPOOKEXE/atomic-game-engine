// What a `GravityController` reaches and which way it pulls, on flat and on round ground.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace engine;
using namespace engine::scene;
using Catch::Approx;
using core::Vector3;
using ecs::Entity;

TEST_SUITE_ID("engine.scene.gravitycontroller");
TEST_TIER("fast");

namespace {
	struct Yard {
		ecs::Store Store{"yard"};
		ecs::Scheduler Systems;

		Yard() {
			(void)InstallServices(Store);
			PrepareGravity(Store);
			RegisterGravitySystem(Systems);
		}
		Entity Make(const char *type, Entity parent) {
			const Entity made = Store.CreateInstance(ecs::Classes::Find(core::Name(type)), type);
			Store.SetParent(made, parent);
			return made;
		}
		Entity Part(Entity parent, const Vector3 &at) {
			PartDesc desc;
			desc.Frame = core::CFrame(at);
			desc.Simulated = true;
			const Entity made = MakePart(Store, desc);
			Store.SetParent(made, parent);
			Store.Set(made, Motion{});
			return made;
		}
		Entity Controller(Entity parent, const Vector3 &direction, float strength = 10.0f) {
			const Entity made = Make("GravityController", parent);
			GravityController row;
			row.Direction = direction;
			row.Strength = strength;
			Store.Set(made, row);
			return made;
		}
		// One tick of a tenth of a second, and what it gave each body.
		void Tick() {
			Store.AdvanceTick(0.1f);
			Systems.RunPhases(Store, ecs::Phase::PreSimulation, ecs::Phase::PreSimulation);
		}
		Vector3 Gained(Entity part) {
			const Vector3 gained = Store.Get<Motion>(part)->Linear;
			Store.GetMutable<Motion>(part)->Linear = {};
			return gained;
		}
	};
}

TEST_CASE("a controller pulls what it is under and what is welded to it, and lets go", "[gravity]") {
	Yard yard;
	const Entity world = WorkspaceOf(yard.Store);
	const Entity model = yard.Make("Model", world);
	const Entity inside = yard.Part(model, {0.0f, 5.0f, 0.0f});
	const Entity deeper = yard.Part(yard.Make("Folder", model), {0.0f, 7.0f, 0.0f});
	const Entity welded = yard.Part(world, {1.0f, 5.0f, 0.0f});
	const Entity apart = yard.Part(world, {9.0f, 5.0f, 0.0f});
	const Entity weld = yard.Make("WeldConstraint", world);
	WeldConstraint row = *yard.Store.Get<WeldConstraint>(weld);
	row.Part0 = inside, row.Part1 = welded, row.Enabled = true;
	yard.Store.Set(weld, row);
	const Entity controller = yard.Controller(model, {-3.0f, 0.0f, 0.0f});
	// The nearer one has it.
	(void)yard.Controller(deeper, {0.0f, 0.0f, 2.0f}, 20.0f);
	// One under the world itself is `Workspace.Gravity`, and does nothing.
	(void)yard.Controller(world, {0.0f, 1.0f, 0.0f});

	yard.Tick();
	CHECK(yard.Gained(inside) == Vector3{-1.0f, 0.0f, 0.0f});
	CHECK(yard.Gained(welded) == Vector3{-1.0f, 0.0f, 0.0f});
	CHECK(yard.Gained(deeper) == Vector3{0.0f, 0.0f, 2.0f});
	CHECK(yard.Gained(apart).Y == Approx(-0.981f));

	// It follows its target, which goes before the direction.
	GravityController aimed = *yard.Store.Get<GravityController>(controller);
	aimed.Target = apart;
	yard.Store.Set(controller, aimed);
	yard.Tick();
	CHECK(yard.Gained(inside) == Vector3{1.0f, 0.0f, 0.0f});
	(void)yard.Gained(deeper);

	// With neither, the world's way at its own strength. At none it floats and has an up.
	aimed.Target = {};
	aimed.Direction = {};
	aimed.Strength = 3.0f;
	yard.Store.Set(controller, aimed);
	yard.Tick();
	CHECK(yard.Gained(inside).Y == Approx(-0.3f));
	aimed.Strength = 0.0f;
	aimed.Direction = {0.0f, 0.0f, 1.0f};
	yard.Store.Set(controller, aimed);
	yard.Tick();
	CHECK(yard.Gained(inside) == Vector3{});
	const Weight floats = WeightOf(yard.Store, WorldGravityOf(yard.Store), inside, {});
	CHECK(floats.Up == Vector3{0.0f, 0.0f, -1.0f});

	// Off, or gone, the world pulls again and no mark is left.
	(void)yard.Gained(welded);
	aimed.Enabled = false;
	yard.Store.Set(controller, aimed);
	yard.Tick();
	CHECK(yard.Gained(inside).Y == Approx(-0.981f));
	CHECK(yard.Gained(welded).Y == Approx(-0.981f));
	yard.Tick();
	CHECK_FALSE(yard.Store.Has<OwnGravity>(inside));
	CHECK_FALSE(yard.Store.Has<OwnGravity>(welded));
	CHECK(yard.Store.Has<OwnGravity>(deeper));
}

TEST_CASE("a cut weld and one asleep both keep their marks true", "[gravity]") {
	Yard yard;
	const Entity world = WorkspaceOf(yard.Store);
	const Entity held = yard.Part(world, {0.0f, 5.0f, 0.0f}), other = yard.Part(world, {1.0f, 5.0f, 0.0f});
	const Entity weld = yard.Make("WeldConstraint", world);
	WeldConstraint row = *yard.Store.Get<WeldConstraint>(weld);
	row.Part0 = held, row.Part1 = other, row.Enabled = true;
	yard.Store.Set(weld, row);
	const Entity controller = yard.Controller(held, {1.0f, 0.0f, 0.0f});
	yard.Tick();
	REQUIRE(yard.Store.Has<OwnGravity>(other));
	row.Enabled = false;
	yard.Store.Set(weld, row);
	yard.Tick();
	yard.Tick();
	CHECK(yard.Store.Has<OwnGravity>(held));
	CHECK_FALSE(yard.Store.Has<OwnGravity>(other));

	// Asleep, a body keeps its mark with what it fell asleep under, so that it can be woken.
	yard.Store.Remove<Motion>(held);
	yard.Store.DestroyInstance(controller);
	yard.Tick();
	yard.Tick();
	REQUIRE(yard.Store.Has<OwnGravity>(held));
	CHECK(yard.Store.Get<OwnGravity>(held)->Controller == ecs::NULL_ENTITY);
	CHECK(yard.Store.Get<OwnGravity>(held)->Pull == Vector3{10.0f, 0.0f, 0.0f});
	yard.Store.Set(held, Motion{});
	yard.Tick();
	yard.Tick();
	CHECK_FALSE(yard.Store.Has<OwnGravity>(held));
}

TEST_CASE("round ground pulls each body to its middle, wherever the origin is", "[gravity]") {
	Yard yard;
	TerrainPlanet ball;
	ball.Position = {0.0f, -500.0f, 0.0f};
	ball.Radius = 500.0f;
	ball.Gravity = 10.0f;
	yard.Store.Set(yard.Make("TerrainPlanet", TerrainInstanceOf(yard.Store)), ball);
	const Entity world = WorkspaceOf(yard.Store);
	const Entity top = yard.Part(world, {}), side = yard.Part(world, {500.0f, -500.0f, 0.0f}),
				 below = yard.Part(world, {0.0f, -1'000.0f, 0.0f});
	const Entity own = yard.Part(world, {0.0f, -500.0f, 500.0f});
	(void)yard.Controller(own, {0.0f, 1.0f, 0.0f});
	for (const bool shifted : {false, true}) {
		if (shifted) REQUIRE(world::ShiftWorldOrigin(yard.Store, {2, -1, 0}));
		yard.Tick();
		CHECK(yard.Gained(top).Y == Approx(-1.0f));
		CHECK(yard.Gained(side).X == Approx(-1.0f));
		CHECK(yard.Gained(below).Y == Approx(1.0f));
		CHECK(yard.Gained(own) == Vector3{0.0f, 1.0f, 0.0f});
	}
}
