// `WorldStreamingService` from a script, with the same program in both
// languages: what cells there are, asking for a region, and hearing cells come
// and go.

#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <optional>
#include <string>

TEST_SUITE_ID("engine.scripthost.worldstreaming")
TEST_DEPENDS("engine.scene.worldstreaming")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::script::Language;
namespace scene = engine::scene;
namespace world = engine::world;

namespace {
	void MustRun(engine::script::Runtime &runtime, const char *source) {
		INFO(source);
		const bool ok = runtime.Run(source);
		INFO(runtime.LastError());
		REQUIRE(ok);
	}

	// Three parts in a row, in cells of ten metres.
	void BuildRow(Store &store) {
		scene::RegisterSceneClasses();
		const Entity workspace = scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		scene::StreamingSettings settings;
		settings.CellSize = {10.0f, 10.0f, 10.0f};
		settings.Enabled = true;
		store.Set(service, settings);
		for (int index = 0; index < 3; index++) {
			const Entity part = store.CreateInstance(scene::PartClass(), "Block");
			REQUIRE(store.SetParent(part, workspace));
			store.GetMutable<scene::Transform>(part)->Frame.Position = {index * 10.0f + 5.0f, 5.0f, 5.0f};
			store.GetMutable<scene::Bounds>(part)->HalfExtent = {1.0f, 1.0f, 1.0f};
		}
		REQUIRE(scene::DeclareCells(store).Declared == 3);
	}

	size_t LeaseCount(const Store &store) {
		const auto *leases = store.Resource<scene::StreamingLeases>();
		return leases == nullptr ? 0 : leases->Leases.size();
	}

	std::string Heard(const Store &store) {
		engine::ecs::AttributeValue value;
		return engine::ecs::GetAttribute(store, scene::WorkspaceOf(store), Name("Heard"), value)
				   ? value.String
				   : std::string();
	}
}

