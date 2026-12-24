// What scripts ask about water and pour into it, in both VMs.

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <format>

TEST_SUITE_ID("engine.scripthost.water")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

TEST_CASE("a script makes water, asks about it and pours into it", "[scripting][water]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		engine::physics::RegisterPhysicsComponents();
		engine::water::RegisterWaterTypes();
		Store store("water.script");
		engine::physics::PreparePhysicsWorld(store);
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const bool built = runtime->Run(
			language == Language::Luau ? R"(
local lake = Instance.new('WaterBody')
lake.Name = 'Lake'
lake.Size = Vector3.new(20, 4, 10)
lake.Position = Vector3.new(0, 10, 0)
lake.WaveModel = Enum.WaterWaveModel.Calm
lake.Parent = workspace

local river = Instance.new('WaterBody')
river.Name = 'River'
river.Shape = Enum.WaterShape.River
river.WaveModel = Enum.WaterWaveModel.Calm
for index, place in { Vector3.new(100, 0, 0), Vector3.new(130, -1, 0) } do
	local point = Instance.new('WaterPoint')
	point.Name = 'Point' .. index
	point.Position = place
	point.Speed = 2
	point.Parent = river
end
river.Parent = workspace

local crate = Instance.new('Part')
crate.Name = 'Crate'
crate.Size = Vector3.new(1, 1, 1)
crate.Anchored = false
crate.Position = Vector3.new(0, 10, 0)
crate.Parent = workspace
)"
									   : R"(
const lake = Instance.new('WaterBody');
lake.Name = 'Lake';
lake.Size = Vector3.new(20, 4, 10);
lake.Position = Vector3.new(0, 10, 0);
lake.WaveModel = Enum.WaterWaveModel.Calm;
lake.Parent = workspace;

const river = Instance.new('WaterBody');
river.Name = 'River';
river.Shape = Enum.WaterShape.River;
river.WaveModel = Enum.WaterWaveModel.Calm;
[Vector3.new(100, 0, 0), Vector3.new(130, -1, 0)].forEach((place, index) => {
	const point = Instance.new('WaterPoint');
	point.Name = 'Point' + index;
	point.Position = place;
	point.Speed = 2;
	point.Parent = river;
});
river.Parent = workspace;

const crate = Instance.new('Part');
crate.Name = 'Crate';
crate.Size = Vector3.new(1, 1, 1);
crate.Anchored = false;
crate.Position = Vector3.new(0, 10, 0);
crate.Parent = workspace;
)"
		);
		INFO(runtime->LastError());
		REQUIRE(built);
		engine::water::StepWater(store);
		const bool ok = runtime->Run(
			language == Language::Luau ? R"(
local lake, river = workspace.Lake, workspace.River
local water = workspace:GetWaterAt(Vector3.new(3, 9, 3))
assert(water.Body == lake, 'the lake')
assert(math.abs(water.Height - 10) < 0.01 and math.abs(water.Depth - 4) < 0.01, 'its height and depth')
assert(water.Normal.Y > 0.99, 'its normal')
assert(workspace:GetWaterAt(Vector3.new(50, 0, 0)) == nil, 'dry land')
assert(workspace:GetWaterAt(Vector3.new(3, 0, 3)) == nil, 'under the bed')
local run = river:GetSurfaceAt(Vector3.new(115, 0, 0))
assert(run.Velocity.X > 1, 'the river runs')
assert(river:GetSurfaceAt(Vector3.new(0, 0, 0)) == nil, 'not in the river')

assert(math.abs(lake:GetVolume() - 800) < 1, 'the volume')
assert(lake:AddWater(100) == true, 'poured')
assert(math.abs(lake.Level - 0.5) < 0.01, 'the level rose')

local contact = workspace.Crate:GetWaterContact()
assert(contact.Body == lake and contact.Submerged > 0.3, 'the crate is in the lake')

for _, wrong in {
	function() workspace:GetWaterAt('here') end,
	function() workspace:GetWaterAt(Vector3.new(0 / 0, 0, 0)) end,
	function() workspace.Crate:GetVolume() end,
	function() lake:AddWater(math.huge) end,
	function() lake:AddWater(1, Vector3.zero, -1) end,
	function() lake:GetWaterContact() end,
} do
	assert(pcall(wrong) == false, 'refused')
end
)"
									   : R"(
