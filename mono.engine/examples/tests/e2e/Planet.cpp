// The world of the planet demo and its flight: down from space, along the ground and out again,
// over the land as the engine has it and never through it. What grows there, and how low the free eye goes.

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
#include <engine/world/WorldOrigin.hpp>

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

// The free eye down onto a steep slope and along it, and through the surface of half a metre of water, where
// it stops half in, goes on to the bed and comes out again. Both begin with a look for such a place about
// `Latitude` and `Longitude`, from far off first and then, with the world's zero there, on the metre.
constexpr const char *PLACES = R"(
local ground = workspace.Terrain
local planet = ground[BODY]
local METRE = 360 / (2 * math.pi * planet.Radius)
local function heightAt(latitude, longitude)
	local high = planet.Relief * 2
	local above = planet:PointAt(latitude, longitude, high)
	local found = ground:FindGround(above, (planet:PointAt(latitude, longitude, 0) - above) * 2)
	return if found then planet:GetAltitudeAt(found) else 0
end
local function search(steep, latitude, longitude, within, wide, tries)
	local random = Random.new(9)
	local most, best = 0, nil
	for _ = 1, tries do
		local a, b = latitude + random:NextNumber(-within, within), longitude + random:NextNumber(-within, within)
		local height = heightAt(a, b)
		if steep and (height > 5 or not planet.HasSea) then
			local east = heightAt(a, b + wide * METRE / math.cos(math.rad(a))) - height
			local north = heightAt(a + wide * METRE, b) - height
			local rises = math.sqrt(east * east + north * north) / wide
			-- Of a cliff nobody can say how steep it is just where the eye comes down.
			if rises > most and rises < 1.2 then
				most, best = rises, { a, b, height }
			end
		elseif not steep and math.abs(height) < 100 then
			-- Along the shore to where the sea is as deep as that.
			local near, far = a, a + math.min(within, 0.05)
			local under = height + 0.5 < 0
			if (heightAt(far, b) + 0.5 < 0) ~= under then
				for _ = 1, 40 do
					local middle = (near + far) / 2
					if (heightAt(middle, b) + 0.5 < 0) == under then near = middle else far = middle end
				end
				best = { near, b, heightAt(near, b) }
				break
			end
		end
	end
	assert(best, "no such place")
	return best[1], best[2], best[3], math.deg(math.atan(most))
end
)";

constexpr const char *COARSE = R"(
local latitude, longitude = search(STEEP, 0, SIDE, 60, 20, 6000)
workspace:SetAttribute("Latitude", latitude)
workspace:SetAttribute("Longitude", longitude)
local at = planet:PointAt(latitude, longitude, 0)
workspace:SetAttribute("X", at.X)
workspace:SetAttribute("Y", at.Y)
workspace:SetAttribute("Z", at.Z)
)";

constexpr const char *SINKS = R"(
local folder = game:GetService("ServerScriptService"):FindFirstChild("PlanetFree", true).Parent
local PlanetFree = require(folder.PlanetFree)
local DOWN, UP, AHEAD = Vector3.new(0, -1, 0), Vector3.new(0, 1, 0), Vector3.new(0, 0, 1)
local latitude, longitude, height, slope =
	search(STEEP, workspace:GetAttribute("Latitude"), workspace:GetAttribute("Longitude"), 100 * METRE, 1, 1500)
local function say(name, value)
	workspace:SetAttribute(name, value)
end
local eye = { CFrame = CFrame.identity, FieldOfView = 60, NearPlaneZ = 0.1 }
local free = PlanetFree.new(eye, ground, { planet })
do
	local at = planet:PointAt(latitude, longitude, height + 4)
	local up = workspace:GetUpAt(at)
	eye.CFrame = CFrame.lookAlong(at, up:Cross(Vector3.yAxis).Unit, up)
end
-- Whether there is ground in any of many directions, without what the eye itself goes by: 0.17 m is further than
-- any corner of its near plane.
local function touches(at)
	for index = 0, 63 do
		local high = 1 - (2 * index + 1) / 64
		local turn = index * 2.39996
		local wide = math.sqrt(1 - high * high)
		if ground:GetDistance(at + Vector3.new(wide * math.cos(turn), high, wide * math.sin(turn)) * 0.17) < 0 then
			return true
		end
	end
	return false
end
local function over()
	return planet:GetAltitudeAt(eye.CFrame.Position) - planet.SeaLevel