TEST_CASE("a script finds cells and keeps a region loaded", "[scripting][streaming]") {
	const bool luau = GENERATE(true, false);
	Store store("Town");
	BuildRow(store);
	const Entity ada = scene::AddPlayer(store, "Ada");
	REQUIRE(ada != engine::ecs::NULL_ENTITY);
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfServer();
	const auto runtime =
		engine::script::MakeRuntime(store, luau ? Language::Luau : Language::JavaScript, limits);
	REQUIRE(runtime != nullptr);

	MustRun(
		*runtime,
		luau ? R"(
local streaming = game:GetService('WorldStreamingService')
local ada = game:GetService('Players'):GetPlayers()[1]
assert(streaming:GetCellName(Vector3.new(5, 5, 5)) == 'Town/cell/0/0/0')
assert(streaming:GetCellName(Vector3.new(-5, 5, 5)) == 'Town/cell/-1/0/0', 'a cell with nothing in it has a name')
assert(streaming:GetCellName(Vector3.new(1e30, 0, 0)) == nil, 'nowhere has none')
local near = streaming:GetCellsInRegion(Vector3.new(10, 5, 5), Vector3.new(4, 4, 4))
assert(#near == 2 and near[1] == 'Town/cell/0/0/0' and near[2] == 'Town/cell/1/0/0')
local info = streaming:GetCellInfo(near[1])
assert(info.State == 'active' and info.Policy == 'streamed' and info.Wanted == false, info.State)
assert(streaming:GetCellInfo('Town/cell/9/9/9') == nil and streaming:GetCellInfo('Other/cell/0/0/0') == nil)
local all = streaming:GetStreamingStatistics()
assert(all.Enabled and all.Declared == 3 and all.Active == 3 and all.Failed == 0)

local lease = streaming:RequestRegion(Vector3.new(25, 5, 5), Vector3.new(4, 4, 4), 30,
	{Purpose = 'cutscene', Player = ada, Priority = 'gameplay'})
assert(type(lease) == 'number')
local mine = streaming:RequestRegion(Vector3.new(0, 0, 0), Vector3.new(1, 1, 1), 1)
assert(mine ~= lease and streaming:ReleaseRegion(mine) and not streaming:ReleaseRegion(mine))
for _, bad in {
	function() streaming:GetCellName(Vector3.new(0 / 0, 0, 0)) end,
	function() streaming:GetCellsInRegion(Vector3.zero, Vector3.new(1e9, 1, 1)) end,
	function() streaming:RequestRegion(Vector3.zero, Vector3.new(-1, 1, 1), 5) end,
	function() streaming:RequestRegion(Vector3.zero, Vector3.new(1, 1, 1), 0) end,
	function() streaming:RequestRegion(Vector3.zero, Vector3.new(1, 1, 1), 1 / 0) end,
	function() streaming:RequestRegion(Vector3.zero, Vector3.new(1, 1, 1), 5, {Player = workspace}) end,
	function() streaming:RequestRegion(Vector3.zero, Vector3.new(1, 1, 1), 5, {Priority = 'join critical'}) end,
	function() streaming:RequestRegion(Vector3.zero, Vector3.new(1, 1, 1), 5, {Forever = true}) end,
} do
	assert(not pcall(bad), 'refused')
end
local held = 0
while streaming:RequestRegion(Vector3.zero, Vector3.new(1, 1, 1), 5) do held += 1 end
assert(held == 32, 'one owner holds so many')
)"
			 : R"(
const streaming = game.GetService('WorldStreamingService');
const ada = game.GetService('Players').GetPlayers()[0];
const check = (ok, why) => { if (!ok) throw new Error(why); };
check(streaming.GetCellName(Vector3.new(5, 5, 5)) === 'Town/cell/0/0/0', 'name');
check(streaming.GetCellName(Vector3.new(-5, 5, 5)) === 'Town/cell/-1/0/0', 'an empty cell has a name');
check(streaming.GetCellName(Vector3.new(1e30, 0, 0)) == null, 'nowhere has none');
const near = streaming.GetCellsInRegion(Vector3.new(10, 5, 5), Vector3.new(4, 4, 4));
check(near.length === 2 && near[0] === 'Town/cell/0/0/0' && near[1] === 'Town/cell/1/0/0', 'region');
const info = streaming.GetCellInfo(near[0]);
check(info.State === 'active' && info.Policy === 'streamed' && info.Wanted === false, info.State);
check(streaming.GetCellInfo('Town/cell/9/9/9') == null && streaming.GetCellInfo('Other/cell/0/0/0') == null, 'absent');
const all = streaming.GetStreamingStatistics();
check(all.Enabled && all.Declared === 3 && all.Active === 3 && all.Failed === 0, 'statistics');

const lease = streaming.RequestRegion(Vector3.new(25, 5, 5), Vector3.new(4, 4, 4), 30,
	{Purpose: 'cutscene', Player: ada, Priority: 'gameplay'});
check(typeof lease === 'number', 'lease');
const one = Vector3.new(1, 1, 1);
const zero = Vector3.new(0, 0, 0);
const mine = streaming.RequestRegion(zero, one, 1);
check(mine !== lease && streaming.ReleaseRegion(mine) && !streaming.ReleaseRegion(mine), 'release');
for (const bad of [
	() => streaming.GetCellName(Vector3.new(NaN, 0, 0)),
	() => streaming.GetCellsInRegion(zero, Vector3.new(1e9, 1, 1)),
	() => streaming.RequestRegion(zero, Vector3.new(-1, 1, 1), 5),
	() => streaming.RequestRegion(zero, one, 0),
	() => streaming.RequestRegion(zero, one, Infinity),
	() => streaming.RequestRegion(zero, one, 5, {Player: workspace}),
	() => streaming.RequestRegion(zero, one, 5, {Priority: 'join critical'}),
	() => streaming.RequestRegion(zero, one, 5, {Forever: true}),
]) {
	let refused = false;
	try { bad(); } catch (e) { refused = true; }
	check(refused, 'refused');
}
let held = 0;
while (streaming.RequestRegion(zero, one, 5) != null) held++;
check(held === 32, 'one owner holds so many');
)"
	);
	const auto &lease = store.Resource<scene::StreamingLeases>()->Leases.front();
	CHECK(lease.Owner == ada);
	CHECK(lease.Purpose == Name("cutscene"));
	CHECK(lease.Class == world::CellPriority::Gameplay);
	CHECK(world::Includes(lease.Needs, world::CellNeed::Replication));
	CHECK(LeaseCount(store) == 33);
}

