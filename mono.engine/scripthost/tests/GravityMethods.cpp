// Up, pull, altitude and climate through a real VM of each language, in a flat world, on a
// round body, under a controller, and after the world's origin moved.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.gravity")
TEST_TIER("fast")
TEST_DEPENDS("engine.scene.gravitycontroller")

using namespace engine;
using script::Language;

TEST_CASE("scripts ask which way is up and how hard it pulls, alike in both languages", "[script][gravity]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		const bool luau = language == Language::Luau;
		INFO((luau ? "Luau" : "JavaScript"));
		scene::RegisterSceneClasses();
		ecs::Store store("gravity-methods");
		scene::InstallServices(store);
		scene::PrepareGravity(store);
		const auto runtime = script::MakeRuntime(store, language);
		const auto run = [&](const char *source) {
			const bool ran = runtime->Run(source, "gravity");
			INFO(runtime->LastError());
			REQUIRE(ran);
		};

		run(luau ? R"(
local at = Vector3.new(3, 5, 7)
assert(workspace:GetUpAt(at) == Vector3.yAxis)
assert(math.abs(workspace:GetGravityAt(at).Y + 9.81) < 1e-4)
local crate = Instance.new("Part")
crate.Name = "Crate"
crate.Position = at
crate.Anchored = false
crate.Parent = workspace
assert(crate:GetGravityUp() == Vector3.yAxis)
local controller = Instance.new("GravityController")
controller.Direction = Vector3.new(2, 0, 0)
controller.Strength = 30
controller.Parent = crate
local planet = Instance.new("TerrainPlanet")
planet.Name = "Ball"
planet.Position = Vector3.new(0, -5000, 0)
planet.Radius = 4000
planet.Gravity = 5
assert(math.abs(planet:GetAltitudeAt(Vector3.zero) - 1000) < 1e-3, 'also before it is in the world')
assert(not pcall(function() workspace:GetUpAt(Vector3.new(0 / 0, 0, 0)) end))
assert(not pcall(function() (workspace :: any):GetAltitudeAt(Vector3.zero) end))
assert(not pcall(function() (planet :: any):GetUpAt(Vector3.zero) end))
planet.Parent = workspace.Terrain
)"
				 : R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const raises = (body) => { try { body(); } catch (_) { return true; } return false; };
const at = Vector3.new(3, 5, 7);
check(workspace.GetUpAt(at).Y === 1, 'flat up');
check(Math.abs(workspace.GetGravityAt(at).Y + 9.81) < 1e-4, 'flat pull');
const crate = Instance.new("Part");
crate.Name = "Crate";
crate.Position = at;
crate.Anchored = false;
crate.Parent = workspace;
check(crate.GetGravityUp().Y === 1, 'its up');
const controller = Instance.new("GravityController");
controller.Direction = Vector3.new(2, 0, 0);
controller.Strength = 30;
controller.Parent = crate;
const planet = Instance.new("TerrainPlanet");
planet.Name = "Ball";
planet.Position = Vector3.new(0, -5000, 0);
planet.Radius = 4000;
planet.Gravity = 5;
check(Math.abs(planet.GetAltitudeAt(Vector3.zero) - 1000) < 1e-3, 'altitude');
check(raises(() => workspace.GetUpAt(Vector3.new(NaN, 0, 0))), 'not a place');
check(raises(() => workspace.GetAltitudeAt(Vector3.zero)), 'class');
check(raises(() => planet.GetUpAt(Vector3.zero)), 'class');
planet.Parent = workspace.Terrain;
)");
		scene::SyncGravityControllers(store);

		const char *round = luau ? R"(
local planet = (workspace.Terrain :: any).Ball
local pole = planet:PointAt(90, 0)
local side = planet:PointAt(0, 90, 100)
local front = planet:PointAt(0, 0, 100)
local function near(a, b, by) return (a - b).Magnitude < by end
assert(near(workspace:GetUpAt(side), Vector3.xAxis, 1e-4), 'longitude 90 is +X')
assert(near(workspace:GetUpAt(front), Vector3.zAxis, 1e-4), 'longitude 0 is +Z')
assert(near(workspace:GetUpAt(pole), Vector3.yAxis, 1e-4), 'north is +Y')
assert(near(workspace:GetGravityAt(pole), Vector3.new(0, -5, 0), 1e-2))
assert(math.abs(planet:GetAltitudeAt(side) - 100) < 1e-2)
assert(math.abs(planet:GetAltitudeAt(pole)) < 1e-2)
local warm, cold = planet:GetClimateAt(front), planet:GetClimateAt(pole)
assert(warm.Temperature > cold.Temperature + 20, 'poles are cold')
assert(warm.Moisture >= 0 and warm.Moisture <= 1 and warm.Rock >= 0 and warm.Rock <= 1)
local total = 0
for name, share in planet:GetBiomeAt(side) do
	assert(type(name) == 'string' and share > 0)
	total += share
