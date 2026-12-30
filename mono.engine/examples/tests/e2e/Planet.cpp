// The world of the planet demo and its flight: down from space, along the ground and out again,
// over the land as the engine has it and never through it. And what grows there.

#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.planet")
TEST_TIER("e2e")
TEST_DEPENDS("engine.examples.scene")

using engine::core::Name;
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

	double NumberAttribute(Store &store, std::string_view name) {
		engine::ecs::AttributeValue value;
		INFO(name);
		REQUIRE(engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value));
		if (value.Type == engine::ecs::PropertyType::Double) return value.Double;
		REQUIRE(value.Type == engine::ecs::PropertyType::Int32);
		return value.Int32;
	}
}

// What the camera of the demo does, for every tenth of a second of the flight.
constexpr const char *FLIGHT = R"(
local script = game:GetService("ServerScriptService"):FindFirstChild("PlanetFlight", true).Parent
local PlanetFlight = require(script.PlanetFlight)
local ground = workspace.Terrain
local planet = ground.Aurelia
local function heightAt(latitude, longitude)
	local above = planet:PointAt(latitude, longitude, 14000)
	local found = ground:FindGround(above, workspace:GetUpAt(above) * -26000)
	return math.max(if found then planet:GetAltitudeAt(found) else 0, planet.SeaLevel)
end
local course = { Latitude = 18, Longitude = -45, Heading = 350 }
local path = PlanetFlight.Plan(course, planet.Radius, heightAt)
local least, jump, turn = math.huge, 0, 0
local lastSpeed, lastPitch
for step = 0, PlanetFlight.Seconds * 10 do
	local pose = PlanetFlight.At(path, step / 10)
	if pose.Altitude < 30000 then
		least = math.min(least, pose.Altitude - heightAt(pose.Latitude, pose.Longitude))
	end
	if lastSpeed then
		jump = math.max(jump, pose.Speed / lastSpeed, lastSpeed / pose.Speed)
		turn = math.max(turn, math.abs(math.deg(pose.Pitch - lastPitch)))
	end
	lastSpeed, lastPitch = pose.Speed, pose.Pitch
end
local first, last, low = PlanetFlight.At(path, 0), PlanetFlight.At(path, PlanetFlight.Seconds), PlanetFlight.At(path, PlanetFlight.Low)
workspace:SetAttribute("Least", least)
workspace:SetAttribute("Jump", jump)
workspace:SetAttribute("Turn", turn)
workspace:SetAttribute("First", first.Altitude)
workspace:SetAttribute("Last", last.Altitude)
workspace:SetAttribute("LowOff", math.abs(low.Latitude - 18) + math.abs(low.Longitude + 45))
local up = workspace:GetUpAt(planet:PointAt(18, -45, 0))
-- What grows on the land between 60 degrees south and north, from a layer that has every biome.
local vegetation = game:GetService("VegetationService")
local plants, upright, tilt, high, kinds, biomes = 0, 0, 0, 0, {}, {}
for latitude = -60, 60, 20 do
	for longitude = -180, 160, 20 do
		local above = planet:PointAt(latitude, longitude, 14000)
		local found = ground:FindGround(above, workspace:GetUpAt(above) * -26000)
		if found and planet:GetAltitudeAt(found) > planet.SeaLevel + 5 then
			for _, plant in vegetation:GetPlantsNear(found, 12, ground["Plants of Aurelia"], { Ground = false }) do
				plants += 1
				kinds[plant.Species] = true
				local up = workspace:GetUpAt(plant.Position)
				-- A log or a cushion lies as the ground does.
				if vegetation:GetRecipe(plant.Species).Placement.SlopeAlign == 0 then
					upright += 1
					tilt = math.max(tilt, math.deg(math.acos(math.min(plant.Up:Dot(up), 1))))
				end
				local root = ground:FindGround(plant.Position + up * 50, up * -100)
				high = math.max(high, if root then (plant.Position - root):Dot(up) else 100)
			end
			for name in planet:GetBiomeAt(found) or {} do
				biomes[name] = true
			end
		end
	end
end
local function count(of)
	local number = 0
	for _ in of do
		number += 1
	end
	return number
end
workspace:SetAttribute("Plants", plants)
workspace:SetAttribute("Upright", upright)
workspace:SetAttribute("Kinds", count(kinds))
workspace:SetAttribute("Biomes", count(biomes))
workspace:SetAttribute("Tilt", tilt)
workspace:SetAttribute("High", high)
workspace:SetAttribute("Sun", math.deg(math.asin(PlanetFlight.Sun(course, 34, 118):Dot(up))))
)";

TEST_CASE(
	"the flight of the planet demo keeps over the land from space and back, and plants stand along its up",
	"[examples][scene][planet]"
) {
	const StagedAssets assets;
	engine::core::Flags::Reset();
	REQUIRE(engine::examples::DeclareFlags());
	REQUIRE(
		engine::core::Flags::Set("demo.attributes", "Map=noise", engine::core::FlagSource::CommandLine) ==
		engine::core::FlagStatus::Applied
	);
	Store store("planet.flight");
	Scheduler systems;
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		store, systems, engine::examples::ExamplePath("Planet.luau"), error, &runtime
	);
	engine::core::Flags::Reset();
	INFO(error);
	REQUIRE(loaded);
	REQUIRE(runtime != nullptr);
	for (int tick = 0; tick < 10; ++tick)
		systems.Tick(store, 1.0f / 60.0f);
	const engine::scene::PlanetSet planets = engine::scene::PlanetsOf(store);
	// Aurelia, its moon and six asteroids.
	REQUIRE(planets.Count == 8);
	const auto largest =
		std::ranges::max(planets.All(), {}, [](const auto &body) { return body.Planet.Radius; });
	CHECK(largest.Planet.Radius == 1'000'000.0f);

	const bool ran = runtime->Run(FLIGHT, "flight");
	INFO(runtime->LastError());
	REQUIRE(ran);
	REQUIRE(runtime->LastError().empty());
	// Low enough to see what lies on the ground, and never in it.
	CHECK(NumberAttribute(store, "Least") > 40.0);
	CHECK(NumberAttribute(store, "Least") < 150.0);
	// A tenth of a second later it is hardly faster and looks hardly elsewhere.
	CHECK(NumberAttribute(store, "Jump") < 1.1);
	CHECK(NumberAttribute(store, "Turn") < 0.6);
	CHECK(NumberAttribute(store, "First") > 1'500'000.0);
	CHECK(NumberAttribute(store, "Last") > 1'500'000.0);
	CHECK(NumberAttribute(store, "LowOff") < 1e-6);
	CHECK(std::abs(NumberAttribute(store, "Sun") - 34.0) < 0.01);
	// Trees and bushes of many biomes, each along the up of its place and with its foot in the ground.
	CHECK(NumberAttribute(store, "Biomes") >= 8.0);
	CHECK(NumberAttribute(store, "Plants") > 100.0);
	CHECK(NumberAttribute(store, "Kinds") >= 15.0);
	CHECK(NumberAttribute(store, "Upright") > 80.0);
	CHECK(NumberAttribute(store, "Tilt") < 1.0);
	CHECK(NumberAttribute(store, "High") < 0.1);
}