TEST_CASE("a client's script asks for itself only", "[scripting][streaming]") {
	const bool luau = GENERATE(true, false);
	Store store("Town");
	BuildRow(store);
	store.SetAdoptOnly(true);
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfClient();
	const auto runtime =
		engine::script::MakeRuntime(store, luau ? Language::Luau : Language::JavaScript, limits);
	REQUIRE(runtime != nullptr);
	MustRun(
		*runtime,
		luau ? R"(
local streaming = game:GetService('WorldStreamingService')
local one = Vector3.new(1, 1, 1)
assert(streaming:GetCellInfo('Town/cell/0/0/0').State == 'absent')
assert(not pcall(function() streaming:RequestRegion(one, one, 5, {Priority = 'gameplay'}) end))
assert(not pcall(function() streaming:RequestRegion(one, one, 5, {Player = workspace}) end))
assert(streaming:RequestRegion(one, one, 5, {Purpose = 'map'}))
)"
			 : R"(
const streaming = game.GetService('WorldStreamingService');
const one = Vector3.new(1, 1, 1);
if (streaming.GetCellInfo('Town/cell/0/0/0').State !== 'absent') throw new Error('absent');
for (const option of [{Priority: 'gameplay'}, {Player: workspace}]) {
	let refused = false;
	try { streaming.RequestRegion(one, one, 5, option); } catch (e) { refused = true; }
	if (!refused) throw new Error('refused');
}
if (streaming.RequestRegion(one, one, 5, {Purpose: 'map'}) == null) throw new Error('lease');
)"
	);
	REQUIRE(LeaseCount(store) == 1);
	CHECK(store.Resource<scene::StreamingLeases>()->Leases.front().Needs == world::CellNeed::Presentation);
}

TEST_CASE("a script hears cells come and go once each, in order", "[scripting][streaming]") {
	const bool luau = GENERATE(true, false);
	Store store("Town");
	BuildRow(store);
	using scene::StreamingEventKind;
	// What happened before the script started is not news.
	scene::PublishStreamingEvents(store, {{{0, 0, 0}, StreamingEventKind::Activated}}, false);
	const auto runtime = engine::script::MakeRuntime(store, luau ? Language::Luau : Language::JavaScript);
	REQUIRE(runtime != nullptr);
	MustRun(
		*runtime,
		luau ? R"(
local streaming = game:GetService('WorldStreamingService')
local heard = ''
local function note(text) heard ..= text .. ';' workspace:SetAttribute('Heard', heard) end
streaming.CellActivated:Connect(function(cell, revision) note('+' .. cell .. '@' .. revision) end)
streaming.CellDeactivated:Connect(function(cell, revision) note('-' .. cell .. '@' .. revision) end)
streaming.CellFailed:Connect(function(cell, reason) note('!' .. cell .. '=' .. reason) end)
streaming.BudgetPressureChanged:Connect(function(active) note(tostring(active)) end)
)"
			 : R"(
const streaming = game.GetService('WorldStreamingService');
let heard = '';
const note = (text) => { heard += text + ';'; workspace.SetAttribute('Heard', heard); };
streaming.CellActivated.Connect((cell, revision) => note('+' + cell + '@' + revision));
streaming.CellDeactivated.Connect((cell, revision) => note('-' + cell + '@' + revision));
streaming.CellFailed.Connect((cell, reason) => note('!' + cell + '=' + reason));
streaming.BudgetPressureChanged.Connect((active) => note(String(active)));
)"
	);
	const auto beat = [&] { REQUIRE(runtime->Heartbeat(1.0f / 60.0f)); };
	beat();
	CHECK(Heard(store).empty());
	scene::PublishStreamingEvents(
		store,
		{{{0, 0, 0}, StreamingEventKind::Deactivated, world::CellFailure::None, 4},
		 {{1, 0, 0}, StreamingEventKind::Activated, world::CellFailure::None, 5},
		 {{2, 0, 0}, StreamingEventKind::Failed, world::CellFailure::Malformed, 6}},
		true
	);
	beat();
	const std::string expected = "-Town/cell/0/0/0@4;+Town/cell/1/0/0@5;!Town/cell/2/0/0=" +
								 std::string(world::Describe(world::CellFailure::Malformed)) + ";true;";
	CHECK(Heard(store) == expected);
	beat();
	CHECK(Heard(store) == expected);
	// On a client the store has a name of its own, and the host's is sent.
	scene::SetStreamedPlace(store, Name("Harbour"));
	scene::PublishStreamingEvents(store, {{{3, 0, 0}, StreamingEventKind::Activated, {}, 7}}, false);
	beat();
	CHECK(Heard(store) == expected + "+Harbour/cell/3/0/0@7;false;");
}

