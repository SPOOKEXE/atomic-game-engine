#include "streaming/ShardTables.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/GlobalWind.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

TEST_SUITE_ID("engine.scene.global-wind")
TEST_DEPENDS("engine.scene.part")

using namespace engine::scene;
using Catch::Approx;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

TEST_CASE("Workspace sets the wind that plants and water feel", "[scene][wind]") {
	RegisterSceneClasses();
	RegisterSceneComponents();
	Store store("global-wind");
	InstallServices(store);
	const Entity workspace = WorkspaceOf(store);
	const Name wind("GlobalWind"), scale("WindScale");
	const auto windIs = [&] {
		Vector3 held{7.0f, 7.0f, 7.0f};
		REQUIRE(store.GetProperty(workspace, wind, &held, sizeof(held)));
		return held;
	};
	const auto scaleIs = [&] {
		float held = -1.0f;
		REQUIRE(store.GetProperty(workspace, scale, &held, sizeof(held)));
		return held;
	};
	const auto blow = [&](Vector3 value) {
		return store.SetProperty(workspace, wind, &value, sizeof(value));
	};
	const auto turn = [&](float value) { return store.SetProperty(workspace, scale, &value, sizeof(value)); };
	const Vector3 weather{3.0f, 0.0f, -4.0f};

	// A world that says nothing has the wind of its weather, and holds nothing for it.
	CHECK(windIs() == Vector3{});
	CHECK(scaleIs() == 1.0f);
	CHECK(FeltWind(GlobalWindOf(store), weather) == weather);
	REQUIRE(blow({}));
	REQUIRE(turn(1.0f));
	CHECK(store.Resource<GlobalWind>() == nullptr);

	// The scale takes the weather's wind down, to a calm.
	REQUIRE(turn(0.5f));
	CHECK(FeltWind(GlobalWindOf(store), weather) == Vector3{1.5f, 0.0f, -2.0f});
	REQUIRE(turn(0.0f));
	CHECK(FeltWind(GlobalWindOf(store), weather) == Vector3{});

	// An authored wind blows in place of the weather's, and is scaled as well.
	REQUIRE(blow({0.0f, 0.0f, 8.0f}));
	CHECK(FeltWind(GlobalWindOf(store), weather) == Vector3{});
	REQUIRE(turn(2.0f));
	CHECK(FeltWind(GlobalWindOf(store), weather) == Vector3{0.0f, 0.0f, 16.0f});

	// A view's environment has it, with no `Lighting` in the world too.
	CHECK(EnvironmentOf(store).Wind == GlobalWind{{0.0f, 0.0f, 8.0f}, 2.0f});
	Store bare("global-wind-bare");
	bare.SetResource(GlobalWind{{1.0f, 0.0f, 0.0f}, 0.25f});
	CHECK(EnvironmentOf(bare).Wind == GlobalWind{{1.0f, 0.0f, 0.0f}, 0.25f});

	// What is no number is refused and changes nothing. What is too much is cut.
	constexpr float NOTHING = std::numeric_limits<float>::quiet_NaN();
	constexpr float ENDLESS = std::numeric_limits<float>::infinity();
	CHECK_FALSE(blow({NOTHING, 0.0f, 0.0f}));
	CHECK_FALSE(blow({0.0f, ENDLESS, 0.0f}));
	CHECK_FALSE(turn(NOTHING));
	CHECK_FALSE(turn(ENDLESS));
	CHECK(windIs() == Vector3{0.0f, 0.0f, 8.0f});
	CHECK(scaleIs() == 2.0f);
	for (const float huge : {300.0f, std::numeric_limits<float>::max()}) {
		REQUIRE(blow({huge, 0.0f, -huge}));
		CHECK(windIs().Magnitude() == Approx(GlobalWind::MAXIMUM_SPEED));
		CHECK(windIs().X == Approx(-windIs().Z));
	}
	REQUIRE(turn(-3.0f));
	CHECK(scaleIs() == 0.0f);
	REQUIRE(turn(1e6f));
	CHECK(scaleIs() == GlobalWind::MAXIMUM_SCALE);

	// A saved world has the wind again, and so has a server that takes over some of its cells.
	REQUIRE(blow({-6.0f, 0.0f, 2.5f}));
	REQUIRE(turn(0.4f));
	const GlobalWind authored{{-6.0f, 0.0f, 2.5f}, 0.4f};
	Store loaded("global-wind-loaded"), shard("global-wind-shard");
	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(GlobalWindOf(loaded) == authored);
	REQUIRE(TakeHomeTables(shard, WriteHomeTables(store)));
	CHECK(GlobalWindOf(shard) == authored);

	// A file or a peer may hold what no property takes.
	store.SetResource(GlobalWind{{NOTHING, 0.0f, 0.0f}, 1.0f});
	CHECK(GlobalWindOf(store) == GlobalWind{});
	CHECK_FALSE(TakeHomeTables(shard, WriteHomeTables(store)));
	CHECK(GlobalWindOf(shard) == authored);
	store.SetResource(GlobalWind{{5.0f, 0.0f, 0.0f}, -1.0f});
	CHECK(GlobalWindOf(store) == GlobalWind{});
	CHECK(scaleIs() == 1.0f);
}
