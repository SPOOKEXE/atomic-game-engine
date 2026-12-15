#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/ContactResponse.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

TEST_SUITE_ID("engine.physics.contactresponse")
// The table, its limits and the rules it holds.
TEST_DEPENDS("engine.scene.surfacetable")
TEST_DEPENDS("engine.physics.pairfilter")

using namespace engine;
using Catch::Approx;
using core::Name;
using core::Vector3;
using ecs::Entity;
using physics::CompiledContactRules;
using physics::ContactResponse;
using physics::ContactSurface;
using scene::CombineMode;
using scene::ContactMatch;
using scene::ContactRule;
using scene::SurfaceProperties;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	struct World {
		ecs::Store Store{"physics.contactresponse"};
		ecs::Scheduler Scheduler;
		scene::SurfaceTable Table;

		explicit World(float gravity = 9.81f) {
			physics::PreparePhysicsWorld(Store, 4.0f);
			Scheduler.Add("test.gravity", ecs::Phase::PreSimulation, [gravity](ecs::Store &store) {
				store.Each<scene::Motion, const scene::RigidBody>(
					[gravity](Entity, scene::Motion &motion, const scene::RigidBody &) {
						motion.Linear.Y -= gravity * TICK;
					}
				);
			});
			physics::RegisterPhysicsSystems(Scheduler);
		}

		Entity Part(const char *material, const Vector3 &position, const Vector3 &extent, bool anchored) {
			const Entity entity = Store.Create();
			Store.Set(entity, scene::Transform{core::CFrame{position}});
			scene::Collider collider;
			collider.Extent = extent;
			Store.Set(entity, collider);
			Store.Set(entity, scene::RigidBody{});
			Store.Set(entity, scene::Surface{Name(material)});
			if (!anchored) {
				Store.Set(entity, scene::Simulated{});
				Store.Set(entity, scene::Motion{});
			}
			return entity;
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				Scheduler.Tick(Store, TICK);
		}

		Vector3 At(Entity entity) const {
			return Store.Get<scene::Transform>(entity)->Frame.Position;
		}
	};
}

TEST_CASE("combine modes follow priority, then the name that sorts first", "[physics][contactresponse]") {
	scene::SurfaceTable table;
	// Interned out of text order, so an order by process-local id would differ.
	SurfaceProperties rubber;
	rubber.Friction = 0.9f;
	rubber.StaticFriction = 1.6f;
	rubber.Restitution = 0.8f;
	rubber.RollingResistance = 0.4f;
	SurfaceProperties ice;
	ice.Friction = 0.1f;
	ice.Restitution = 0.2f;
	ice.RollingResistance = 0.1f;
	REQUIRE(table.Set(Name("test.rubber"), rubber));
	REQUIRE(table.Set(Name("test.ice"), ice));

	const auto combine = [&] {
		CompiledContactRules rules;
		rules.Compile(table);
		const auto surface = [&](const char *name) {
			ContactSurface made;
			made.Material = Name(name);
			if (const CompiledContactRules::Row *row = rules.FindRow(made.Material)) {
				made.TextOrder = row->TextOrder;
				made.DynamicFriction = row->Properties.Friction;
				made.StaticFriction = row->Properties.StaticFriction.value_or(row->Properties.Friction);
				made.Restitution = row->Properties.Restitution;
				made.RollingResistance = row->Properties.RollingResistance;
				made.FrictionCombine = row->Properties.FrictionCombine;
				made.RestitutionCombine = row->Properties.RestitutionCombine;
				made.RollingCombine = row->Properties.RollingCombine;
			}
			return made;
		};
		const ContactResponse forward =
			CombineSurfaces(surface("test.rubber"), surface("test.ice"), Vector3::YAxis);
		// The same both ways round.
		CHECK(CombineSurfaces(surface("test.ice"), surface("test.rubber"), -Vector3::YAxis) == forward);
		return forward;
	};

	// The defaults: geometric mean for friction, the larger of the others.
	ContactResponse answer = combine();
	CHECK(answer.DynamicFriction == Approx(0.3f));
	CHECK(answer.StaticFriction == Approx(0.4f));
	CHECK(answer.Restitution == 0.8f);
	CHECK(answer.RollingResistance == 0.4f);

	// Equal priority: "test.ice" sorts before "test.rubber".
	rubber.RestitutionCombine = {CombineMode::Average, 0};
	ice.RestitutionCombine = {CombineMode::Multiply, 0};
	rubber.FrictionCombine = {CombineMode::Minimum, 0};
	ice.FrictionCombine = {CombineMode::Average, 0};
	REQUIRE(table.Set(Name("test.rubber"), rubber));
	REQUIRE(table.Set(Name("test.ice"), ice));
	answer = combine();
	CHECK(answer.Restitution == Approx(0.16f));
	CHECK(answer.DynamicFriction == Approx(0.5f));
	CHECK(answer.StaticFriction == Approx(0.85f));

	// A higher priority beats the name, one coefficient at a time.
	rubber.FrictionCombine = {CombineMode::Minimum, 1};
	rubber.RollingCombine = {CombineMode::Minimum, 3};
	REQUIRE(table.Set(Name("test.rubber"), rubber));
	answer = combine();
	CHECK(answer.DynamicFriction == 0.1f);
	CHECK(answer.StaticFriction == 0.1f);
	CHECK(answer.Restitution == Approx(0.16f));
	CHECK(answer.RollingResistance == 0.1f);

	// A surface with no row makes no claim, so the other's mode stands.
	REQUIRE(table.Remove(Name("test.ice")));
	answer = combine();
	CHECK(answer.DynamicFriction == 0.5f);
	CHECK(answer.Restitution == Approx(0.4f));
}