TEST_CASE("a script places regions, loads them and hears about them", "[scripting][streaming][region]") {
	const bool luau = GENERATE(true, false);
	Store store("Town");
	BuildRow(store);
	const Entity ada = scene::AddPlayer(store, "Ada");
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfServer();
	const Language language = luau ? Language::Luau : Language::JavaScript;
	const auto runtime = engine::script::MakeRuntime(store, language, limits);
	REQUIRE(runtime != nullptr);
	MustRun(
		*runtime,
		luau ? R"(
local streaming = game:GetService('WorldStreamingService')
local ada = game:GetService('Players'):GetPlayers()[1]
local spot = Vector3.new(5, 5, 5)
assert(#streaming:GetRegions() == 0 and streaming:GetRegionAt(spot) == nil)
local ball = streaming:KeepLoaded(spot, 12)
assert(ball:IsA('StreamingRegion') and ball.Parent == workspace)
assert(ball.Shape == Enum.StreamingRegionShape.Ball and ball.Load == Enum.StreamingRegionLoad.Always)
assert(ball.Size == Vector3.new(24, 24, 24) and ball.Simulate and not ball.Group)
local box = streaming:KeepLoaded(spot, Vector3.new(4, 6, 8))
assert(box.Shape == Enum.StreamingRegionShape.Box and box.Size == Vector3.new(4, 6, 8))
-- It is no cell of its own, so it owns nothing.
assert(streaming:GetRegionAt(spot) == nil and streaming:GetCellName(spot) == 'Town/cell/0/0/0')
box.Name = 'Vault'
box.Group = true
box.Load = 'Manual'
assert(streaming:GetRegionAt(spot) == box and streaming:GetCellName(spot) == 'Town/group/2')
assert(streaming:GetCellName(spot + Vector3.new(3, 0, 0)) == 'Town/cell/0/0/0')
local all = streaming:GetRegions()
assert(#all == 2 and all[1] == ball and all[2] == box)
assert(not streaming:IsRegionReady(box, ada), 'nobody opened it for them')
streaming:LoadRegion(box, ada)
assert(streaming:IsRegionReady(box, ada))
streaming:UnloadRegion(box, ada)
assert(not streaming:IsRegionReady(box, ada) and not box.Loaded)
streaming:LoadRegion(box)
assert(box.Loaded and streaming:IsRegionReady(box, ada))
for _, bad in {
	function() streaming:KeepLoaded(Vector3.new(0 / 0, 0, 0), 5) end,
	function() streaming:KeepLoaded(spot, -1) end,
	function() streaming:KeepLoaded(spot, 1 / 0) end,
	function() streaming:KeepLoaded(spot, 5000) end,
	function() streaming:KeepLoaded(spot, Vector3.new(1, 0, 1)) end,
	function() streaming:LoadRegion(ball) end,
	function() streaming:LoadRegion(workspace) end,
	function() streaming:LoadRegion(box, workspace) end,
} do
	assert(not pcall(bad), 'refused')
end
local heard = ''
local function note(text) heard ..= text .. ';' workspace:SetAttribute('Heard', heard) end
local function name(region) return if region then region.Name else 'nothing' end
streaming.PlayerEnteredRegion:Connect(function(player, region) note(player.Name .. '>' .. name(region)) end)
streaming.PlayerLeftRegion:Connect(function(player, region) note(player.Name .. '<' .. name(region)) end)
streaming.RegionReady:Connect(function(region) note('+' .. name(region)) end)
streaming.RegionLeaving:Connect(function(region) note('-' .. name(region)) end)
)"
			 : R"(
const streaming = game.GetService('WorldStreamingService');
const ada = game.GetService('Players').GetPlayers()[0];
const check = (ok, why) => { if (!ok) throw new Error(why); };
const spot = Vector3.new(5, 5, 5);
check(streaming.GetRegions().length === 0 && streaming.GetRegionAt(spot) == null, 'none');
const ball = streaming.KeepLoaded(spot, 12);
check(ball.IsA('StreamingRegion') && ball.Parent.Name === 'Workspace', 'a ball');
check(ball.Size.X === 24 && ball.Simulate && !ball.Group, 'as large as asked');
const box = streaming.KeepLoaded(spot, Vector3.new(4, 6, 8));
check(box.Size.Z === 8, 'a box');
check(streaming.GetRegionAt(spot) == null && streaming.GetCellName(spot) === 'Town/cell/0/0/0', 'the grid');
box.Name = 'Vault';
box.Group = true;
box.Load = 'Manual';
check(streaming.GetRegionAt(spot).Name === 'Vault' && streaming.GetCellName(spot) === 'Town/group/2', 'the group');
const all = streaming.GetRegions();
check(all.length === 2 && all[0].Name === 'KeepLoaded' && all[1].Name === 'Vault', 'both');
check(!streaming.IsRegionReady(box, ada), 'nobody opened it');
streaming.LoadRegion(box, ada);
check(streaming.IsRegionReady(box, ada), 'opened');
streaming.UnloadRegion(box, ada);
check(!streaming.IsRegionReady(box, ada) && !box.Loaded, 'closed');
streaming.LoadRegion(box);
check(box.Loaded && streaming.IsRegionReady(box, ada), 'for everybody');
for (const bad of [
	() => streaming.KeepLoaded(Vector3.new(NaN, 0, 0), 5),
	() => streaming.KeepLoaded(spot, -1),
	() => streaming.KeepLoaded(spot, Infinity),
	() => streaming.KeepLoaded(spot, 5000),
	() => streaming.KeepLoaded(spot, Vector3.new(1, 0, 1)),
	() => streaming.LoadRegion(ball),
	() => streaming.LoadRegion(workspace),
	() => streaming.LoadRegion(box, workspace),
]) {
	let refused = false;
	try { bad(); } catch (e) { refused = true; }
	check(refused, 'refused');
}
let heard = '';
const note = (text) => { heard += text + ';'; workspace.SetAttribute('Heard', heard); };
const name = (region) => region ? region.Name : 'nothing';
streaming.PlayerEnteredRegion.Connect((player, region) => note(player.Name + '>' + name(region)));
streaming.PlayerLeftRegion.Connect((player, region) => note(player.Name + '<' + name(region)));
streaming.RegionReady.Connect((region) => note('+' + name(region)));
streaming.RegionLeaving.Connect((region) => note('-' + name(region)));
)"
	);
	const scene::StreamingRegions regions = scene::StreamingRegionsOf(store);
	REQUIRE(regions.Rows.size() == 2);
	const Entity vault = regions.Rows[1].Instance;
	const auto said = [&](scene::StreamingEventKind kind, Entity region, Entity player) {
		scene::StreamingEvent event;
		event.Coordinate = world::GroupCell(2);
		event.Kind = kind;
		event.Region = region;
		event.Player = player;
		return event;
	};
	using enum scene::StreamingEventKind;
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	scene::PublishStreamingEvents(
		store,
		{said(RegionReady, vault, {}),
		 said(PlayerEnteredRegion, vault, ada),
		 said(PlayerLeftRegion, {}, ada)},
		false
	);
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	CHECK(Heard(store) == "+Vault;Ada>Vault;Ada<nothing;");
	scene::PublishStreamingEvents(store, {said(RegionLeaving, vault, {})}, false);
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	CHECK(Heard(store) == "+Vault;Ada>Vault;Ada<nothing;-Vault;");

	// A world has only so many, and the script that asks for one more is told.
	const char *const fill = luau ? R"(
local streaming = game:GetService('WorldStreamingService')
while #streaming:GetRegions() < 256 do streaming:KeepLoaded(Vector3.zero, 1) end
local ok, why = pcall(function() streaming:KeepLoaded(Vector3.zero, 1) end)
assert(not ok and string.find(why, '256'), why)
)"
								  : R"(
{
	const streaming = game.GetService('WorldStreamingService');
	const zero = Vector3.new(0, 0, 0);
	while (streaming.GetRegions().length < 256) streaming.KeepLoaded(zero, 1);
	let why = '';
	try { streaming.KeepLoaded(zero, 1); } catch (e) { why = String(e); }
	if (!why.includes('256')) throw new Error('told why: ' + why);
}
)";
	MustRun(*runtime, fill);

	// None of it is a client's to do.
	Store copy("Town");
	BuildRow(copy);
	copy.SetAdoptOnly(true);
	limits.Role = engine::script::HostRole::OfClient();
	const auto client = engine::script::MakeRuntime(copy, language, limits);
	REQUIRE(client != nullptr);
	CHECK_FALSE(client->Run(
		luau ? "game:GetService('WorldStreamingService'):KeepLoaded(Vector3.zero, 5)"
			 : "game.GetService('WorldStreamingService').KeepLoaded(Vector3.new(0, 0, 0), 5)"
	));
	CHECK(client->LastError().find("server's") != std::string::npos);
}

