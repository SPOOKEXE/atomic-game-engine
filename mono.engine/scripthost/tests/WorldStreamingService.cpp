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
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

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
