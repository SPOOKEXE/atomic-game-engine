// Which properties of a part reach the simulation, and what each of them wakes there.
//
// Every writable property of the part classes is written once in one world. One that is not in the
// table below must not reach physics at all, so a new property that belongs to the picture needs no
// line here, and one that belongs to physics fails until it has one.

#include "PipelineInternals.hpp"
#include "fixtures/ConstraintWorld.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/ecs/Invariants.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.propertywakes")

using namespace engine;
using physics::testing::ConstraintWorld;

namespace {
	struct Reach {
		// The part's own entry in the index of still colliders.
		bool Index = false;
		// The bodies that sleep on it.
		bool Sleepers = false;
	};

	const std::map<std::string_view, Reach> REACHES{
		// Where it is and what shape it has.
		{"CFrame", {true, true}},
		{"Position", {true, true}},
		{"Orientation", {true, true}},
		{"Size", {true, true}},
		{"Shape", {true, true}},
		{"CollisionShape", {true, true}},
		// What it meets.
		{"CanCollide", {true, true}},
		{"CollisionGroup", {true, true}},
		{"Anchored", {true, true}},
		{"Kinematic", {true, true}},
		// Read when somebody asks, so nothing that lies on it moves.
		{"CanTouch", {true, false}},
		{"CanQuery", {true, false}},
		// Nobody baked the shape it names, so the collider stays what it was.
		{"CollisionGeometry", {true, false}},
		// How it grips and what it weighs, which the index does not hold.
		{"CustomPhysicalProperties", {false, true}},
		{"Density", {false, true}},
		{"Friction", {false, true}},
		{"Elasticity", {false, true}},
		{"Material", {false, true}},
		{"SurfaceName", {false, true}},
	};
}

TEST_CASE("a property reaches physics only when the simulation asks for it", "[physics][properties]") {
	ConstraintWorld world(60.0f);
	// The group that `AnotherValue` names.
	REQUIRE(
		scene::RegisterCollisionGroup(world.Store, "ecs.invariants.other-probe") ==
		scene::CollisionGroupStatus::Ok
	);
	const ecs::ClassId classes[] = {
		scene::PartClass(),
		ecs::Classes::Find(core::Name("MeshPart")),
		ecs::Classes::Find(core::Name("WedgePart"))
	};
	std::set<std::string_view> met;
	for (const ecs::ClassId kind : classes) {
		if (!kind.IsValid()) continue;
		for (const ecs::PropertyDescriptor &property : ecs::Classes::Describe(kind).Properties) {
			if (!property.Writable || property.Set == nullptr || property.Name == core::Name("Parent"))
				continue;
			std::vector<std::byte> held(property.Size);
			if (property.Type == ecs::PropertyType::String) continue;

			const ecs::Entity table = world.Store.CreateInstance(kind, "Table");
			world.Store.SetParent(table, world.Workspace);
			world.Store.Set(table, scene::Transform{core::CFrame({0, 0.5f, 0})});
			const ecs::Entity crate = world.Box({0, 1.5f, 0}, {0.5f, 0.5f, 0.5f}, 1.0f);
			// The shape a new part is given is that of its class.
			scene::Collider collider = *world.Store.Get<scene::Collider>(table);
			collider.Extent = {0.5f, 0.5f, 0.5f};
			world.Store.Set(table, collider);
			for (int step = 0; step < 240 && !world.Physics().Sleeping(crate); step++)
				world.Step(10.0f);
			INFO(ecs::Classes::Describe(kind).Name.Text() << "." << property.Name.Text());
			REQUIRE(world.Physics().Sleeping(crate));
			// As a host does between ticks. What was written before is news to the step once more.
			world.Store.ClearChanges();
			world.Step(10.0f);

			if (property.Get(world.Store, table, held.data()) && ecs::AnotherValue(property, held) &&
				property.Set(world.Store, table, held.data())) {
				core::DeltaProfile::Reset();
				core::DeltaProfile::SetEnabled(true);
				world.Step(10.0f);
				core::DeltaProfile::EndFrame();
				core::DeltaProfile::SetEnabled(false);
				core::DeltaSample sample;
				core::DeltaProfile::Read(sample);
				uint64_t edits = 0;
				for (const core::DeltaSource &source : sample.Sources)
					if (source.Name == "physics.broadphase.still.edit" ||
						source.Name == "physics.broadphase.still.gather")
						edits += source.Shown.Hits;
				const auto reach = REACHES.find(property.Name.Text());
				const Reach wanted = reach == REACHES.end() ? Reach{} : reach->second;
				if (reach != REACHES.end()) met.insert(reach->first);
				CHECK((edits != 0) == wanted.Index);
				CHECK(!world.Physics().Sleeping(crate) == wanted.Sleepers);

				// The value it holds now, again.
				for (int step = 0; step < 240 && !world.Physics().Sleeping(crate); step++)
					world.Step(10.0f);
				world.Step(10.0f);
				const uint64_t version = world.Store.ChangeVersion();
				REQUIRE(property.Get(world.Store, table, held.data()));
				REQUIRE(property.Set(world.Store, table, held.data()));
				CHECK(world.Store.ChangeVersion() == version);
			}
			world.Store.DestroyInstance(table);
			world.Store.DestroyInstance(crate);
			world.Step(10.0f);
		}
	}
	// A line for a property that no part has, or that none of the values above reached, checks nothing.
	for (const auto &[name, reach] : REACHES) {
		INFO(name);
		CHECK(met.contains(name));
	}
}

TEST_CASE("a sleeper is woken by a new grip of what holds it", "[physics][properties][sleep]") {
	ConstraintWorld world(60.0f);
	const ecs::Entity table = world.Box({}, {5, 0.5f, 5}, 0.0f);
	const ecs::Entity crate = world.Box({0, 1, 0}, {0.5f, 0.5f, 0.5f}, 1.0f);
	const ecs::Entity apart = world.Box({20, 1, 0}, {0.5f, 0.5f, 0.5f}, 1.0f);
	world.Box({20, 0, 0}, {5, 0.5f, 5}, 0.0f);
	const auto grip = [&](ecs::Entity part) {
		scene::PhysicsProperties held = *world.Store.Get<scene::PhysicsProperties>(part);
		held.Custom = true;
		held.Friction = 0.0f;
		world.Store.Set(part, held);
	};
	world.Run(4.0f, 10.0f);
	REQUIRE(world.Physics().Sleeping(crate));
	REQUIRE(world.Physics().Sleeping(apart));

	SECTION("written before the step") {
		grip(table);
	}
	SECTION("written and cleared by the host before the step") {
		grip(table);
		world.Store.ClearChanges();
	}
	SECTION("the sleeper's own") {
		grip(crate);
	}
	world.Step(10.0f);
	CHECK_FALSE(world.Physics().Sleeping(crate));
	CHECK(world.Physics().Sleeping(apart));
}