end
local touched, jolt, before, passes, fastest = 0, 0, Vector3.zero, 0, 0
local function fly(frames, way)
	for _ = 1, frames do
		local from, high = eye.CFrame.Position, over()
		free:Step(1 / 60, way, Vector2.zero)
		local went, now = (eye.CFrame.Position - from) * 60, over()
		touched += if touches(eye.CFrame.Position) then 1 else 0
		if ground:GetDistance(from) < 4 then
			jolt = math.max(jolt, (went - before).Magnitude)
		end
		before = went
		passes += if (now < 0) ~= (high < 0) then 1 else 0
		if math.abs(now) < 0.1 then
			fastest = math.max(fastest, math.abs(now - high) * 60)
		end
	end
end
if STEEP then
	fly(480, DOWN)
	fly(60, Vector3.zero)
	say("Slope", slope)
	say("Rest", (free:Nearness(eye.CFrame.Position)))
	say("Down", ground:GetDistance(eye.CFrame.Position))
	local from = eye.CFrame.Position
	fly(300, AHEAD)
	fly(300, (AHEAD + DOWN).Unit)
	say("Went", (eye.CFrame.Position - from).Magnitude)
else
	say("Deep", workspace:GetWaterAt(planet:PointAt(latitude, longitude, height + 0.1)).RestHeight - height)
	local frames = 0
	while over() > 0.01 and frames < 900 do
		fly(1, DOWN)
		frames += 1
	end
	fly(120, Vector3.zero)
	say("HalfIn", over())
	fly(480, DOWN)
	say("Under", over())
	say("Rest", (free:Nearness(eye.CFrame.Position)))
	fly(240, UP)
	say("Out", over())
end
say("Passes", passes)
say("PassSpeed", fastest)
say("Touched", touched)
say("Jolt", jolt)
-- A lens so wide that its corners would reach further.
eye.FieldOfView, eye.NearPlaneZ = 110, 0.2
fly(600, DOWN)
say("WideRest", (free:Nearness(eye.CFrame.Position)))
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

	const auto run = [&](const std::string &source, const char *name) {
		const bool ran_ = runtime->Run(source, name);
		INFO(runtime->LastError());
		REQUIRE(ran_);
		REQUIRE(runtime->LastError().empty());
	};
	for (const std::string body : {"Aurelia", "Ihy"})
		for (const double side : {0.0, 180.0})
			for (const bool steep : {true, false}) {
				if (!steep && body != "Aurelia") continue;
				INFO(body << ", side " << side << (steep ? ", a slope" : ", a shore"));
				const std::string places = "local BODY, SIDE, STEEP = '" + body + "', " +
										   std::to_string(side) + (steep ? ", true" : ", false") + PLACES;
				run(places + COARSE, "coarse");
				// A client's zero follows its camera, and half a million metres from it a float knows no
				// hand's breadth.
				const double step = engine::world::WorldOriginOf(store).Step;
				const auto steps = [&](const char *axis) {
					return int64_t(std::llround(NumberAttribute(store, axis) / step));
				};
				REQUIRE(engine::world::ShiftWorldOrigin(store, {steps("X"), steps("Y"), steps("Z")}));
				run(places + SINKS, "sinks");
				CHECK(NumberAttribute(store, "Rest") > 0.2);
				CHECK(NumberAttribute(store, "Rest") < 0.3);
				// 3 m a second come within some frames: whoever holds a key is not shaken.
				CHECK(NumberAttribute(store, "Touched") == 0.0);
				CHECK(NumberAttribute(store, "Jolt") < 1.0);
				CHECK(NumberAttribute(store, "WideRest") > 0.75);
				if (steep) {
					// Without its map the planet has none but gentle slopes. The asteroid is rugged.
					const double slope = NumberAttribute(store, "Slope");
					CHECK(slope > (body == "Aurelia" ? 5.0 : 35.0));
					// It went straight down, and it is that much further that way than to the nearest ground.
					const double leans = std::cos(slope * 3.14159265 / 180.0);
					CHECK(
						std::abs(
							NumberAttribute(store, "Down") * leans / NumberAttribute(store, "Rest") - 1.0
						) < 0.1
					);
					CHECK(NumberAttribute(store, "Went") > 12.0);
					continue;
				}
				CHECK(std::abs(NumberAttribute(store, "Deep") - 0.5) < 0.05);
				CHECK(std::abs(NumberAttribute(store, "HalfIn")) < 0.1);
				CHECK(NumberAttribute(store, "Under") < -0.15);
				CHECK(NumberAttribute(store, "Out") > 0.5);
				// Once in and once out, and slowly both times.
				CHECK(NumberAttribute(store, "Passes") == 2.0);
				CHECK(NumberAttribute(store, "PassSpeed") < 0.7);
			}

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
