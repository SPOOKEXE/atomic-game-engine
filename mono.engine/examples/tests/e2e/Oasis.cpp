// The oasis demo without a picture: every side of the island is the shore it is named after,
// the sea looks for them, and the pool lies over the sea.

#include "../ShippedMaterials.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.oasis")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.smoothterrain")

TEST_CASE(
	"the oasis has a different shore on every side and fresh water in its middle", "[examples][scene]"
) {
	namespace scene = engine::scene;
	// Without them one thread makes all of the ground, which is most of the time spent here.
	struct Workers {
		Workers() {
			engine::parallel::Jobs::Start(4);
		}
		~Workers() {
			engine::parallel::Jobs::Stop();
		}
	} workers;
	const std::filesystem::path before = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
	engine::ecs::Store world("Oasis.luau");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	std::shared_ptr<engine::script::Runtime> running;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("Oasis.luau"), error, &running, &limits
	);
	engine::core::Paths::SetAssetsOverride(before);
	INFO(error);
	REQUIRE(loaded);

	const auto ground = scene::TerrainSnapshotOf(world);
	const auto heightAt = [&](double x, double z) {
		std::array<double, 3> hit{};
		const bool found = scene::TerrainHit(ground, {x, 200.0, z}, {0.0f, -1.0f, 0.0f}, 300.0, hit);
		return found ? hit[1] : -std::numeric_limits<double>::infinity();
	};
	// What one meets on the way in from the sea, along a bearing clockwise from north.
	struct Way {
		// Metres from the middle to the last water, and the heights that far inland of it.
		double Edge = 0.0, Inland2 = 0.0, Inland8 = 0.0;
		// The highest ground 25 to 60 metres out from the edge, and the lowest within 25.
		double Bar = -100.0, Trough = 100.0;
	};
	const auto along = [&](double bearing) {
		const double turn = bearing * std::numbers::pi / 180.0;
		const auto at = [&](double away) { return heightAt(std::sin(turn) * away, -std::cos(turn) * away); };
		Way way;
		// From the inside, or a rock before the shore would be taken for it.
		way.Edge = 40.0;
		while (way.Edge < 130.0 && at(way.Edge) > 0.0)
			way.Edge += 0.25;
		way.Inland2 = at(way.Edge - 2.0);
		way.Inland8 = at(way.Edge - 8.0);
		for (double out = 2.0; out < 60.0; out += 0.5) {
			const double height = at(way.Edge + out);
			if (out < 25.0)
				way.Trough = std::min(way.Trough, height);
			else
				way.Bar = std::max(way.Bar, height);
		}
		INFO(
			"bearing " << bearing << ": edge at " << way.Edge << " m, " << way.Inland2 << " and "
					   << way.Inland8 << " m high, trough " << way.Trough << ", bar " << way.Bar
		);
		CHECK(way.Edge > 55.0);
		CHECK(way.Edge < 110.0);
		return way;
	};
	const Way sand = along(186.0), pebbles = along(122.0), cliff = along(306.0), lagoon = along(45.0);
	CHECK(sand.Inland8 < 1.1);
	CHECK(pebbles.Inland8 > 1.5);
	CHECK(pebbles.Inland8 < 3.0);
	CHECK(cliff.Inland8 > 7.0);
	// A reef that almost shows, with deeper water behind it.
	CHECK(lagoon.Bar > -0.8);
	CHECK(lagoon.Bar < 0.6);
	CHECK(lagoon.Trough < lagoon.Bar - 0.5);
	// A bar the higher waves break on, under water at all times, and a trough before the beach.
	CHECK(sand.Bar > -1.3);
	CHECK(sand.Bar < -0.4);
	CHECK(sand.Trough < sand.Bar - 0.2);

	// The sea finds the shores by itself, in a box that has all of the island and deep water
	// at its sides. The pool is higher than the sea, and its bed lies under its surface.
	size_t seas = 0, pools = 0;
	world.Each<const scene::WaterBody, const scene::Transform>(
		[&](engine::ecs::Entity, const scene::WaterBody &water, const scene::Transform &placed) {
			const engine::core::Vector3 middle = placed.Frame.Position;
			if (water.Shape == scene::WaterShape::Ocean) {
				++seas;
				CHECK(water.ShoreWaves);
				for (double share = -0.49; share < 0.5; share += 0.07) {
					CHECK(heightAt(water.Size.X * share, water.Size.Z * 0.49) < -10.0);
					CHECK(heightAt(water.Size.X * 0.49, water.Size.Z * share) < -10.0);
				}
			} else {
				++pools;
				CHECK(middle.Y > 1.5f);
				CHECK(heightAt(middle.X, middle.Z) < middle.Y - 1.0f);
				CHECK(heightAt(middle.X + water.Size.X * 0.5, middle.Z) > middle.Y);
				CHECK(heightAt(middle.X, middle.Z + water.Size.Z * 0.5) > middle.Y);
			}
		}
	);
	CHECK(seas == 1);
	CHECK(pools == 1);

	// Of the arch both sides stand on the ground, the far one on the cliff, high enough for a
	// character. Of the round one the far side hangs over the sea.
	const auto mouth = [&](const char *name) {
		std::optional<engine::core::Vector3> place;
		world.Each<const scene::Wormhole, const scene::Transform>(
			[&](engine::ecs::Entity entity, const scene::Wormhole &, const scene::Transform &placed) {
				if (world.InstanceNameOf(entity) == engine::core::Name(name)) place = placed.Frame.Position;
			}
		);
		REQUIRE(place);
		return *place;
	};
	for (const char *side : {"ArchA", "ArchB"}) {
		const engine::core::Vector3 middle = mouth(side);
		const double over = middle.Y - heightAt(middle.X, middle.Z);
		INFO(side << " is " << over << " m over the ground");
		CHECK(over > 2.7);
		CHECK(over < 3.8);
	}
	CHECK(mouth("ArchB").Y > mouth("ArchA").Y + 5.0f);
	const engine::core::Vector3 far = mouth("Over the sea");
	CHECK(heightAt(far.X, far.Z) < 0.0);
	CHECK(far.Y > 5.0f);

	// The boulders are made after the camera is there, while the script sleeps.
	const auto boulders = [&] {
		size_t count = 0;
		world.Each<const scene::Collider>([&](engine::ecs::Entity part, const scene::Collider &) {
			count += world.InstanceNameOf(part) == engine::core::Name("Boulder");
		});
		return count;
	};
	for (int beat = 0; beat < 200 && boulders() < 100; ++beat)
		REQUIRE(running->Heartbeat(1.0f / 60.0f));
	INFO(running->LastError() << " " << boulders() << " boulders");
	CHECK(boulders() >= 100);

	// Six kinds of ground, and the boulders wear one of them.
	const auto materials = engine::examples::test::MaterialsOf(world);
	CHECK(materials.size() == 6);
	CHECK(engine::examples::test::NotShipped(materials) == std::vector<std::string>{});
}
