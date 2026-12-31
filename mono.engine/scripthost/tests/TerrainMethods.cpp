// `Terrain`'s methods through a real VM of each language.

#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.scripthost.terrain")
TEST_TIER("fast")

using namespace engine;
using script::Language;

TEST_CASE("ground is built, dug, painted and found alike from both languages", "[script][terrain]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("terrain-methods");
		scene::InstallServices(store);
		const auto runtime = script::MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local ground = workspace.Terrain
assert(not ground:FillBall(Vector3.new(0, 0, 0), 8), 'the grid takes no edit')
ground.Smooth = true
assert(ground:FindGround(Vector3.new(0, 50, 0), Vector3.new(0, -100, 0)) == nil)
assert(ground:FillBlock(Vector3.new(0, 0, 0), Vector3.new(40, 8, 40), 3))
local top = ground:FindGround(Vector3.new(0, 50, 0), Vector3.new(0, -100, 0))
assert(math.abs(top.Y - 4) < 0.1)
assert(ground:GetDistance(Vector3.new(0, 1, 0)) < 0)
assert(ground:DigBall(Vector3.new(0, 4, 0), 3))
assert(math.abs(ground:FindGround(Vector3.new(0, 50, 0), Vector3.new(0, -100, 0)).Y - 1) < 0.3)
assert(ground:PaintBall(Vector3.new(12, 4, 0), 4, 5))
assert(ground:SmoothBall(Vector3.new(12, 4, 0), 4, 0.5))
assert(ground:FlattenBall(Vector3.new(12, 4, 0), 4))
local heights = buffer.create(3 * 2 * 4)
for index, metres in {2, 6, 2, 2, 6, 2} do buffer.writef32(heights, (index - 1) * 4, metres) end
assert(ground:FillHeights(Vector3.new(60, 0, 0), 10, 3, heights, 7))
local function top(x) return ground:FindGround(Vector3.new(x, 50, 5), Vector3.new(0, -100, 0)) end
assert(math.abs(top(70).Y - 6) < 0.1 and math.abs(top(65).Y - 4) < 0.1)
assert(top(85) == nil, 'past the last column')
assert(not ground:FillHeights(Vector3.new(60, 0, 0), 4000, 3, heights), 'too wide')
assert(not pcall(function() ground:FillHeights(Vector3.zero, 10, 4, heights) end), 'half a row')
assert(not pcall(function() ground:FillHeights(Vector3.zero, 10, 6, heights) end), 'one row')
buffer.writef32(heights, 0, 0 / 0)
assert(not pcall(function() ground:FillHeights(Vector3.zero, 10, 3, heights) end), 'no number')
assert(not ground:FillBall(Vector3.zero, 4000), 'too large')
assert(not pcall(function() ground:FillBall(Vector3.zero, -1) end))
assert(not pcall(function() ground:FillBall(Vector3.zero, 4, 99) end))
assert(not pcall(function() workspace:DigBall(Vector3.zero, 4) end))
assert(ground:FillWaterBlock(Vector3.new(0, 24, 0), Vector3.new(16, 8, 16), 1))
assert(ground:FillWaterBall(Vector3.new(-30, 24, 0), 6))
assert(ground:DrainBall(Vector3.new(-30, 24, 0), 8), 'the ball is gone')
assert(ground:DrainBlock(Vector3.new(4, 24, 0), Vector3.new(8, 12, 20)), 'and half the block')
assert(math.abs(ground:FindGround(Vector3.new(0, 50, 0), Vector3.new(0, -100, 0)).Y - 1) < 0.3, 'no ground')
assert(not pcall(function() ground:FillWaterBall(Vector3.zero, -1) end))
)"
														: R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const raises = (body) => { try { body(); } catch (_) { return true; } return false; };