TEST_CASE("a script in a resting cell is paused, and one put away starts again", "[scripting][streaming]") {
	const bool luau = GENERATE(true, false);
	const bool stored = GENERATE(false, true);
	Store store("Town");
	BuildRow(store);
	const Entity service = scene::WorldStreamingServiceOf(store);
	scene::StreamingSettings settings = *store.Get<scene::StreamingSettings>(service);
	settings.GraceSeconds = 0.1f;
	settings.Simulation =
		stored ? world::CellSimulation::OfflineAdvance : world::CellSimulation::SuspendWhenEmpty;
	store.Set(service, settings);
	Entity block;
	store.EachChild(scene::WorkspaceOf(store), [&](Entity child) {
		if (const auto *member = store.Get<scene::CellMember>(child);
			member != nullptr && member->Home.X == 2)
			block = child;
	});
	REQUIRE(block != engine::ecs::NULL_ENTITY);
	const std::string path = luau ? "clock.luau" : "clock.js";
	const Entity script = engine::script::MakeScript(store, path, "Clock", false);
	REQUIRE(store.SetParent(script, block));
	store.Set(
		script,
		engine::script::Program{
			Name(path),
			luau ? R"(
local starts = workspace:GetAttribute('Starts') or 0
workspace:SetAttribute('Starts', starts + 1)
local beats, waits = 0, 0
game:GetService('RunService').Heartbeat:Connect(function()
	beats += 1
	workspace:SetAttribute('Beats', beats)
end)
while true do
	task.wait(10 / 60)
	waits += 1
	workspace:SetAttribute('Waits', waits)
end
)"
				 : R"(
const starts = workspace.GetAttribute('Starts') ?? 0;
workspace.SetAttribute('Starts', starts + 1);
let beats = 0, waits = 0;
game.GetService('RunService').Heartbeat.Connect(() => workspace.SetAttribute('Beats', ++beats));
(async () => {
	for (;;) {
		await task.wait(10 / 60);
		workspace.SetAttribute('Waits', ++waits);
	}
})();
)"
		}
	);
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfServer();
	const auto runtime =
		engine::script::MakeRuntime(store, luau ? Language::Luau : Language::JavaScript, limits);
	REQUIRE(runtime != nullptr);
	MustRun(
		*runtime,
		luau ? R"(
local streaming = game:GetService('WorldStreamingService')
local heard = ''
local function note(text) heard ..= text .. ';' workspace:SetAttribute('Heard', heard) end
streaming.CellSuspended:Connect(function(cell) note('zz ' .. cell) end)
streaming.CellResumed:Connect(function(cell, seconds) note('up ' .. cell .. ' ' .. math.round(seconds * 60)) end)
)"
			 : R"(
