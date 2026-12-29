// The storm demos without a picture: Weather.luau turns to every weather it has a button for, tells its
// stories and buries the country in snow, and Tornado.luau tears a town up and puts it back.

#include <engine/assets/Packaged.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.storms")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.weather.consumers")

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;

	// Long ticks: a storm is a matter of minutes, and nothing here is about a single step.
	constexpr float TICK = 1.0f / 20.0f;

	// One storm demo that runs, with what its panel asks for.
	struct StormSuite {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		engine::ecs::Store World{"storm_suite"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		StormSuite(const char *demo, std::string_view attributes) {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
			engine::core::Flags::Reset();
			REQUIRE(engine::examples::DeclareFlags());
			REQUIRE(
				engine::core::Flags::Set(
					"demo.attributes", attributes, engine::core::FlagSource::CommandLine
				) == engine::core::FlagStatus::Applied
			);
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfBoth();
			engine::physics::PreparePhysicsWorld(World);
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath(demo), error, &Runtime, &limits
			);
			INFO(error);
			REQUIRE(loaded);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
		}
		StormSuite(const StormSuite &) = delete;
		StormSuite &operator=(const StormSuite &) = delete;
		~StormSuite() {
			engine::core::Flags::Reset();
			engine::core::Paths::SetAssetsOverride(Previous);
		}

		void Go(float seconds) {
			for (float gone = 0; gone < seconds; gone += TICK)
				Systems.Tick(World, TICK);
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		// Asks for something as a button of the panel does.
		void Ask(const std::string &action, const std::string &value = "nil") {
			const std::string asks = "game:GetService('ReplicatedStorage').StormControl:FireServer('" +
									 action + "', " + value + ")";
			INFO(asks);
			REQUIRE(Runtime->Run(asks));
			// The answer is published ten times a second.
			Go(0.2f);
		}

		// Checks a Luau expression. `state` is what the panel reads and `weather` works the weather out.
		void Holds(const std::string &expression) {
			INFO(expression);
			const bool held = Runtime->Run(
				"local state = game:GetService('ReplicatedStorage').StormState\n"
				"local weather = game:GetService('Lighting'):FindFirstChildWhichIsA('WeatherCompute', true)\n"
				"local ground = workspace.Terrain\n"
				"local town = workspace.Town\n"
				"assert(" +
				expression + ")"
			);
			INFO(Runtime->LastError());
			CHECK(held);
		}

		double Number(const char *key) {
			const Entity state = World.FindFirstChild(World.FindFirstRoot("ReplicatedStorage"), "StormState");
			engine::ecs::AttributeValue value;
			REQUIRE(engine::ecs::GetAttribute(World, state, Name(key), value));
			return value.Double;
		}

		size_t PartsOfTheTown() {
			size_t parts = 0;
			World.EachDescendant(
				World.FindFirstChild(engine::scene::WorkspaceOf(World), "Town"), [&](Entity) { ++parts; }
			);
			return parts;
		}
	};
}