TEST_CASE("the most specific contact rule answers a pair", "[physics][contactresponse]") {
	scene::SurfaceTable table;
	const auto add = [&](ContactMatch match, const char *first, const char *second, float friction) {
		ContactRule rule;
		rule.Match = match;
		if (first != nullptr) rule.First = Name(first);
		rule.Second = Name(second);
		rule.Friction = friction;
		REQUIRE(table.SetRule(rule));
	};
	add(ContactMatch::Group, nullptr, "Crates", 1.0f);
	add(ContactMatch::Group, "Walls", "Crates", 2.0f);
	add(ContactMatch::Material, nullptr, "test.oil", 3.0f);
	add(ContactMatch::Material, nullptr, "test.mud", 4.0f);
	add(ContactMatch::Material, "test.mud", "test.oil", 5.0f);

	CompiledContactRules rules;
	rules.Compile(table);
	CHECK(rules.NamesGroups);
	CHECK_FALSE(rules.CanPass);
	const auto answer =
		[&](const char *materialA, const char *groupA, const char *materialB, const char *groupB) {
			ContactSurface a;
			a.Material = Name(materialA);
			a.Group = Name(groupA);
			ContactSurface b;
			b.Material = Name(materialB);
			b.Group = Name(groupB);
			const ContactRule *forward = rules.Find(a, b);
			CHECK(rules.Find(b, a) == forward);
			return forward == nullptr ? 0.0f : *forward->Friction;
		};
	CHECK(answer("test.oil", "Crates", "test.mud", "Walls") == 5.0f);
	CHECK(answer("test.oil", "Crates", "test.wood", "Walls") == 3.0f);
	CHECK(answer("test.wood", "Crates", "test.wood", "Walls") == 2.0f);
	CHECK(answer("test.wood", "Crates", "test.wood", "Default") == 1.0f);
	CHECK(answer("test.wood", "Walls", "test.wood", "Default") == 0.0f);

	// Two one-sided rules: the one set first.
	REQUIRE(table.RemoveRule(ContactMatch::Material, Name("test.oil"), Name("test.mud")));
	rules.Compile(table);
	CHECK(answer("test.mud", "Walls", "test.oil", "Walls") == 3.0f);
}

TEST_CASE(
	"a one-way platform holds what lands on it and lets the rest through", "[physics][contactresponse]"
) {
	World world;
	ContactRule oneWay;
	oneWay.Second = Name("test.platform");
	oneWay.OneWay = true;
	REQUIRE(world.Table.SetRule(oneWay));
	ContactRule ghost;
	ghost.First = Name("test.ghost");
	ghost.Second = Name("test.crate");
	ghost.Enabled = false;
	REQUIRE(world.Table.SetRule(ghost));
	world.Store.SetResource(world.Table);

	const Vector3 half{0.5f, 0.5f, 0.5f};
	world.Part("test.platform", {0, 0, 0}, {10, 0.2f, 3}, true);
	// Lands on it, rises through it and then lands, starts inside it, and
	// arrives so fast that only the sweep could stop it.
	const Entity dropped = world.Part("test.crate", {-8, 2, 0}, half, false);
	const Entity jumping = world.Part("test.crate", {-4, -2, 0}, half, false);
	const Entity inside = world.Part("test.crate", {0, 0, 0}, half, false);
	const Entity fast = world.Part("test.crate", {4, -8, 0}, half, false);
	const Entity falling = world.Part("test.crate", {8, 40, 0}, half, false);
	REQUIRE(physics::SetLinearVelocity(world.Store, jumping, {0, 9, 0}));
	REQUIRE(physics::SetLinearVelocity(world.Store, fast, {0, 90, 0}));
	REQUIRE(physics::SetLinearVelocity(world.Store, falling, {0, -200, 0}));
	// Switched off against crates, and stopped by everything else.
	const Entity ghostPart = world.Part("test.ghost", {-8, 4, 0}, half, false);

	world.Run(20);
	CHECK(world.At(fast).Y > 10.0f);
	CHECK(world.At(inside).Y < -0.3f);
	world.Run(160);
	CHECK(world.At(dropped).Y == Approx(0.7f).margin(0.02f));
	CHECK(world.At(jumping).Y == Approx(0.7f).margin(0.02f));
	CHECK(world.At(falling).Y == Approx(0.7f).margin(0.02f));
	CHECK(world.At(ghostPart).Y == Approx(0.7f).margin(0.02f));
	CHECK(world.At(inside).Y < -10.0f);

	// Passing pairs are no touch at all, so nothing was reported for them.
	const auto &table = *world.Store.Resource<physics::PhysicsWorld>();
	for (const physics::ContactManifold &manifold : table.Manifolds())
		CHECK_FALSE((manifold.A == dropped && manifold.B == ghostPart));

	// A changed rule wakes what rests under the old one.
	world.Run(60);
	REQUIRE(physics::Sleeping(world.Store, dropped));
	oneWay.Enabled = false;
	REQUIRE(world.Table.SetRule(oneWay));
	world.Store.SetResource(world.Table);
	world.Run(30);
	CHECK(world.At(dropped).Y < 0.0f);
}