const down = Vector3.new(0, -100, 0);
const ground = workspace.Terrain;
check(!ground.FillBall(Vector3.new(0, 0, 0), 8), 'the grid takes no edit');
ground.Smooth = true;
check(ground.FindGround(Vector3.new(0, 50, 0), down) == null, 'empty');
check(ground.FillBlock(Vector3.new(0, 0, 0), Vector3.new(40, 8, 40), 3), 'block');
check(Math.abs(ground.FindGround(Vector3.new(0, 50, 0), down).Y - 4) < 0.1, 'top');
check(ground.GetDistance(Vector3.new(0, 1, 0)) < 0, 'inside');
check(ground.DigBall(Vector3.new(0, 4, 0), 3), 'dig');
check(Math.abs(ground.FindGround(Vector3.new(0, 50, 0), down).Y - 1) < 0.3, 'hole');
check(ground.PaintBall(Vector3.new(12, 4, 0), 4, 5), 'paint');
check(ground.SmoothBall(Vector3.new(12, 4, 0), 4, 0.5), 'smooth');
check(ground.FlattenBall(Vector3.new(12, 4, 0), 4), 'flatten');
const heights = new Float32Array([2, 6, 2, 2, 6, 2]);
check(ground.FillHeights(Vector3.new(60, 0, 0), 10, 3, heights.buffer, 7), 'heights');
const top = (x) => ground.FindGround(Vector3.new(x, 50, 5), down);
check(Math.abs(top(70).Y - 6) < 0.1 && Math.abs(top(65).Y - 4) < 0.1, 'top of heights');
check(top(85) == null, 'past the last column');
check(!ground.FillHeights(Vector3.new(60, 0, 0), 4000, 3, heights.buffer), 'too wide');
check(raises(() => ground.FillHeights(Vector3.zero, 10, 4, heights.buffer)), 'half a row');
check(raises(() => ground.FillHeights(Vector3.zero, 10, 6, heights.buffer)), 'one row');
heights[0] = NaN;
check(raises(() => ground.FillHeights(Vector3.zero, 10, 3, heights.buffer)), 'no number');
check(!ground.FillBall(Vector3.zero, 4000), 'too large');
check(raises(() => ground.FillBall(Vector3.zero, -1)), 'radius');
check(raises(() => ground.FillBall(Vector3.zero, 4, 99)), 'layer');
check(raises(() => workspace.DigBall(Vector3.zero, 4)), 'class');
check(ground.FillWaterBlock(Vector3.new(0, 24, 0), Vector3.new(16, 8, 16), 1), 'water block');
check(ground.FillWaterBall(Vector3.new(-30, 24, 0), 6), 'water ball');
check(ground.DrainBall(Vector3.new(-30, 24, 0), 8), 'drain ball');
check(ground.DrainBlock(Vector3.new(4, 24, 0), Vector3.new(8, 12, 20)), 'drain block');
check(Math.abs(ground.FindGround(Vector3.new(0, 50, 0), down).Y - 1) < 0.3, 'water is no ground');
check(raises(() => ground.FillWaterBall(Vector3.zero, -1)), 'water radius');
)";
		const bool ran = runtime->Run(source, "terrain");
		INFO(runtime->LastError());
		REQUIRE(ran);

		const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(store);
		CHECK(ground.Field().MaterialAt(-12, 3, 0) == 3);
		CHECK(ground.Field().MaterialAt(12, 3, 0) == 5);
		CHECK(ground.Field().MaterialAt(70, 5, 4) == 7);

		const scene::TerrainSnapshot water = scene::PaintedWaterOf(store);
		scene::PaintedWaterSpan span;
		REQUIRE(scene::PaintedWaterAt(water, {-4.0, 50.0, 0.0}, span));
		CHECK(std::abs(span.Top - 28.0) < 0.2);
		CHECK(std::abs(span.Bottom - 20.0) < 0.2);
		CHECK_FALSE(scene::PaintedWaterAt(water, {4.0, 50.0, 0.0}, span));
		CHECK_FALSE(scene::PaintedWaterAt(water, {-30.0, 50.0, 0.0}, span));

		store.SetAdoptOnly(true);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "workspace.Terrain:Clear()" : "workspace.Terrain.Clear();",
			"terrain-replica"
		));
		CHECK_FALSE(ground.Volume->Empty());
		store.SetAdoptOnly(false);
		REQUIRE(runtime->Run(
			language == Language::Luau
				? "assert(workspace.Terrain:Clear() == true) assert(workspace.Terrain:Clear() == false)"
				: "if (workspace.Terrain.Clear() !== true || workspace.Terrain.Clear() !== false) throw new "
				  "Error('Clear');",
			"terrain-clear"
		));
		CHECK(scene::TerrainSnapshotOf(store).Volume->Empty());
		CHECK(scene::PaintedWaterOf(store).Volume->Empty());
	}
}

