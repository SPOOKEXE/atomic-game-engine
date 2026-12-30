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
-- How far apart two numbers next to each other are there in 32 bits: an eighth of a metre at 1,049 km.
local function stepAt(coordinate)
	return 2 ^ (math.floor(math.log(math.max(math.abs(coordinate), 1), 2)) - 23)
end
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
				-- What both places lose by being written so far from the middle of the world is no gap.
				local lost = math.abs(up.X) * stepAt(plant.Position.X)
					+ math.abs(up.Y) * stepAt(plant.Position.Y)
					+ math.abs(up.Z) * stepAt(plant.Position.Z)
				high = math.max(high, if root then (plant.Position - root):Dot(up) - lost else 100)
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

// What `PlanetSea` says of places in all seas and lakes, and the bodies of the large animals there.
constexpr const char *WATERS = R"(
local script = game:GetService("ServerScriptService"):FindFirstChild("PlanetSea", true).Parent
local Grid, Where = require(script.PlanetSea.Grid), require(script.PlanetSea.Where)
local Animals, Body = require(script.PlanetSea.Animals), require(script.PlanetLife.Body)
local ground = workspace.Terrain
local planet = ground.Aurelia
Grid.Sow(planet.Seed)
local asker = { Ground = ground, Planet = planet, Radius = planet.Radius }
local cells = Grid.new(planet.Radius, 192)
local wrong, again, wet, shallow, reefs, kelps, meadows = 0, 0, 0, 0, 0, 0, 0
local least, most = 1, 0
for index = 1, 6000 do
	local chance = Grid.Hash(index, 1, 1)
	least, most = math.min(least, chance), math.max(most, chance)
	local row = math.floor(cells.Rows * (0.05 + 0.9 * chance))
	local cell = cells:At(row, math.floor(Grid.Hash(index, 1, 2) * 1000))
	local floor = Where.At(asker, cell, 3)
	if floor then
		wet += 1
		if floor.Shallowest < 30 and floor.Deepest > 1 then
			shallow += 1
			local same = Where.At(asker, cell, 3)
			for try = 1, 40 do
				local east, north = (Grid.Hash(cell.Key, try, 1) * 2 - 1) * floor.HalfEast, (Grid.Hash(cell.Key, try, 2) * 2 - 1) * floor.HalfNorth
				local depth, dx, dn = Where.Depth(floor, east, north)
				local reef, kelp = Where.Reef(floor, east, north, depth), Where.Kelp(floor, east, north, depth)
				local grass, pond = Where.Grass(floor, east, north, depth, math.sqrt(dx * dx + dn * dn)), Where.Pond(floor, east, north, depth)
				reefs += if reef > 0.3 then 1 else 0
				kelps += if kelp > 0.3 then 1 else 0
				meadows += if grass > 0.3 then 1 else 0
				-- Corals in the cold, kelp in the tropics, sea plants in a lake, or anything on dry land.
				wrong += if reef > 0 and (floor.Warm < 17 or depth > 42) or kelp > 0 and floor.Warm > 18 or not floor.Salt and reef + kelp + grass > 0 or floor.Salt and pond > 0 or depth < 0 and reef + kelp + grass + pond > 0 then 1 else 0
				again += if Where.Depth(same, east, north) ~= depth or Where.Reef(same, east, north, depth) ~= reef then 1 else 0
			end
		end
	end
end
local heavy, far, kinds = 0, 0, 0
for _, species in Animals do
	kinds += 1
	heavy = math.max(heavy, Body.Make(species, 1, 1).Corners / 3)
	far = math.max(far, Body.Make(species, 3, 1).Corners / 3)
end
workspace:SetAttribute("Wet", wet)
workspace:SetAttribute("Shallow", shallow)
workspace:SetAttribute("Reefs", reefs)
workspace:SetAttribute("Kelps", kelps)
workspace:SetAttribute("Meadows", meadows)
workspace:SetAttribute("Wrong", wrong)
workspace:SetAttribute("Again", again)
workspace:SetAttribute("Chances", most - least)
workspace:SetAttribute("Swimmers", kinds)
workspace:SetAttribute("Heavy", heavy)
workspace:SetAttribute("Far", far)
)";

TEST_CASE(
	"the flight of the planet demo keeps over the land from space and back, plants stand along its up, and "
	"each water holds what lives in such water",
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
	CHECK(NumberAttribute(store, "High") < 0.01);

	const bool dived = runtime->Run(WATERS, "waters");
	INFO(runtime->LastError());
	REQUIRE(dived);
	REQUIRE(runtime->LastError().empty());
	CHECK(NumberAttribute(store, "Wet") > 500.0);
	CHECK(NumberAttribute(store, "Shallow") > 20.0);
	CHECK(NumberAttribute(store, "Reefs") > 10.0);
	CHECK(NumberAttribute(store, "Kelps") > 10.0);
	CHECK(NumberAttribute(store, "Meadows") > 10.0);
	CHECK(NumberAttribute(store, "Wrong") == 0.0);
	CHECK(NumberAttribute(store, "Again") == 0.0);
	CHECK(NumberAttribute(store, "Chances") > 0.99);
	// The budget of one large animal near by and far off.
	CHECK(NumberAttribute(store, "Swimmers") == 10.0);
	CHECK(NumberAttribute(store, "Heavy") <= 3000.0);
	CHECK(NumberAttribute(store, "Far") <= 400.0);
}