const streaming = game.GetService('WorldStreamingService');
let heard = '';
const note = (text) => { heard += text + ';'; workspace.SetAttribute('Heard', heard); };
streaming.CellSuspended.Connect((cell) => note('zz ' + cell));
streaming.CellResumed.Connect((cell, seconds) => note('up ' + cell + ' ' + Math.round(seconds * 60)));
)"
	);
	engine::ecs::Scheduler systems;
	scene::RegisterCellSimulationSystem(systems, {});
	const auto run = [&](int ticks) {
		for (int tick = 0; tick < ticks; tick++) {
			systems.Tick(store, 1.0f / 60.0f);
			(void)runtime->UpdateScripts();
			REQUIRE(runtime->LastError().empty());
			REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		}
	};
	const auto count = [&](const char *name) {
		engine::ecs::AttributeValue value;
		return engine::ecs::GetAttribute(store, scene::WorkspaceOf(store), Name(name), value)
				   ? static_cast<int>(value.Double)
				   : 0;
	};
	const auto visit = [&] {
		scene::StreamingLease lease;
		lease.Centre = {25.0f, 5.0f, 5.0f};
		lease.HalfExtent = {1.0f, 1.0f, 1.0f};
		return scene::TakeStreamingLease(store, lease, 600.0f);
	};
	uint32_t lease = visit();
	run(24);
	const int beats = count("Beats");
	CHECK(beats >= 20);
	const int waits = count("Waits");
	CHECK(waits == 2);
	REQUIRE(scene::ReleaseStreamingLease(store, lease, engine::ecs::NULL_ENTITY));
	run(4);
	const int stopped = count("Beats");
	run(96);
	CHECK(count("Beats") == stopped);
	CHECK(count("Waits") == waits);
	CHECK(store.ClassOf(script).IsValid() == !stored);
	// Nobody is anywhere, so every cell rests.
	const std::string rested = "zz Town/cell/0/0/0;zz Town/cell/1/0/0;zz Town/cell/2/0/0;";
	CHECK(Heard(store) == rested);

	lease = visit();
	run(4);
	CHECK(count("Starts") == (stored ? 2 : 1));
	// Only a cell that is to be caught up is told how long it stood still.
	CHECK(Heard(store) == rested + (stored ? "up Town/cell/2/0/0 100;" : "up Town/cell/2/0/0 0;"));
	run(16);
	if (!stored) {
		// The wait it was in took up where it stopped.
		CHECK(count("Beats") - stopped <= 20);
		CHECK(count("Waits") == (24 + (count("Beats") - beats)) / 10);
	}
}