TEST_CASE("roads are laid and the ground is read in one call from both languages", "[script][terrain]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("terrain-roads");
		scene::InstallServices(store);
		const auto runtime = script::MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local ground = workspace.Terrain
ground.Generator = 'Hills'
ground.VerticalExtent = 40
ground.Enabled = true
ground.Smooth = true
local road = Instance.new('TerrainRoad')
road.Width = 4
road.Layer = 3
road:SetPoints({Vector3.new(-80, 9, 0), Vector3.new(0, 0, 20), Vector3.new(90, 0, 0)})
assert(road.Points == '-80,0;0,20;90,0')
assert(#road:GetPoints() == 3 and road:GetPoints()[2] == Vector3.new(0, 0, 20))
assert(#road:GetPath() == 0, 'it is no part of the ground yet')
local before = ground:ReadHeights(Vector3.new(-10, 0, 10), 2, 11, 9)
assert(buffer.len(before) == 11 * 9 * 4)
road.Parent = ground
local path = road:GetPath()
assert(#path > 40)
for _, place in path do
    local height = buffer.readf32(ground:ReadHeights(place, 1, 1, 1), 0)
    assert(math.abs(height - place.Y) < 0.2)
end
assert(#road:GetBridges() == 0)
local pad = Instance.new('TerrainPad')
pad.Position = Vector3.new(200, 12.5, 200)
pad.FollowsGround = false
pad.Size = Vector2.new(20, 12)
pad.Layer = 99
assert(pad.Layer == 15)
pad.Parent = ground
local level = ground:ReadHeights(Vector3.new(194, 0, 197), 3, 5, 3)
for index = 0, 14 do assert(math.abs(buffer.readf32(level, index * 4) - 12.5) < 0.01) end
assert(buffer.readf32(ground:ReadWater(Vector3.zero, 1, 2, 2), 12) == 6, 'no water is near')
assert(not pcall(function() ground:ReadHeights(Vector3.zero, 1, 4096, 4096) end), 'too many')
assert(not pcall(function() ground:ReadHeights(Vector3.zero, 0, 4, 4) end), 'no spacing')
assert(not pcall(function() ground:ReadHeights(Vector3.zero, 1, 2.5, 4) end), 'half a column')
assert(not pcall(function() ground:ReadHeights(Vector3.new(0 / 0, 0, 0), 1, 4, 4) end), 'nowhere')
assert(not pcall(function() road:SetPoints({Vector3.new(0 / 0, 0, 0)}) end), 'no number')
assert(not pcall(function() pad:SetPoints({}) end), 'a pad has none')
local strand = Instance.new('ClothStrand')
strand:SetPoints({Vector3.zero, Vector3.new(0, 2, 0)})
assert(#strand:GetPoints() == 2 and strand:GetPoints()[2] == Vector3.new(0, 2, 0), 'a strand has its own')
assert(not pcall(function() road:ReadHeights(Vector3.zero, 1, 4, 4) end), 'a road has no ground')
)"
														: R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const raises = (body) => { try { body(); } catch (_) { return true; } return false; };
const ground = workspace.Terrain;
ground.Generator = 'Hills';
ground.VerticalExtent = 40;
ground.Enabled = true;
ground.Smooth = true;
const road = Instance.new('TerrainRoad');
road.Width = 4;
road.SetPoints([Vector3.new(-80, 9, 0), Vector3.new(0, 0, 20), Vector3.new(90, 0, 0)]);
check(road.Points === '-80,0;0,20;90,0', 'text');
check(road.GetPoints().length === 3, 'points');
check(road.GetPath().length === 0, 'no part of the ground yet');
road.Parent = ground;
const path = road.GetPath();
check(path.length > 40, 'path');
for (const place of path) {
	const height = new Float32Array(ground.ReadHeights(place, 1, 1, 1))[0];
	check(Math.abs(height - place.Y) < 0.2, 'height');
}
check(road.GetBridges().length === 0, 'bridges');
check(new Float32Array(ground.ReadWater(Vector3.zero, 1, 2, 2))[3] === 6, 'water');
check(raises(() => ground.ReadHeights(Vector3.zero, 1, 4096, 4096)), 'too many');
check(raises(() => road.SetPoints([Vector3.new(NaN, 0, 0)])), 'no number');
const strand = Instance.new('ClothStrand');
strand.SetPoints([Vector3.zero, Vector3.new(0, 2, 0)]);
check(strand.GetPoints().length === 2 && strand.GetPoints()[1].Y === 2, 'a strand has its own');
)";
		const bool ran = runtime->Run(source, "roads");
		INFO(runtime->LastError());
		REQUIRE(ran);
	}
}

TEST_CASE("a planet is found, dug and built on from both languages", "[script][terrain]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("terrain-planet-methods");
		scene::InstallServices(store);
		const auto runtime = script::MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local ground = workspace.Terrain
ground.Smooth = true
local planet = Instance.new('TerrainPlanet')
planet.Position = Vector3.new(0, -2000, 0)
planet.Radius = 2000
planet.Relief = 20
planet.Parent = ground
for _, way in {Vector3.yAxis, -Vector3.yAxis, Vector3.xAxis, Vector3.new(1, 1, -1).Unit} do
    local sky = planet.Position + way * 2100
    local place = ground:FindGround(sky, way * -300)
    assert(place, 'there is ground on every side')
    assert(math.abs((place - planet.Position).Magnitude - 2000) < 21)
    assert(math.abs(ground:GetDistance(place + way * 5) - 5) < 1)
    assert(ground:DigBall(place, 6))
    local deep = ground:FindGround(sky, way * -300)
    assert(math.abs((place - deep).Magnitude - 6) < 0.5)
    assert(ground:FillBall(place, 9, 4))
    local tall = ground:FindGround(sky, way * -300)
    assert(math.abs((place - tall).Magnitude - 9) < 0.5)
end
local heights = ground:ReadHeights(Vector3.zero, 1, 4, 4)
assert(buffer.len(heights) == 64 and buffer.readf32(heights, 20) == 0, 'a grid says nothing here')
assert(buffer.readf32(ground:ReadWater(Vector3.zero, 1, 1, 1), 0) == 6)
)"
														: R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const ground = workspace.Terrain;
ground.Smooth = true;
const planet = Instance.new('TerrainPlanet');
planet.Position = Vector3.new(0, -2000, 0);
planet.Radius = 2000;
planet.Relief = 20;
planet.Parent = ground;
const place = ground.FindGround(Vector3.new(0, -4100, 0), Vector3.new(0, 300, 0));
check(place && Math.abs(place.Y + 4000) < 21, 'under it as well');
check(ground.DigBall(place, 6), 'dug');
const deep = ground.FindGround(Vector3.new(0, -4100, 0), Vector3.new(0, 300, 0));
check(Math.abs(deep.Y - place.Y - 6) < 0.5, 'deeper is up there');
check(new Float32Array(ground.ReadHeights(Vector3.zero, 1, 2, 2))[1] === 0, 'a grid says nothing here');
)";
		const bool ran = runtime->Run(source, "planet");
		INFO(runtime->LastError());
		REQUIRE(ran);

		// In a world that runs a large hole comes some ticks later, and at once for a script that looks.
		scene::StepLateTerrainEdits(store);
		const bool dug = runtime->Run(
			language == Language::Luau
				? "assert(workspace.Terrain:DigBall(Vector3.new(0, -4000, 0), 40))"
				: "if (!workspace.Terrain.DigBall(Vector3.new(0, -4000, 0), 40)) throw new Error('not dug');",
			"dig"
		);
		INFO(runtime->LastError());
		REQUIRE(dug);
		CHECK(store.CountMatching<scene::TerrainLateEdits>() == 1);
		const bool found = runtime->Run(
			language == Language::Luau ? "local at = workspace.Terrain:FindGround(Vector3.new(0, -4100, 0), "
										 "Vector3.new(0, 300, 0))\n"
										 "assert(math.abs(at.Y + 3960) < 1, at.Y)"
									   : "const at = workspace.Terrain.FindGround(Vector3.new(0, -4100, 0), "
										 "Vector3.new(0, 300, 0));\n"
										 "if (Math.abs(at.Y + 3960) >= 1) throw new Error(at.Y);",
			"look"
		);
		INFO(runtime->LastError());
		CHECK(found);
		CHECK(store.CountMatching<scene::TerrainLateEdits>() == 0);
	}
}