TEST_CASE("belts carry, rough slopes hold and soft ground stops a ball", "[physics][contactresponse]") {
	World world;
	SurfaceProperties belt;
	belt.Friction = 0.8f;
	belt.SurfaceVelocity = {2, 0, 0};
	SurfaceProperties grippy;
	grippy.Friction = 0.2f;
	grippy.StaticFriction = 0.8f;
	SurfaceProperties soft;
	soft.Friction = 0.8f;
	soft.RollingResistance = 0.05f;
	REQUIRE(world.Table.Set(Name("test.belt"), belt));
	REQUIRE(world.Table.Set(Name("test.grippy"), grippy));
	REQUIRE(world.Table.Set(Name("test.soft"), soft));
	world.Store.SetResource(world.Table);
	const Vector3 half{0.5f, 0.5f, 0.5f};

	// The belt runs along its own X, which here points along world Z.
	const Entity turned = world.Part("test.belt", {0, -0.5f, 0}, {20, 0.5f, 3}, true);
	world.Store.Set(
		turned, scene::Transform{core::CFrame{Vector3{0, -0.5f, 0}} * core::CFrame::Angles(0, -1.5707964f, 0)}
	);
	const Entity carried = world.Part("test.plain", {0, 0.5f, -10}, half, false);

	// Thirty degrees: between the two frictions of this pair, so what rests
	// stays and what already slides keeps going.
	const core::CFrame slope = core::CFrame{Vector3{60, 0, 0}} * core::CFrame::Angles(0, 0, -0.5235988f);
	const Entity ramp = world.Part("test.grippy", {}, {40, 0.5f, 10}, true);
	world.Store.Set(ramp, scene::Transform{slope});
	const auto onRamp = [&](float across) {
		const Entity crate = world.Part("test.grippy", {}, half, false);
		world.Store.Set(crate, scene::Transform{slope * core::CFrame{Vector3{-30, 1, across}}});
		return crate;
	};
	const Entity resting = onRamp(-5);
	const Entity sliding = onRamp(5);
	const Vector3 down = slope.VectorToWorldSpace(Vector3::XAxis);
	REQUIRE(physics::SetLinearVelocity(world.Store, sliding, down * 2.0f));

	const auto ball = [&](const char *ground, float z) {
		world.Part(ground, {0, -0.5f, z}, {60, 0.5f, 3}, true);
		const Entity rolling = world.Part("test.plain", {-40, 0.5f, z}, half, false);
		scene::Collider collider = *world.Store.Get<scene::Collider>(rolling);
		collider.Shape = scene::ShapeKind::Sphere;
		world.Store.Set(rolling, collider);
		REQUIRE(physics::SetLinearVelocity(world.Store, rolling, {4, 0, 0}));
		REQUIRE(physics::SetAngularVelocity(world.Store, rolling, {0, 0, -8}));
		return rolling;
	};
	const Entity freeBall = ball("test.plain", 40);
	const Entity softBall = ball("test.soft", 60);

	const Vector3 restingAt = world.At(resting), slidingAt = world.At(sliding);
	world.Run(180);
	const Vector3 speed = world.Store.Get<scene::Motion>(carried)->Linear;
	CHECK(speed.Z == Approx(2.0f).margin(0.02f));
	CHECK(std::abs(speed.X) < 0.02f);
	CHECK(world.At(carried).Z == Approx(-10.0f + 2.0f * 3.0f).margin(0.4f));
	CHECK((world.At(resting) - restingAt).Magnitude() < 0.05f);
	// g (sin 30 - 0.2 cos 30) is 3.2 metres per second squared.
	CHECK(
		(world.At(sliding) - slidingAt).Dot(down) == Approx(2.0f * 3.0f + 0.5f * 3.2f * 9.0f).epsilon(0.1f)
	);
	CHECK(world.Store.Get<scene::Motion>(freeBall)->Linear.X > 3.8f);
	// Rolling resistance over a solid ball slows it by 5/7 of g times 0.1.
	CHECK(world.At(softBall).X - -40.0f == Approx(4.0f * 3.0f - 0.5f * 0.7f * 9.0f).epsilon(0.15f));
}