TEST_CASE("a script follows the world's origin", "[scripting][streaming][world-origin]") {
	const bool luau = GENERATE(true, false);
	const bool client = GENERATE(false, true);
	Store store("Town");
	BuildRow(store);
	// The second script is in a cell that rests.
	const Entity block = [&] {
		Entity found;
		store.EachChild(scene::WorkspaceOf(store), [&](Entity child) {
			if (const auto *member = store.Get<scene::CellMember>(child);
				member != nullptr && member->Home.X == 2)
				found = child;
		});
		return found;
	}();
	REQUIRE(block != engine::ecs::NULL_ENTITY);
	// Each script writes to a folder it made, since a client may write to nothing
	// else. Nothing rests on a client, so the second script is the server's.
	const char *const keeper = luau ? R"(
local board = Instance.new('Folder')
board.Name = script.Name .. 'Board'
board.Parent = workspace
local streaming = game:GetService('WorldStreamingService')
local kept = Vector3.new(25, 5, 5)
streaming.OriginMoved:Connect(function(shift)
	kept += shift
	board:SetAttribute('Moves', (board:GetAttribute('Moves') or 0) + 1)
	board:SetAttribute('Kept', kept)
end)
)"
									: R"(
const board = Instance.new('Folder');
board.Name = script.Name + 'Board';
board.Parent = workspace;
const streaming = game.GetService('WorldStreamingService');
let kept = Vector3.new(25, 5, 5);
let moves = 0;
streaming.OriginMoved.Connect((shift) => {
	kept = kept.add(shift);
	board.SetAttribute('Moves', ++moves);
	board.SetAttribute('Kept', kept);
});
)";
	const auto keep = [&](const char *name, Entity parent) -> Entity {
		if (client) return engine::ecs::NULL_ENTITY;
		const std::string path = std::string(name) + (luau ? ".luau" : ".js");
		const Entity script = engine::script::MakeScript(store, path, name, client);
		REQUIRE(store.SetParent(script, parent));
		store.Set(script, engine::script::Program{Name(path), keeper});
		return script;
	};
	const Entity resting = keep("Resting", block);
	if (!client) store.Set(resting, scene::Suspended{});
	engine::script::RuntimeLimits limits;
	limits.Role = client ? engine::script::HostRole::OfClient() : engine::script::HostRole::OfServer();
	const auto runtime =
		engine::script::MakeRuntime(store, luau ? Language::Luau : Language::JavaScript, limits);
	REQUIRE(runtime != nullptr);
	MustRun(
		*runtime,
		luau ? R"(
local streaming = game:GetService('WorldStreamingService')
local RunService = game:GetService('RunService')
local heard = ''
local board = Instance.new('Folder')
board.Name = 'Board'
board.Parent = workspace
local function note(text) heard ..= text .. ';' board:SetAttribute('Heard', heard) end
local kept = Vector3.new(5.25, 5, 5)
local home = streaming:ToAbsolute(kept)
assert(home.X == 5.25 and home.Y == 5 and home.Z == 5)
local origin = streaming:GetOrigin()
assert(origin.X == 0 and origin.Y == 0 and origin.Z == 0)
streaming.OriginMoved:Connect(function(shift)
	kept += shift
	assert(streaming:FromAbsolute(home) == kept, 'kept and absolute agree')
	note('moved ' .. shift.X .. ' ' .. streaming:GetOrigin().X)
end)
RunService.Heartbeat:Connect(function() note('beat ' .. kept.X) end)
for _, bad in {
	function() streaming:FromAbsolute() end,
	function() streaming:FromAbsolute({X = 1, Y = 2}) end,
	function() streaming:FromAbsolute({X = 1, Y = 2, Z = 'far'}) end,
	function() streaming:FromAbsolute({X = 1, Y = 2, Z = 0 / 0}) end,
	function() streaming:FromAbsolute({X = 1, Y = 2, Z = 1e300}) end,
	function() streaming:ToAbsolute(Vector3.new(1 / 0, 0, 0)) end,
	function() workspace:GetOrigin() end,
} do
	assert(not pcall(bad), 'refused')
end
-- Past what a float holds a place is still exact, and near the origin again it
-- comes back so.
streaming.CellActivated:Connect(function()
	local far = streaming:ToAbsolute(Vector3.new(0.25, 0, 0))
	note('far ' .. string.format('%.2f', far.X) .. ' ' .. streaming:FromAbsolute(far).X)
end)
)"
			 : R"(
