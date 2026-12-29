// The night field and its shells: one effect each that climbs, bursts into a round of stars
// with trails along their paths and lamps riding on them, and starts more bursts at its stars.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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
			engine::effects::InstallParticles(World, 1u << 17);
		}

		// The game's scripts and then the particles, as a client runs them.
		void Run(float seconds) {
			const int ticks = static_cast<int>(std::lround(seconds * 60.0f));
			for (int tick = 0; tick < ticks; ++tick) {
				Systems.Tick(World, 1.0f / 60.0f);
				World.FlushSignals();
				// What was cloned out of storage counts as in the world from here on.
				(void)engine::scene::SyncWorldMembership(World);
				(void)engine::scene::ResolveAttachments(World);
				(void)engine::effects::StepEffects(World, 1.0f / 60.0f);
				(void)engine::effects::RefreshEmitters(World);
				(void)engine::effects::StepParticles(World, 1.0f / 60.0f);
			}
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		// Where the particles of one emitter of an effect are.
		std::vector<engine::core::Vector3> Places(Entity effect, std::string_view emitter) {
			std::vector<engine::core::Vector3> places;
			const Entity found = World.FindFirstChild(effect, emitter);
			REQUIRE(found != engine::ecs::NULL_ENTITY);
			const auto *slot = World.Get<engine::effects::EmitterSlot>(found);
			if (slot == nullptr || slot->Index == engine::effects::NO_SLOT) return places;
			const auto &pool = *World.Resource<engine::effects::ParticleSystem>();
			for (uint32_t row = 0; row < pool.RuntimeStates[slot->Index].Live; ++row)
				places.push_back(pool.States[pool.Blocks[slot->Index].First + row].Position);
			return places;
		}
	};
}

TEST_CASE("shells climb, burst, leave trails and burst again at each star", "[examples][scene][fireworks]") {
	const StagedAssets assets;
	Field field;
	Store &world = field.World;

	field.Run(0.1f);
	CHECK(InScene(world, "Rack") != engine::ecs::NULL_ENTITY);
	CHECK(InScene(world, "Ground") != engine::ecs::NULL_ENTITY);
	CHECK(NumberAttribute(world, "FireworksShots") == 0.0);

	// The show opens half a second in, with the shell that has a red heart.
	const std::string_view shown = "Gold Outer Red Inner";
	field.Run(0.3f);
	CHECK(InScene(world, shown) == engine::ecs::NULL_ENTITY);
	field.Run(1.0f);
	const Entity shell = InScene(world, shown);
	REQUIRE(shell != engine::ecs::NULL_ENTITY);
	CHECK(StringAttribute(world, "FireworksPreset") == shown);
	CHECK(NumberAttribute(world, "FireworksShots") == 1.0);
	CHECK(NumberAttribute(world, "FireworksBursts") == 0.0);

	// It climbs for 1.45 seconds, and until then nothing but the shell is up there.
	const auto climbing = field.Places(shell, "Shell");
	REQUIRE(climbing.size() == 1);
	CHECK(climbing[0].Y > 20.0f);
	const Entity burst = world.FindFirstChild(shell, "Burst");
	REQUIRE(burst != engine::ecs::NULL_ENTITY);
	CHECK(field.Places(burst, "Stars1").empty());
	const auto &flashes = world.Resource<engine::effects::EffectRuns>()->Flashes;
	CHECK(flashes.size() == 1);

	field.Run(1.3f);
	CHECK(NumberAttribute(world, "FireworksBursts") == 1.0);
	CHECK(field.Places(shell, "Shell").empty());
	const auto gold = field.Places(burst, "Stars1"), red = field.Places(burst, "Stars2");
	CHECK(gold.size() == 74);
	CHECK(red.size() == 38);

	// A round of stars is as far out on every side, and the red ones are inside it.
	const auto middle = [](const std::vector<engine::core::Vector3> &places) {
		engine::core::Vector3 sum;
		for (const auto &place : places)
			sum = sum + place;
		return sum * (1.0f / static_cast<float>(places.size()));
	};
	const auto reach = [](const std::vector<engine::core::Vector3> &places, engine::core::Vector3 from) {
		float least = 1e9f, most = 0.0f;
		for (const auto &place : places) {
			least = std::min(least, (place - from).Magnitude());
			most = std::max(most, (place - from).Magnitude());
		}
		return std::pair{least, most};
	};
	const engine::core::Vector3 heart = middle(gold);
	CHECK(heart.Y > 45.0f);
	const auto [near, far] = reach(gold, heart);
	CHECK(near > 10.0f);
	CHECK(far < near * 1.4f);
	CHECK(reach(red, middle(red)).second < near);

	// Sparks lie all along the ways of the stars and not only where these are, or were born.
	size_t between = 0;
	world.EachChild(burst, [&](Entity child) {
		const auto *emitter = world.Get<engine::effects::ParticleEmitter>(child);
		if (emitter == nullptr || emitter->TrailOf != world.FindFirstChild(burst, "Stars1") ||
			!emitter->Additive)
			return;
		const auto *slot = world.Get<engine::effects::EmitterSlot>(child);
		REQUIRE(slot != nullptr);
		const auto &pool = *world.Resource<engine::effects::ParticleSystem>();
		for (uint32_t row = 0; row < pool.RuntimeStates[slot->Index].Live; ++row) {
			const float out =
				(pool.States[pool.Blocks[slot->Index].First + row].Position - heart).Magnitude();
			between += out > near * 0.3f && out < near * 0.8f;
		}
	});
	CHECK(between > 500);

	// The flash of the burst still lights the field, and a lamp rides on one star in thirteen.
	CHECK(flashes.size() == 7);

	// The next shell is one star into five, and each of all of those into five again.
	field.Run(5.8f);
	const Entity cascade = InScene(world, "Cascade");
	REQUIRE(cascade != engine::ecs::NULL_ENTITY);
	size_t stars = 5;
	for (const std::string_view step : {"Burst", "Generation2", "Generation3", "Generation4"}) {
		INFO(step);
		const Entity effect = world.FindFirstChild(cascade, step);
		REQUIRE(effect != engine::ecs::NULL_ENTITY);
		CHECK(field.Places(effect, "Stars1").size() == stars);
		stars *= 5;
		field.Run(1.03f);
	}

	// When its last smoke is gone a shell is taken away, and the show has gone on.
	CHECK(InScene(world, shown) == engine::ecs::NULL_ENTITY);
	CHECK(NumberAttribute(world, "FireworksShots") == 1.0);
	CHECK(NumberAttribute(world, "FireworksBursts") == 2.0);
	CHECK(StringAttribute(world, "FireworksPreset") == "Cascade");
}