TEST_CASE("edited ground is read, wiped, put back and told of from both languages", "[script][terrain]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("terrain-regions");
		scene::InstallServices(store);
		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfServer();
		const auto runtime = script::MakeRuntime(store, language, limits);

		// A step a beat, as an edit is told of in the beat after it.
		const bool ran = runtime->Run(
			language == Language::Luau ? R"(
local ground = workspace.Terrain
ground.Smooth = true
local planet = Instance.new('TerrainPlanet')
planet.Position = Vector3.new(0, -2000, 0)
planet.Radius = 2000
planet.Parent = ground
assert(#ground:GetEditedRegions() == 0)

local told, saved = {}, {}
ground.RegionChanged:Connect(function(key) told[key] = (told[key] or 0) + 1 end)
local function count(list)
	local all = 0
	for _ in list do all += 1 end
	return all
end
local function refused(why, body)
	local good, reason = pcall(body)
	assert(not good and string.find(reason, why, 1, true), reason)
end

local steps = {}
steps[1] = function()
	local place = ground:FindGround(Vector3.new(8, 900, 8), Vector3.new(0, -1800, 0))
	assert(ground:DigBall(place, 5))
	assert(ground:DigBall(place, 6))
	assert(ground:FillWaterBall(place, 4))
end
steps[2] = function()
	-- Both digs at once, and each region once.
	local wet = 0
	for _, key in ground:GetEditedRegions() do
		assert(told[key] == 1, key)
		saved[key] = ground:ReadRegion(key)
		assert(buffer.len(saved[key]) > 8)
		if string.find(key, ',water', 1, true) then wet += 1 end
	end
	assert(count(saved) == count(told) and wet >= 1 and wet < count(saved), `{count(saved)} saved, {count(told)} told, {wet} of water`)
	assert(ground:ReadRegion('900,900,900') == nil)
	table.clear(told)
	assert(ground:Clear() and #ground:GetEditedRegions() == 0)
	for key in saved do assert(ground:ReadRegion(key) == nil) end
end
steps[3] = function()
	assert(count(told) == count(saved), 'Clear is told of')
	table.clear(told)
	for key, bytes in saved do ground:WriteRegion(key, bytes) end
	local key, bytes = next(saved)
	refused('no key', function() ground:WriteRegion('1,2', bytes) end)
	refused('no key', function() ground:WriteRegion('01,2,3', bytes) end)
	refused('another region', function() ground:WriteRegion('70,70,70', bytes) end)
	refused('WriteRegion', function() ground:WriteRegion(key, buffer.create(64)) end)
	local torn = buffer.create(buffer.len(bytes) - 3)
	buffer.copy(torn, 0, bytes, 0, buffer.len(torn))
	refused('WriteRegion', function() ground:WriteRegion(key, torn) end)
	assert(buffer.tostring(ground:ReadRegion(key)) == buffer.tostring(bytes), 'still there')
end
steps[4] = function()
	assert(count(told) == 0, 'WriteRegion is not told of')
	for key in saved do ground:WriteRegion(key, buffer.create(0)) end
	assert(#ground:GetEditedRegions() == 0)
end
local step = 0
game:GetService('RunService').Heartbeat:Connect(function()
	step += 1
	steps[step]()
	workspace:SetAttribute('Step', step)
end)
)"
									   : R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const ground = workspace.Terrain;
ground.Smooth = true;
const planet = Instance.new('TerrainPlanet');
planet.Position = Vector3.new(0, -2000, 0);
planet.Radius = 2000;
planet.Parent = ground;
check(ground.GetEditedRegions().length === 0, 'none yet');

let told = {};
const saved = {};
ground.RegionChanged.Connect((key) => { told[key] = (told[key] || 0) + 1; });
const count = (list) => Object.keys(list).length;
const refused = (why, body) => {
	try { body(); } catch (error) {
		check(String(error).includes(why), String(error));
		return;
	}
	throw new Error('taken: ' + why);
};
const steps = [
	() => {
		const place = ground.FindGround(Vector3.new(8, 900, 8), Vector3.new(0, -1800, 0));
		check(ground.DigBall(place, 5), 'dug');
		check(ground.DigBall(place, 6), 'dug again');
		check(ground.FillWaterBall(place, 4), 'poured');
	},
	() => {
		let wet = 0;
		for (const key of ground.GetEditedRegions()) {
			check(told[key] === 1, key);
			saved[key] = ground.ReadRegion(key);
			check(saved[key].byteLength > 8, 'bytes');
			if (key.endsWith(',water')) wet++;
		}
		check(count(saved) === count(told) && wet >= 1 && wet < count(saved), `${count(saved)} saved, ${count(told)} told, ${wet} of water`);
		check(ground.ReadRegion('900,900,900') === null, 'nothing there');
		told = {};
		check(ground.Clear() && ground.GetEditedRegions().length === 0, 'cleared');
	},
	() => {
		check(count(told) === count(saved), 'Clear is told of');
		told = {};
		for (const key in saved) ground.WriteRegion(key, saved[key]);
		const key = Object.keys(saved)[0];
		const bytes = saved[key];
		refused('no key', () => ground.WriteRegion('1,2', bytes));
		refused('no key', () => ground.WriteRegion('01,2,3', bytes));
		refused('another region', () => ground.WriteRegion('70,70,70', bytes));
		refused('WriteRegion', () => ground.WriteRegion(key, new ArrayBuffer(64)));
		refused('WriteRegion', () => ground.WriteRegion(key, bytes.slice(0, bytes.byteLength - 3)));
		check(ground.ReadRegion(key).byteLength === bytes.byteLength, 'still there');
	},
	() => {
		check(count(told) === 0, 'WriteRegion is not told of');
		for (const key in saved) ground.WriteRegion(key, new ArrayBuffer(0));
		check(ground.GetEditedRegions().length === 0, 'taken away');
	},
];
let step = 0;
game.GetService('RunService').Heartbeat.Connect(() => {
	steps[step]();
	workspace.SetAttribute('Step', ++step);
});
)",
			"regions"
		);
		INFO(runtime->LastError());
		REQUIRE(ran);

		std::shared_ptr<const scene::TerrainVolume> dug;
		for (int step = 1; step <= 4; ++step) {
			const bool beat = runtime->Heartbeat(0.016f);
			INFO("step " << step << " " << runtime->LastError());
			REQUIRE(beat);
			ecs::AttributeValue done;
			REQUIRE(ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name("Step"), done));
			REQUIRE(done.Double == double(step));
			const auto now = scene::TerrainSnapshotOf(store).Volume;
			if (step == 1) dug = now;
			CHECK(now->Empty() == (step == 2 || step == 4));
			if (step != 3) continue;
			REQUIRE(now->Bricks().size() == dug->Bricks().size());
			for (const scene::TerrainPlacedBrick &brick : dug->Bricks()) {
				const scene::TerrainBrick *const there = now->Find(brick.Key);
				REQUIRE(there != nullptr);
				CHECK(*there == *brick.Brick);
			}
		}

		// A replica knows only some of it, so neither answers there.
		store.SetAdoptOnly(true);
		for (const char *const call : {"GetEditedRegions()", "ReadRegion('0,0,0')"})
			CHECK_FALSE(runtime->Run(
				std::string("workspace.Terrain") + (language == Language::Luau ? ":" : ".") + call,
				"regions-replica"
			));
	}
}