end
assert(math.abs(total - 1) < 1e-3, 'all of a place is some biome')
local low, high = planet:GetBiomeAt(pole), planet:GetBiomeAt(planet:PointAt(90, 0, 900))
assert(low.Ice == high.Ice and low.Ice > 0.5, 'the air over it does not count')
assert(planet:GetWeatherAt(side).Cloud == 0, 'no clouds, no weather')
local clouds = Instance.new("CloudCompute")
clouds.Cover = 0.9
clouds.Parent = game:GetService("Lighting")
local function falls(): (number, number, number)
	local rain, snow, dry = 0, 0, 0
	for latitude = -80, 80, 8 do
		for longitude = -180, 170, 10 do
			local at = planet:GetWeatherAt(planet:PointAt(latitude, longitude, 100))
			assert(at.Cloud >= 0 and at.Cloud <= 1)
			rain += at.LiquidMillimetresPerHour
			snow += at.SnowMillimetresPerHour
			dry += if at.LiquidMillimetresPerHour + at.SnowMillimetresPerHour == 0 then 1 else 0
		end
	end
	return rain, snow, dry
end
local rain, snow, dry = falls()
assert(rain > 1 and snow > 0.1 and dry > 100, `{rain} rain, {snow} snow, {dry} dry`)
assert(clouds.RainEnabled == true and clouds.RainStrength == 1, 'on by itself')
clouds.RainStrength = 0.5
assert(math.abs(falls() / rain - 0.5) < 1e-3, 'half as much')
clouds.RainEnabled = false
assert(falls() == 0, 'none')
clouds:Destroy()
local crate = (workspace :: any).Crate
assert(near(crate:GetGravityUp(), -Vector3.xAxis, 1e-5), 'the controller has it')
assert(near(crate:GetGravity(), Vector3.new(30, 0, 0), 1e-3))
)"
								 : R"(
{
	const check = (good, what) => { if (!good) throw new Error(what); };
	const near = (a, b, by) => Math.hypot(a.X - b[0], a.Y - b[1], a.Z - b[2]) < by;
	const planet = workspace.Terrain.FindFirstChild("Ball");
	const pole = planet.PointAt(90, 0);
	const side = planet.PointAt(0, 90, 100);
	const front = planet.PointAt(0, 0, 100);
	check(near(workspace.GetUpAt(side), [1, 0, 0], 1e-4), 'longitude 90 is +X');
	check(near(workspace.GetUpAt(front), [0, 0, 1], 1e-4), 'longitude 0 is +Z');
	check(near(workspace.GetUpAt(pole), [0, 1, 0], 1e-4), 'north is +Y');
	check(near(workspace.GetGravityAt(pole), [0, -5, 0], 1e-2), 'pull');
	check(Math.abs(planet.GetAltitudeAt(side) - 100) < 1e-2, 'side');
	check(Math.abs(planet.GetAltitudeAt(pole)) < 1e-2, 'pole');
	const warm = planet.GetClimateAt(front), cold = planet.GetClimateAt(pole);
	check(warm.Temperature > cold.Temperature + 20, 'poles are cold');
	check(warm.Moisture >= 0 && warm.Moisture <= 1 && warm.Rock >= 0 && warm.Rock <= 1, 'shares');
	let total = 0;
	for (const share of Object.values(planet.GetBiomeAt(side))) total += share;
	check(Math.abs(total - 1) < 1e-3, 'all of a place is some biome');
	check(planet.GetBiomeAt(pole).Ice > 0.5, 'ice');
	check(planet.GetWeatherAt(side).SnowMillimetresPerHour === 0, 'no clouds, no weather');
	const crate = workspace.FindFirstChild("Crate");
	check(near(crate.GetGravityUp(), [-1, 0, 0], 1e-5), 'the controller has it');
	check(near(crate.GetGravity(), [30, 0, 0], 1e-3), 'its pull');
}
)";
		run(round);
		// Positions are relative to the origin and the planet's are not, so all of it holds
		// wherever the origin is.
		REQUIRE(world::ShiftWorldOrigin(store, {3, -4, 1}));
		run(round);

		run(luau ? R"(
local planet = (workspace.Terrain :: any).Ball
planet.Map = "worlds/nowhere.planet"
assert(planet:GetClimateAt(planet:PointAt(10, 20)) == nil, 'no map, no climate')
assert(planet:GetBiomeAt(planet:PointAt(10, 20)) == nil, 'and no biome')
assert(planet:GetWeatherAt(planet:PointAt(10, 20)) == nil, 'and no weather')
)"
				 : R"(
workspace.Terrain.FindFirstChild("Ball").Map = "worlds/nowhere.planet";
if (workspace.Terrain.FindFirstChild("Ball").GetClimateAt(Vector3.zero) != null) throw new Error('no map, no climate');
if (workspace.Terrain.FindFirstChild("Ball").GetBiomeAt(Vector3.zero) != null) throw new Error('and no biome');
)");
	}
}