TEST_CASE("the weather demo turns to every weather, tells its stories and snows in", "[examples][weather]") {
	StormSuite suite("Weather.luau", "Look=Clear");
	suite.Go(0.5f);
	suite.Holds("state:GetAttribute('Look') == 'Clear' and weather.PrecipitationRate < 0.1");
	// The town stands on level ground, on which its trees and fields grow.
	suite.Holds("math.abs(ground:FindGround(Vector3.new(200, 50, -120), Vector3.new(0, -100, 0)).Y) < 0.1");
	suite.Holds(
		"#town:GetChildren() > 20 and workspace['Town trees'] and workspace.Wheat and workspace.Meadow"
	);

	for (const char *look :
		 {"Fair cumulus",
		  "Broken cloud",
		  "Overcast",
		  "Fog",
		  "Drizzle",
		  "Rain",
		  "Downpour",
		  "Breeze",
		  "Gale",
		  "Dust storm",
		  "Snow",
		  "Blizzard",
		  "Thunderstorm",
		  "Dry lightning",
		  "Hail storm",
		  "Shelf cloud",
		  "Squall line",
		  "Supercell",
		  "Hurricane"}) {
		suite.Ask("Look", "'" + std::string(look) + "'");
		suite.Holds("state:GetAttribute('Look') == '" + std::string(look) + "'");
	}
	suite.Ask("Look", "'Weather of nobody'");
	suite.Holds("state:GetAttribute('Look') == 'Hurricane'");

	// A weather comes over some seconds, and what falls and blows is the engine's own weather.
	suite.Ask("Look", "'Squall line'");
	suite.Go(10);
	suite.Holds("weather.PrecipitationRate > 80 and state:GetAttribute('Rain') > 80");
	suite.Holds("weather.WindMetresPerSecond.Magnitude > 20 and weather.LightningRate > 0");
	suite.Holds("workspace['Rain and snow'].Source == weather");

	// A slider changes what is there now, and nonsense changes nothing.
	suite.Ask("SetWind", "3");
	suite.Ask("SetWind", "0/0");
	suite.Ask("SetWind", "'much'");
	suite.Holds("math.abs(state:GetAttribute('SetWind') - 3) < 0.5");

	// Snow comes down the hills until it lies in the town, and clearing weather with a reset takes it away.
	suite.Ask("Look", "'Blizzard'");
	suite.Go(32);
	suite.Holds("ground.Snow.MinimumHeight < -60 and not workspace.Meadow.Enabled");
	suite.Ask("Look", "'Clear'");
	suite.Go(10);
	suite.Ask("Reset");
	suite.Go(1);
	suite.Holds("ground.Snow.MinimumHeight > 1000 and workspace.Meadow.Enabled");

	for (const char *story : {"Passing storm", "Tornado outbreak", "Hurricane landfall", "Cold front"}) {
		suite.Ask("Story", "'" + std::string(story) + "'");
		suite.Holds("state:GetAttribute('Story') == '" + std::string(story) + "'");
	}
	// The second chapter of the last one follows by itself, and a weather of one's own ends the story.
	suite.Go(19);
	suite.Holds("state:GetAttribute('Look') == 'Downpour'");
	suite.Ask("Look", "'Fog'");
	suite.Holds("state:GetAttribute('Story') == ''");
}

TEST_CASE("the tornado demo tears its town up and puts it back", "[examples][tornado]") {
	StormSuite suite("Tornado.luau", "Size=EF5,At=60");
	const size_t whole = suite.PartsOfTheTown();
	REQUIRE(whole > 500);
	suite.Go(1);
	CHECK(suite.World.CountMatching<engine::scene::WeatherVortex>() == 1);
	suite.Holds("workspace.Funnel.Source == weather.Tornado and workspace.Specks.Source == weather.Tornado");

	// The wind on the ground is there first, and the funnel comes down out of the cloud after it.
	suite.Go(6);
	const std::string foot =
		"weather.Tornado:SampleVortex(state:GetAttribute('Foot1') + Vector3.new(0, 5, 0))";
	suite.Holds("state:GetAttribute('Force1') > 40 and " + foot + ".Condensation < 0.05");
	suite.Go(22);
	suite.Holds(foot + ".Condensation > 0.3");
	CHECK(suite.Number("Torn") > 60);
	CHECK(suite.Number("Lifted") >= 1);

	suite.Ask("Reset");
	CHECK(suite.Number("Torn") == 0);
	CHECK(suite.Number("Lifted") == 0);
	CHECK(suite.PartsOfTheTown() == whole);
	CHECK(suite.World.CountMatching<engine::scene::WeatherVortex>() == 1);

	for (const char *size : {"EF0", "EF1", "EF2", "EF3", "EF4", "EF5", "Monster"}) {
		suite.Ask("Size", "'" + std::string(size) + "'");
		suite.Holds("state:GetAttribute('Size') == '" + std::string(size) + "'");
	}
	for (const char *shape : {"Stovepipe", "Wedge", "Rope", "Snake", "Many whirls", "Cone"}) {
		suite.Ask("Shape", "'" + std::string(shape) + "'");
		suite.Holds("state:GetAttribute('Shape') == '" + std::string(shape) + "'");
	}
	suite.Ask("Do", "'Three at once'");
	CHECK(suite.World.CountMatching<engine::scene::WeatherVortex>() == 3);
	suite.Ask("Do", "'Come to me'");
	suite.Ask("Pause", "true");
	suite.Holds("weather.Paused");
	suite.Ask("Pause", "false");
	// They get thin and lift off.
	suite.Ask("Do", "'Lift off'");
	suite.Go(18);
	CHECK(suite.World.CountMatching<engine::scene::WeatherVortex>() == 0);

	for (const char *file : {"wind", "circulation", "rain", "debris", "thunder", "hail"}) {
		INFO(file);
		const auto shipped = engine::assets::FindPackaged(
			engine::assets::PackagedRoot(), "demoassets/shared/audio/storm/" + std::string(file) + ".wav"
		);
		REQUIRE(shipped.has_value());
		CHECK(std::filesystem::file_size(*shipped) > 1024U);
	}
}