const streaming = game.GetService('WorldStreamingService');
const check = (ok, why) => { if (!ok) throw new Error(why); };
let heard = '';
const board = Instance.new('Folder');
board.Name = 'Board';
board.Parent = workspace;
const note = (text) => { heard += text + ';'; board.SetAttribute('Heard', heard); };
let kept = Vector3.new(5.25, 5, 5);
const home = streaming.ToAbsolute(kept);
check(home.X === 5.25 && home.Y === 5 && home.Z === 5, 'absolute');
const origin = streaming.GetOrigin();
check(origin.X === 0 && origin.Y === 0 && origin.Z === 0, 'origin');
streaming.OriginMoved.Connect((shift) => {
	kept = kept.add(shift);
	const now = streaming.FromAbsolute(home);
	check(now.X === kept.X && now.Z === kept.Z, 'kept and absolute agree');
	note('moved ' + shift.X + ' ' + streaming.GetOrigin().X);
});
game.GetService('RunService').Heartbeat.Connect(() => note('beat ' + kept.X));
for (const bad of [
	() => streaming.FromAbsolute(),
	() => streaming.FromAbsolute({X: 1, Y: 2}),
	() => streaming.FromAbsolute({X: 1, Y: 2, Z: 'far'}),
	() => streaming.FromAbsolute({X: 1, Y: 2, Z: NaN}),
	() => streaming.FromAbsolute({X: 1, Y: 2, Z: 1e300}),
	() => streaming.ToAbsolute(Vector3.new(Infinity, 0, 0)),
	() => workspace.GetOrigin(),
]) {
	let refused = false;
	try { bad(); } catch (e) { refused = true; }
	check(refused, 'refused');
}
streaming.CellActivated.Connect(() => {
	const far = streaming.ToAbsolute(Vector3.new(0.25, 0, 0));
	note('far ' + far.X.toFixed(2) + ' ' + streaming.FromAbsolute(far).X);
});
)"
	);
	const auto read = [&](const char *folder,
						  const char *name) -> std::optional<engine::ecs::AttributeValue> {
		const Entity at = store.FindFirstChild(scene::WorkspaceOf(store), folder);
		engine::ecs::AttributeValue value;
		if (at == engine::ecs::NULL_ENTITY || !engine::ecs::GetAttribute(store, at, Name(name), value))
			return {};
		return value;
	};
	const auto heard = [&] { return read("Board", "Heard").value_or(engine::ecs::AttributeValue{}).String; };
	const auto pump = [&] {
		(void)runtime->UpdateScripts();
		INFO(runtime->LastError());
		REQUIRE(runtime->LastError().empty());
	};
	const auto beat = [&] {
		pump();
		const bool ok = runtime->Heartbeat(1.0f / 60.0f);
		INFO(runtime->LastError());
		REQUIRE(ok);
	};
	pump();
	beat();
	CHECK(heard() == "beat 5.25;");

	// Two moves before one beat are told as one, first of all, to the resting
	// script as well. One that starts after them is not told.
	REQUIRE(world::ShiftWorldOrigin(store, {1, 0, 0}));
	REQUIRE(world::ShiftWorldOrigin(store, {1, 0, 0}));
	(void)keep("Late", scene::WorkspaceOf(store));
	beat();
	const std::string first = "beat 5.25;moved -2048 2048;beat -2042.75;";
	CHECK(heard() == first);
	if (!client) {
		const auto kept = read("RestingBoard", "Kept");
		REQUIRE(kept);
		CHECK(kept->Vector3 == Vector3{25.0f - 2'048.0f, 5.0f, 5.0f});
		CHECK_FALSE(read("LateBoard", "Moves").has_value());
	}

	// A frame drawn between the move and the beat hears it first too, once.
	REQUIRE(world::ShiftWorldOrigin(store, {-1, 0, 0}));
	REQUIRE(runtime->RenderStepped(1.0f / 144.0f));
	const std::string second = first + "moved 1024 1024;";
	CHECK(heard() == second);
	beat();
	CHECK(heard() == second + "beat -1018.75;");
	if (!client) {
		const auto moves = read("RestingBoard", "Moves");
		REQUIRE(moves);
		CHECK(moves->Double == 2.0);
	}

	// Forty million metres out, where a Vector3 of the place would be four
	// metres apart.
	REQUIRE(world::ShiftWorldOrigin(store, {40'000, 0, 0}));
	scene::PublishStreamingEvents(store, {{{0, 0, 0}, scene::StreamingEventKind::Activated}}, false);
	beat();
	CHECK(heard().find("far 40961024.25 0.25;") != std::string::npos);
}
