// What a script asks, changes and hears of plants through `VegetationService`, in
// both languages: the same calls, the same answers and the same refusals.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <memory>
#include <thread>

TEST_SUITE_ID("engine.scripthost.vegetationservice")
TEST_DEPENDS("engine.vegetation.streaming")

using engine::ecs::Entity;
using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;

namespace {
	// Registered before the store exists, so no resource is met before its
	// explicit name.
	std::unique_ptr<Store> Fresh(const char *name) {
		engine::vegetation::RegisterVegetationClasses();
		auto store = std::make_unique<Store>(name);
		engine::scene::InstallServices(*store);
		return store;
	}

	void MustRun(Runtime &runtime, const char *source) {
		INFO(source);
		const bool ok = runtime.Run(source);
		INFO(runtime.LastError());
		REQUIRE(ok);
	}
}

TEST_CASE("Luau writes species, plants a layer and harvests it", "[scripting][vegetation]") {
	const auto storeHeld = Fresh("vegetation_service_luau");
	Store &store = *storeHeld;
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);
	MustRun(*runtime, R"(
		local vegetation = game:GetService('VegetationService')
		local up = Vector3.new(0, 1, 0)

		local species = vegetation:GetSpecies()
		assert(#species >= 29 and table.find(species, 'Oak'), 'built in species')
		local biomes = vegetation:GetBiomes()
		assert(table.find(biomes.Meadow, 'Meadow Grass'), 'a biome lists its species')

		local oak = vegetation:GetRecipe('Oak')
		assert(oak.Form == 'Tree' and oak.Size.Height > 5)
		local held = vegetation:SetRecipe('Oak', {Size = {Height = 20}})
		assert(held.ClassName == 'VegetationSpecies' and held.Name == 'Oak')
		local tall = vegetation:GetRecipe('Oak')
		assert(tall.Size.Height == 20 and tall.Size.Spread == oak.Size.Spread, 'fields left out stay')
		vegetation:SetRecipe('Blue Spruce', {Form = 'Tree', Crown = 'Cone', Leaf = 'Needle', Size = {Height = 9}})
		assert(table.find(vegetation:GetSpecies(), 'Blue Spruce'))

		-- A species made up from a seed is the same each time, and is stored under its own name.
		local mine = vegetation:InventRecipe('Savanna', {Seed = 7})
		local again, other = vegetation:InventRecipe('Savanna', {Seed = 7}), vegetation:InventRecipe('Savanna', {Seed = 8})
		assert(mine.Stratum == 'Canopy' and mine.Name == again.Name and mine.Size.Height == again.Size.Height)
		assert(mine.Size.Height ~= other.Size.Height, 'another seed has other plants')
		assert(vegetation:InventRecipe('Savanna', {Seed = 7, Number = 5}).Stratum == 'Ground', 'cover comes last')
		assert(not table.find(vegetation:GetSpecies(), mine.Name), 'inventing stores nothing')
		assert(vegetation:SetRecipe(mine.Name, mine).Name == mine.Name)
		local stored = vegetation:GetRecipe(mine.Name)
		assert(stored.Size.Height == mine.Size.Height and stored.Form == mine.Form)
		assert(vegetation:CreatePlant(mine.Name).ClassName == 'Model')

		local tree = vegetation:CreatePlant('Blue Spruce', {Seed = 3, Age = 1, CFrame = CFrame.new(5, 0, 5)})
		assert(tree.ClassName == 'Model' and tree:FindFirstChild('Plant') and tree:FindFirstChild('Trunk'))
		local bare = vegetation:CreatePlant('Blue Spruce', {Collide = false})
		assert(bare:FindFirstChild('Trunk') == nil)
		local mesh = vegetation:CreatePlantMesh('Blue Spruce', {Level = 3})
		assert(mesh.ClassName == 'EditableMesh')

		local masks = game:GetService('MaskService')
		local floor = Instance.new('Part')
		floor.Name = 'Floor'
		floor.Size = Vector3.new(60, 2, 60)
		floor.Position = Vector3.new(0, -1, 0)
		floor.Anchored = true
		floor.Parent = workspace
		assert(masks:Fill(floor, 'Meadow', 1, up))
		local layer = Instance.new('VegetationLayer')
		layer.Name = 'Garden'
		layer.Mask = 'Meadow'
		layer.Species = 'Birch, Meadow Grass, Poppy'
		layer.TemperatureVariation = 0
		layer.MoistureVariation = 0
		layer.Parent = workspace

		local origin = Vector3.new(0, 0, 0)
		local near = vegetation:GetPlantsNear(origin, 20, layer)
		assert(#near > 100, 'plants near, got ' .. #near)
		for index = 2, #near do
			assert(near[index].Distance >= near[index - 1].Distance)
		end
		assert(near[1].Layer == layer and near[1].Height > 0 and near[1].Up.Y > 0.9)
		local trees = vegetation:GetPlantsNear(origin, 20, layer, {Ground = false})
		assert(#trees > 0 and #trees < 40 and trees[1].Species == 'Birch')
		assert(#vegetation:GetPlantsNear(origin, 20, layer, {Species = 'Birch'}) == #trees)

		local before = #vegetation:GetPlantsNear(origin, 20, layer, {Species = 'Birch'})
		local taken = vegetation:Harvest(origin, 20, layer, {Species = 'Birch', MaxPlants = 1})
		assert(#taken == 1 and taken[1].Species == 'Birch' and (taken[1].Position - trees[1].Position).Magnitude < 0.01)
		assert(#vegetation:GetPlantsNear(origin, 20, layer, {Species = 'Birch'}) == before - 1)
		assert(vegetation:Clear(origin, 8, layer))
		assert(#vegetation:GetPlantsNear(origin, 7, layer) == 0)
		assert(vegetation:Restore(layer) == 1 and vegetation:Restore() == 0, 'the wide clearing took in the narrow one')
		assert(#vegetation:GetPlantsNear(origin, 20, layer) == #near, 'everything is back')

		local climate = vegetation:SampleClimate(layer, origin, up)
		assert(math.abs(climate.Temperature - layer.Temperature) < 2 and climate.Moisture > 0 and climate.Slope < 0.01)
		assert(typeof(vegetation:GetGroundColor(layer, origin)) == 'Color3')
		assert(vegetation:GetStats(layer).Chunks == 0)
		vegetation:Refresh(layer)

		local function refused(text, call, ...)
			local ok, why = pcall(call, vegetation, ...)
			assert(not ok and string.find(tostring(why), text, 1, true), text .. ' was expected, got ' .. tostring(why))
		end
		refused("no plant species named 'Oka'", vegetation.GetRecipe, 'Oka')
		refused("biome named 'Savana'", vegetation.InventRecipe, 'Savana')
		refused("biome named 'Ice'", vegetation.InventRecipe, 'Ice')
		refused("no option named 'Sede'", vegetation.InventRecipe, 'Savanna', {Sede = 1})
		refused("from 0 to 1", vegetation.InventRecipe, 'Savanna', {Strangeness = 2})
		refused("at most 1000000", vegetation.InventRecipe, 'Savanna', {Number = 1000001})
		refused('Hieght', vegetation.SetRecipe, 'Oak', {Size = {Hieght = 3}})
		refused('cannot name', vegetation.SetRecipe, 'a,b', {})
		refused('named fields', vegetation.SetRecipe, 'Oak', {1, 2})
		refused("no option named 'Sead'", vegetation.CreatePlant, 'Oak', {Sead = 1})
		refused('from 0 to 3', vegetation.CreatePlantMesh, 'Oak', {Level = 4})
		assert(#vegetation:GetPlantsNear(origin, 20, layer, {Standing = true}) == 0, 'nothing is grown for nobody')
		refused("no option named 'Standing'", vegetation.Harvest, origin, 20, layer, {Standing = true})
		refused('radius', vegetation.GetPlantsNear, origin, 65)
		refused('radius', vegetation.Clear, origin, -1)
		refused('VegetationLayer', vegetation.SampleClimate, floor, origin)
		refused('at most 32', vegetation.Harvest, origin, 20, layer, {Species = 'Meadow Grass'})
		assert(#vegetation:GetPlantsNear(origin, 20, layer) == #near, 'a refusal takes nothing')
	)");
}

TEST_CASE("JavaScript writes species, plants a layer and harvests it", "[scripting][vegetation]") {
	const auto storeHeld = Fresh("vegetation_service_js");
	Store &store = *storeHeld;
	const auto runtime = MakeRuntime(store, Language::JavaScript);
	REQUIRE(runtime != nullptr);
	MustRun(*runtime, R"({
		const must = (ok, why) => { if (!ok) throw new Error(why); };
		const vegetation = game.GetService('VegetationService');
		const up = Vector3.new(0, 1, 0);
		must(vegetation.GetSpecies().includes('Oak'), 'species');
		must(vegetation.GetBiomes().Meadow.includes('Meadow Grass'), 'biomes');
		must(vegetation.SetRecipe('Oak', {Size: {Height: 20}}).ClassName === 'VegetationSpecies', 'set');
		must(vegetation.GetRecipe('Oak').Size.Height === 20, 'get');
		must(vegetation.CreatePlant('Oak', {Seed: 2}).ClassName === 'Model', 'plant');
		const odd = vegetation.InventRecipe('Tundra', {Seed: 3, Number: 1, Strangeness: 1});
		must(odd.Stratum === 'Understory' && vegetation.SetRecipe(odd.Name, odd).Name === odd.Name, 'invented');
		must(vegetation.CreatePlantMesh('Oak', {Level: 3}).ClassName === 'EditableMesh', 'mesh');

		const floor = Instance.new('Part');
		floor.Size = Vector3.new(60, 2, 60);
		floor.Position = Vector3.new(0, -1, 0);
		floor.Anchored = true;
		floor.Parent = workspace;
		must(game.GetService('MaskService').Fill(floor, 'Meadow', 1, up), 'fill');
		const layer = Instance.new('VegetationLayer');
		layer.Mask = 'Meadow';
		layer.Species = 'Birch, Meadow Grass';
		layer.Parent = workspace;
		const origin = Vector3.new(0, 0, 0);
		const near = vegetation.GetPlantsNear(origin, 15, layer);
		must(near.length > 50, 'near ' + near.length);
		must(near[0].Layer.ClassName === 'VegetationLayer' && near[0].Height > 0, 'a plant');
		const taken = vegetation.Harvest(origin, 15, layer, {Species: 'Birch', MaxPlants: 1});
		must(taken.length === 1, 'taken ' + taken.length);
		must(vegetation.GetPlantsNear(origin, 15, layer).length === near.length - 1, 'one less');
		must(vegetation.Clear(origin, 5, layer) && vegetation.Restore(layer) === 1, 'clear and restore');
		must(vegetation.SampleClimate(layer, origin).Moisture > 0, 'climate');
		must(vegetation.GetStats(layer).Trees === 0, 'stats');
		must(vegetation.GetPlantsNear(origin, 15, layer, {Standing: true}).length === 0, 'nothing is grown for nobody');
		let why = '';
		try { vegetation.CreatePlant('Oak', {Sead: 1}); } catch (error) { why = String(error); }
		must(why.includes("no option named 'Sead'"), why);
	})");
}

TEST_CASE("plants cleared, put back and grown are heard in both languages", "[scripting][vegetation]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		const bool luau = language == Language::Luau;
		INFO((luau ? "Luau" : "JavaScript"));
		const auto storeHeld = Fresh("vegetation_service_signals");
		Store &store = *storeHeld;
		const Entity eye = store.Create();
		store.Set(eye, engine::scene::Transform{});
		store.SetResource(engine::scene::ActiveCamera{eye});
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		MustRun(
			*runtime,
			luau ? R"(
			local vegetation = game:GetService('VegetationService')
			local floor = Instance.new('Part')
			floor.Size = Vector3.new(40, 2, 40)
			floor.Position = Vector3.new(0, -1, 0)
			floor.Anchored = true
			floor.Parent = workspace
			game:GetService('MaskService'):Fill(floor, 'Meadow', 1)
			local layer = Instance.new('VegetationLayer')
			layer.Name = 'Garden'
			layer.Mask = 'Meadow'
			layer.Species = 'Birch'
			layer.ViewDistance = 20
			layer.GroundDistance = 10
			layer.Parent = workspace
			workspace:SetAttribute('heard', '')
			local function hear(name)
				vegetation[name]:Connect(function(event)
					local radius = event.Radius and tostring(event.Radius) or ''
					workspace:SetAttribute('heard', workspace:GetAttribute('heard') .. name .. ':' .. event.Layer.Name .. radius .. ';')
				end)
			end
			hear('LayerGrown')
			hear('PlantsCleared')
			hear('PlantsRestored')
		)"
				 : R"({
			const vegetation = game.GetService('VegetationService');
			const floor = Instance.new('Part');
			floor.Size = Vector3.new(40, 2, 40);
			floor.Position = Vector3.new(0, -1, 0);
			floor.Anchored = true;
			floor.Parent = workspace;
			game.GetService('MaskService').Fill(floor, 'Meadow', 1);
			const layer = Instance.new('VegetationLayer');
			layer.Name = 'Garden';
			layer.Mask = 'Meadow';
			layer.Species = 'Birch';
			layer.ViewDistance = 20;
			layer.GroundDistance = 10;
			layer.Parent = workspace;
			workspace.SetAttribute('heard', '');
			for (const name of ['LayerGrown', 'PlantsCleared', 'PlantsRestored'])
				vegetation[name].Connect((event) => {
					const radius = event.Radius === undefined ? '' : String(event.Radius);
					workspace.SetAttribute('heard', workspace.GetAttribute('heard') + name + ':' + event.Layer.Name + radius + ';');
				});
		})"
		);
		const Entity layer = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Garden");
		const auto settle = [&] {
			for (int tick = 0; tick < 4000; ++tick) {
				store.AdvanceTick(1.0f / 60.0f);
				engine::vegetation::StreamVegetation(store, engine::vegetation::VegetationRole::Presented);
				runtime->Heartbeat(1.0f / 60.0f);
				if (tick > 12 && engine::vegetation::StatsOf(store, layer).Waiting == 0) return;
				std::this_thread::sleep_for(std::chrono::microseconds(200));
			}
			FAIL("the layer never finished growing");
		};
		settle();
		REQUIRE(engine::vegetation::ClearVegetation(store, layer, {1.0f, 0.0f, 1.0f}, 3.0f));
		settle();
		REQUIRE(engine::vegetation::RestoreVegetation(store, layer) == 1);
		settle();
		INFO(runtime->LastError());
		MustRun(
			*runtime,
			luau ? "local heard = workspace:GetAttribute('heard') "
				   "assert(heard == 'LayerGrown:Garden;PlantsCleared:Garden3;LayerGrown:Garden;"
				   "PlantsRestored:Garden3;LayerGrown:Garden;', heard)"
				 : "{ const heard = workspace.GetAttribute('heard'); if (heard !== "
				   "'LayerGrown:Garden;PlantsCleared:Garden3;LayerGrown:Garden;PlantsRestored:Garden3;"
				   "LayerGrown:Garden;') throw new Error(heard); }"
		);
	}
}

TEST_CASE("a client asks about plants and may not take them", "[scripting][vegetation]") {
	const auto storeHeld = Fresh("vegetation_service_client");
	Store &store = *storeHeld;
	// As a client of its own, and as a player's copy of a server's world.
	store.SetAdoptOnly(GENERATE(false, true));
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfClient();
	const auto runtime = MakeRuntime(store, Language::Luau, limits);
	REQUIRE(runtime != nullptr);
	MustRun(*runtime, R"(
		local vegetation = game:GetService('VegetationService')
		assert(#vegetation:GetSpecies() > 0 and #vegetation:GetPlantsNear(Vector3.new(0, 0, 0), 5) == 0)
		for _, call in {
			function() vegetation:SetRecipe('Oak', {}) end,
			function() vegetation:Harvest(Vector3.new(0, 0, 0), 5) end,
			function() vegetation:Clear(Vector3.new(0, 0, 0), 5) end,
			function() vegetation:Restore() end,
		} do
			local ok, why = pcall(call)
			assert(not ok and string.find(tostring(why), 'only change plants on the server', 1, true), tostring(why))
		end

		-- A kind of its own it may grow, and what it grew is its own to change.
		for height = 3, 4 do
			local held = vegetation:SetRecipe('Mine', {Form = 'Shrub', Size = {Height = height}})
			assert(held.Name == 'Mine' and vegetation:GetRecipe('Mine').Size.Height == height)
		end
		local mesh = vegetation:CreatePlantMesh('Mine', {Seed = 2})
		mesh.Name = 'Renamed'
		mesh.Parent = game:GetService('ReplicatedStorage')
		local plant = vegetation:CreatePlant('Oak', {Seed = 2})
		plant.Parent = workspace
		assert(plant:IsDescendantOf(workspace) and mesh.Name == 'Renamed')
	)");
}

TEST_CASE("scripts tread plants down and ask how trodden a place is", "[scripting][vegetation][trample]") {
	const auto [language, press, ask] = GENERATE(
		table<Language, const char *, const char *>(
			{{Language::Luau,
			  R"(
				local vegetation = game:GetService('VegetationService')
				local layer = Instance.new('VegetationLayer')
				layer.TrailSeconds = 1e9
				assert(layer.TrailSeconds == 3600, 'as long as a trail may last')
				layer.TrailSeconds = 20
				layer.Parent = workspace
				-- Nothing is remembered before the world was stepped once.
				assert(vegetation:GetTrample(Vector3.new(3, 0, 0)) == 0)
				vegetation:Trample(Vector3.new(3, 0, 0), 1.5)
				vegetation:Trample(Vector3.new(-9, 0, 0), 1.5, 0.5)
				for text, call in {
					['radius'] = function() vegetation:Trample(Vector3.new(0, 0, 0), 33) end,
					['the strength must be from 0 to 1'] = function() vegetation:Trample(Vector3.new(0, 0, 0), 1, 2) end,
					['the position must be finite'] = function() vegetation:Trample(Vector3.new(0 / 0, 0, 0), 1) end,
				} do
					local ok, why = pcall(call)
					assert(not ok and string.find(tostring(why), text, 1, true), tostring(why))
				end
			  )",
			  R"(
				local vegetation = game:GetService('VegetationService')
				assert(vegetation:GetTrample(Vector3.new(3, 0, 0)) > 0.95)
				assert(math.abs(vegetation:GetTrample(Vector3.new(-9, 0, 0)) - 0.5) < 0.02)
				assert(vegetation:GetTrample(Vector3.new(6, 0, 0)) == 0)
			  )"},
			 {Language::JavaScript,
			  R"({
				const vegetation = game.GetService('VegetationService');
				const layer = Instance.new('VegetationLayer');
				layer.TrailSeconds = 20;
				layer.Parent = workspace;
				vegetation.Trample(Vector3.new(3, 0, 0), 1.5);
				vegetation.Trample(Vector3.new(-9, 0, 0), 1.5, 0.5);
			  })",
			  R"({
				const vegetation = game.GetService('VegetationService');
				const at = x => vegetation.GetTrample(Vector3.new(x, 0, 0));
				if (!(at(3) > 0.95 && Math.abs(at(-9) - 0.5) < 0.02 && at(6) === 0))
					throw new Error([at(3), at(-9), at(6)].join());
			  })"}}
		)
	);
	// On a server and on a player's machine alike.
	const bool client = GENERATE(false, true);
	const auto storeHeld = Fresh("vegetation_service_trample");
	Store &store = *storeHeld;
	engine::script::RuntimeLimits limits;
	if (client) limits.Role = engine::script::HostRole::OfClient();
	const auto runtime = MakeRuntime(store, language, limits);
	REQUIRE(runtime != nullptr);
	MustRun(*runtime, press);
	store.AdvanceTick(1.0f / 60.0f);
	engine::scene::StepTrample(store, engine::vegetation::TrailSecondsOf(store));
	MustRun(*runtime, ask);
}