TEST_CASE("a script learns nothing of ground whose map is not there yet", "[script][terrain]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("terrain-planet-waits");
		scene::InstallServices(store);
		const auto runtime = script::MakeRuntime(store, language);
		const bool luau = language == Language::Luau;
		const auto run = [&](const char *source) {
			const bool ran = runtime->Run(source, "waits");
			INFO(runtime->LastError());
			REQUIRE(ran);
		};
		run(luau ? R"(
local ground = workspace.Terrain
ground.Smooth = true
local planet = Instance.new('TerrainPlanet')
planet.Position = Vector3.new(0, -2000, 0)
planet.Radius = 2000
planet.Map = 'planets/late.planet'
planet.Parent = ground
assert(ground:FindGround(Vector3.new(0, 90, 0), Vector3.new(0, -300, 0)) == nil)
assert(ground:GetDistance(Vector3.new(0, 90, 0)) == nil)
assert(not ground:DigBall(Vector3.zero, 6))
)"
				 : R"(
const ground = workspace.Terrain;
ground.Smooth = true;
const planet = Instance.new('TerrainPlanet');
planet.Position = Vector3.new(0, -2000, 0);
planet.Radius = 2000;
planet.Map = 'planets/late.planet';
planet.Parent = ground;
if (ground.FindGround(Vector3.new(0, 90, 0), Vector3.new(0, -300, 0)) != null) throw new Error('found');
if (ground.GetDistance(Vector3.new(0, 90, 0)) != null) throw new Error('measured');
if (ground.DigBall(Vector3.zero, 6)) throw new Error('dug');
)");
		scene::RefusePlanetMap(store, core::Name("planets/late.planet"));
		run(luau ? R"(
local ground = workspace.Terrain
local place = ground:FindGround(Vector3.new(0, 900, 0), Vector3.new(0, -2000, 0))
assert(ground:GetDistance(Vector3.new(0, 900, 0)) > 0)
assert(ground:DigBall(place, 6))
)"
				 : R"(
const place = ground.FindGround(Vector3.new(0, 900, 0), Vector3.new(0, -2000, 0));
if (!(ground.GetDistance(Vector3.new(0, 900, 0)) > 0)) throw new Error('no distance');
if (!ground.DigBall(place, 6)) throw new Error('not dug');
)");
	}
}
