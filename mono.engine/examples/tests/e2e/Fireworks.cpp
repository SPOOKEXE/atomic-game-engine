// The night field firework show: shells climb, burst into analytic stars
// that lay spark and smoke trails, and the automatic show cycles presets.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.fireworks")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.effects.particles")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	Entity InScene(Store &store, std::string_view name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	}

	double NumberAttribute(Store &store, std::string_view name) {
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value));
		if (value.Type == engine::ecs::PropertyType::Double) {
			return value.Double;
		}
		REQUIRE(value.Type == engine::ecs::PropertyType::Int32);
		return value.Int32;
	}

	std::string StringAttribute(Store &store, std::string_view name) {
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value));
		REQUIRE(value.Type == engine::ecs::PropertyType::String);
		return value.String;
	}

	struct Field {
		Store World{"fireworks.field"};
		Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Field() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Fireworks.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
		}

		void Run(float seconds) {
			const int ticks = static_cast<int>(std::lround(seconds * 60.0f));
			for (int tick = 0; tick < ticks; ++tick) {
				Systems.Tick(World, 1.0f / 60.0f);
				World.FlushSignals();
			}
		}

		// Visible star parts under the pool, with their places.
		std::vector<engine::core::Vector3> LiveStars() {
			std::vector<engine::core::Vector3> places;
			const Entity pool = InScene(World, "FireworksPool");
			REQUIRE(pool != engine::ecs::NULL_ENTITY);
			World.EachChild(pool, [&](Entity child) {
				if (World.InstanceNameOf(child) != Name("Star")) return;
				const auto *visual = World.Get<engine::scene::Visual>(child);
				if (visual == nullptr || !visual->Visible) return;
				const auto *transform = World.Get<engine::scene::Transform>(child);
				REQUIRE(transform != nullptr);
				places.push_back(transform->Frame.Position);
			});
			return places;
		}
	};
}

// The field stands with its rack and tubes, the first shell climbs and
// bursts on the automatic show, its stars spread over a sphere-sized burst
// carrying trail emitters, and the show moves on to a second burst.
TEST_CASE("the night field launches, bursts and cycles presets", "[examples][scene][fireworks]") {
	const StagedAssets assets;
	Field field;
	Store &world = field.World;

	CHECK(InScene(world, "Rack") != engine::ecs::NULL_ENTITY);
	CHECK(InScene(world, "Ground") != engine::ecs::NULL_ENTITY);
	CHECK(StringAttribute(world, "FireworksPreset") == "Gold Chrysanthemum");
	CHECK(NumberAttribute(world, "FireworksBursts") == Approx(0.0));

	// Before the first launch nothing is in the air.
	field.Run(0.3f);
	CHECK(NumberAttribute(world, "FireworksBursts") == Approx(0.0));
	CHECK(field.LiveStars().empty());

	// The shell climbs for 1.45 s before it bursts: still nothing at 1.2 s,
	// a full burst of stars shortly after.
	field.Run(0.9f);
	CHECK(NumberAttribute(world, "FireworksBursts") == Approx(0.0));
	field.Run(1.1f);
	CHECK(NumberAttribute(world, "FireworksBursts") >= 1.0);
	CHECK(StringAttribute(world, "FireworksPreset") == "Gold Chrysanthemum");

	const std::vector<engine::core::Vector3> stars = field.LiveStars();
	CHECK(stars.size() >= 40);
	if (stars.size() >= 2) {
		double furthest = 0.0;
		for (size_t index = 0; index < stars.size(); ++index) {
			for (size_t other = index + 1; other < stars.size(); ++other) {
				const double dx = stars[index].X - stars[other].X;
				const double dy = stars[index].Y - stars[other].Y;
				const double dz = stars[index].Z - stars[other].Z;
				furthest = std::max(furthest, std::sqrt(dx * dx + dy * dy + dz * dz));
			}
		}
		// A 15.5 studs/s shell after a second of drag spans well over 10 studs.
		CHECK(furthest > 10.0);
		for (const auto &place : stars) {
			// The burst is up in the sky, not at the mortar.
			CHECK(place.Y > 20.0);
		}
	}

	// A live star carries its spark and smoke trail emitters.
	const Entity pool = InScene(world, "FireworksPool");
	const engine::ecs::ClassId emitterClass = engine::ecs::Classes::Find(Name("ParticleEmitter"));
	bool trailFound = false;
	world.EachChild(pool, [&](Entity child) {
		if (trailFound || world.InstanceNameOf(child) != Name("Star")) return;
		const auto *visual = world.Get<engine::scene::Visual>(child);
		if (visual == nullptr || !visual->Visible) return;
		trailFound = world.FindFirstChildOfClass(child, emitterClass) != engine::ecs::NULL_ENTITY;
	});
	CHECK(trailFound);

	// The automatic show launches again and bursts a second time.
	field.Run(7.5f);
	CHECK(NumberAttribute(world, "FireworksBursts") >= 2.0);

	INFO(field.Runtime->LastError());
	CHECK(field.Runtime->LastError().empty());
}
