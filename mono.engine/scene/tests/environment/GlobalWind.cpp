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
	const Name wind("GlobalWind"), weathered("WindFromWeather");
	const auto windIs = [&] {
		Vector3 held{7.0f, 7.0f, 7.0f};
		REQUIRE(store.GetProperty(workspace, wind, &held, sizeof(held)));
		return held;
	};
	const auto follows = [&] {
		bool held = false;
		REQUIRE(store.GetProperty(workspace, weathered, &held, sizeof(held)));
		return held;
	};
	const auto blow = [&](Vector3 value) {
		return store.SetProperty(workspace, wind, &value, sizeof(value));
	};
	const auto follow = [&](bool value) {
		return store.SetProperty(workspace, weathered, &value, sizeof(value));
	};
	const Vector3 weather{3.0f, 0.0f, -4.0f};

	// A world that says nothing has the wind of its weather, and holds nothing for it.
	CHECK(windIs() == Vector3{});
	CHECK(follows());
	CHECK(FeltWind(GlobalWindOf(store), weather) == weather);
	REQUIRE(blow({}));
	REQUIRE(follow(true));
	CHECK(store.Resource<GlobalWind>() == nullptr);

	// Away from the weather zero is a calm.
	REQUIRE(follow(false));
	CHECK_FALSE(follows());
	CHECK(FeltWind(GlobalWindOf(store), weather) == Vector3{});

	// An authored wind blows as it is written, whatever the weather does.
	REQUIRE(blow({0.0f, 0.0f, 8.0f}));
	CHECK(FeltWind(GlobalWindOf(store), weather) == Vector3{0.0f, 0.0f, 8.0f});
	REQUIRE(follow(true));
	CHECK(FeltWind(GlobalWindOf(store), weather) == Vector3{0.0f, 0.0f, 8.0f});
	REQUIRE(follow(false));

	// A view's environment has it, with no `Lighting` in the world too.
	CHECK(EnvironmentOf(store).Wind == GlobalWind{{0.0f, 0.0f, 8.0f}, 0});
	Store bare("global-wind-bare");
	bare.SetResource(GlobalWind{{1.0f, 0.0f, 0.0f}, 0});
	CHECK(EnvironmentOf(bare).Wind == GlobalWind{{1.0f, 0.0f, 0.0f}, 0});

	// What is no number is refused and changes nothing. What is too much is cut.
	constexpr float NOTHING = std::numeric_limits<float>::quiet_NaN();
	constexpr float ENDLESS = std::numeric_limits<float>::infinity();
	CHECK_FALSE(blow({NOTHING, 0.0f, 0.0f}));
	CHECK_FALSE(blow({0.0f, ENDLESS, 0.0f}));
	CHECK(windIs() == Vector3{0.0f, 0.0f, 8.0f});
	CHECK_FALSE(follows());
	for (const float huge : {300.0f, std::numeric_limits<float>::max()}) {
		REQUIRE(blow({huge, 0.0f, -huge}));
		CHECK(windIs().Magnitude() == Approx(GlobalWind::MAXIMUM_SPEED));
		CHECK(windIs().X == Approx(-windIs().Z));
	}

	// A saved world has the wind again, and so has a server that takes over some of its cells.
	REQUIRE(blow({-6.0f, 0.0f, 2.5f}));
	const GlobalWind authored{{-6.0f, 0.0f, 2.5f}, 0};
	Store loaded("global-wind-loaded"), shard("global-wind-shard");
	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(GlobalWindOf(loaded) == authored);
	REQUIRE(TakeHomeTables(shard, WriteHomeTables(store)));
	CHECK(GlobalWindOf(shard) == authored);

	// A file or a peer may hold what no property takes.
	store.SetResource(GlobalWind{{NOTHING, 0.0f, 0.0f}, 1});
	CHECK(GlobalWindOf(store) == GlobalWind{});
	CHECK_FALSE(TakeHomeTables(shard, WriteHomeTables(store)));
	CHECK(GlobalWindOf(shard) == authored);
	store.SetResource(GlobalWind{{5.0f, 0.0f, 0.0f}, 2});
	CHECK(GlobalWindOf(store) == GlobalWind{});
	CHECK(follows());
}