const pool = workspace.FindFirstChild('Lake'), stream = workspace.FindFirstChild('River');
const box = workspace.FindFirstChild('Crate');
const need = (ok, what) => { if (!ok) throw new Error(what); };
const water = workspace.GetWaterAt(Vector3.new(3, 9, 3));
need(water.Body.Equals(pool), 'the lake');
need(Math.abs(water.Height - 10) < 0.01 && Math.abs(water.Depth - 4) < 0.01, 'its height and depth');
need(water.Normal.Y > 0.99, 'its normal');
need(workspace.GetWaterAt(Vector3.new(50, 0, 0)) == null, 'dry land');
need(workspace.GetWaterAt(Vector3.new(3, 0, 3)) == null, 'under the bed');
need(stream.GetSurfaceAt(Vector3.new(115, 0, 0)).Velocity.X > 1, 'the river runs');

need(Math.abs(pool.GetVolume() - 800) < 1, 'the volume');
need(pool.AddWater(100) === true, 'poured');
need(Math.abs(pool.Level - 0.5) < 0.01, 'the level rose');

const contact = box.GetWaterContact();
need(contact.Body.Equals(pool) && contact.Submerged > 0.3, 'the crate is in the lake');

for (const wrong of [
	() => workspace.GetWaterAt('here'),
	() => workspace.GetWaterAt(Vector3.new(NaN, 0, 0)),
	() => box.GetVolume(),
	() => pool.AddWater(Infinity),
	() => pool.AddWater(1, Vector3.new(0, 0, 0), -1),
	() => pool.GetWaterContact(),
]) {
	let refused = false;
	try { wrong(); } catch { refused = true; }
	need(refused, 'refused');
}
)"
		);
		INFO(runtime->LastError());
		CHECK(ok);
	}
}

TEST_CASE("a script asks a body that fills the ground about all of its water", "[scripting][water]") {
	engine::scene::RegisterSceneClasses();
	engine::physics::RegisterPhysicsComponents();
	engine::water::RegisterWaterTypes();
	Store store("ground.water.script");
	(void)engine::scene::InstallServices(store);
	engine::physics::PreparePhysicsWorld(store);
	const auto terrain = engine::scene::TerrainInstanceOf(store);
	auto &recipe = *store.GetMutable<engine::scene::Terrain>(terrain);
	recipe.Generator = engine::core::Name("Island");
	recipe.Seed = 7;
	recipe.VerticalExtent = 2400.0f;
	recipe.Enabled = true;
	auto &ground = *store.GetMutable<engine::scene::SmoothTerrain>(terrain);
	ground.Smooth = true;
	ground.RiverCatchment = 16.0f;
	const auto rivers = engine::scene::TerrainSnapshotOf(store).Rivers;
	REQUIRE(rivers != nullptr);
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);
	REQUIRE(runtime->Run(R"(
local water = Instance.new('WaterBody')
water.Name = 'Rivers'
water.Shape = Enum.WaterShape.Terrain
water.WaveModel = Enum.WaterWaveModel.Calm
water.Parent = workspace
)"));
	engine::water::StepWater(store);
	// A pond that is not the first of them, and the middle of a stream.
	REQUIRE(rivers->Ponds().size() > 2);
	const auto &pond = rivers->Ponds().back();
	const auto &stretch = rivers->Stretches().front();
	const auto &point = rivers->Points()[stretch.First + stretch.Count / 2];
	const bool ok = runtime->Run(
		std::format(
			R"(
local water = workspace.Rivers
local pond, stream = Vector3.new({}, {}, {}), Vector3.new({}, {}, {})
assert(math.abs(water:GetSurfaceAt(pond).RestHeight - pond.Y) < 0.05, 'a pond')
assert(math.abs(water:GetSurfaceAt(stream).RestHeight - stream.Y) < 0.05, 'a stream')
assert(water:GetSurfaceAt(Vector3.new(0, 5000, 0)) == nil, 'dry land')
assert(water:GetVolume() > {}, 'all of the ponds')
assert(water:AddWater(100) == false, 'it has no level to raise')
assert(water.Level == 0, 'and keeps none')
)",
			pond.X,
			pond.Y,
			pond.Z,
			point.X,
			point.Y,
			point.Z,
			[&] {
				double ponds = 0.0;
				for (const auto &row : rivers->Ponds())
					ponds += 1.57 * double(row.HalfX) * double(row.HalfZ) * double(row.Depth);
				return ponds;
			}()
		)
	);
	INFO(runtime->LastError());
	CHECK(ok);
}
