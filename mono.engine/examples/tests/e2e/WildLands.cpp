// The forest and the survival islands without a picture: a wood on hills with water in the valleys, and
// islands that are planned, built, lived on and remade from one number.

#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.wildlands")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.smoothterrain")
TEST_DEPENDS("engine.scripthost.vegetationservice")

namespace {
	constexpr float TICK = 1.0f / 20.0f;

	// What every check may name: the player, the state and the wishes of the islands, and the height of the
	// ground.
	constexpr const char *KNOWN = R"(
local Players, Replicated = game:GetService('Players'), game:GetService('ReplicatedStorage')
local Vegetation = game:GetService('VegetationService')
local ground = workspace.Terrain
local wood = workspace:FindFirstChild('Wildwood')
local player = Players:GetPlayers()[1]
local state, control = Replicated:FindFirstChild('Isle'), Replicated:FindFirstChild('IsleControl')
local houses = workspace:FindFirstChild('Houses')
-- What one check leaves for the next.
local kept = Replicated:FindFirstChild('Kept')
if kept == nil then
	kept = Instance.new('Folder')
	kept.Name = 'Kept'
	kept.Parent = Replicated
end
local function keep(name, value) kept:SetAttribute(name, value) end
local function was(name) return kept:GetAttribute(name) end
local function height(x, z)
	local hit = ground:FindGround(Vector3.new(x, 900, z), Vector3.new(0, -1200, 0))
	return if hit == nil then -math.huge else hit.Y
end
)";

	struct WildSuite {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		engine::ecs::Store World{"wild_suite"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		WildSuite(const char *demo, std::string_view attributes) {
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
		}
		WildSuite(const WildSuite &) = delete;
		WildSuite &operator=(const WildSuite &) = delete;
		~WildSuite() {
			engine::core::Flags::Reset();
			engine::core::Paths::SetAssetsOverride(Previous);
		}

		void Go(float seconds) {
			for (float gone = 0; gone < seconds; gone += TICK)
				Systems.Tick(World, TICK);
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		// Runs Luau that asserts what it wants.
		void Does(const std::string &code) {
			const bool ran = Runtime->Run(KNOWN + code);
			INFO(code);
			INFO(Runtime->LastError());
			REQUIRE(ran);
		}
	};
}

TEST_CASE("the wild forest has a wood on its hills and turns to its other lights", "[examples][wildforest]") {
	WildSuite suite("WildForest.luau", "Radius=700");
	suite.Go(2);
	suite.Does(R"(
local land, trees, grass = 0, 0, 0
for x = -600, 600, 100 do
	for z = -600, 600, 100 do
		local up = height(x, z)
		if up > 6 then
			land += 1
			for _, plant in Vegetation:GetPlantsNear(Vector3.new(x, up, z), 10, wood) do
				if plant.Height > 6 then trees += 1 else grass += 1 end
			end
		end
	end
end
assert(land > 60, `{land} places on land`)
assert(trees > 60 and grass > 1000, `{trees} trees, {grass} small plants`)
)");
	// The keys ask the server, and the line at the top says what it did.
	suite.Does(R"(
local wish = Replicated.WildForestWish
keep('said', wish:GetAttribute('Says'))
for _, key in { 'Hour', 'Fog', 'Small', 'Reach', 'Smooth' } do wish:FireServer(key) end
)");
	suite.Go(0.3f);
	suite.Does(R"(
local lighting = game:GetService('Lighting')
assert(Replicated.WildForestWish:GetAttribute('Says') ~= was('said'))
assert(lighting.ContactShadowLength == 0 and lighting.MicroShadows == 0 and lighting.ShadowDistance < 1500)
)");
}

TEST_CASE(
	"every seed is an island with a harbour, houses on dry level ground and roads round them",
	"[examples][isles]"
) {
	WildSuite suite("SurvivalIsles.luau", "Place=The isle,Panel=false");
	const auto remade = [&](const std::string &asks) {
		suite.Does("keep('made', state:GetAttribute('Made'))\n" + asks);
		suite.Go(1.2f);
		suite.Does("assert(state:GetAttribute('Made') ~= was('made') and not state:GetAttribute('Making'))");
	};
	const auto sound = [&] {
		suite.Does(R"(
local name = `{state:GetAttribute('Kind')} {state:GetAttribute('Seed')}`
local pads, roads = {}, {}
for _, made in ground:GetChildren() do
	if made:IsA('TerrainPad') then table.insert(pads, made) elseif made:IsA('TerrainRoad') then table.insert(roads, made) end
end
assert(string.find(state:GetAttribute('Sites'), 'harbour', 1, true), `{name}: no harbour`)
assert(#pads >= 8 and #roads >= 3, `{name}: {#pads} pads, {#roads} roads`)
for _, pad in pads do
	local at = pad.Position
	local up = height(at.X, at.Z)
	assert(up > 0.4, `{name}: a house at {up} m`)
	local turn = math.rad(pad.Turn)
	-- Level from corner to corner, and not on top of another house.
	for _, corner in { { 0.45, 0.45 }, { -0.45, 0.45 }, { 0.45, -0.45 }, { -0.45, -0.45 } } do
		local x, z = corner[1] * (pad.Size.X - 3), corner[2] * (pad.Size.Y - 3)
		local there = height(at.X + x * math.cos(turn) + z * math.sin(turn), at.Z - x * math.sin(turn) + z * math.cos(turn))
		assert(math.abs(there - up) < 0.6, `{name}: a floor {there - up} m off at {at.X}, {at.Z}`)
	end
	for _, other in pads do
		local apart = (other.Position - at) * Vector3.new(1, 0, 1)
		assert(other == pad or apart.Magnitude > (math.min(pad.Size.X, pad.Size.Y) + math.min(other.Size.X, other.Size.Y)) / 2 - 3, `{name}: two houses {apart.Magnitude} m apart`)
	end
	-- No road goes through a house.
	for _, road in roads do
		for _, point in road:GetPath() do
			local off = (point - at) * Vector3.new(1, 0, 1)
			local x = off.X * math.cos(turn) - off.Z * math.sin(turn)
			local z = off.X * math.sin(turn) + off.Z * math.cos(turn)
			assert(math.abs(x) > pad.Size.X / 2 - 2 or math.abs(z) > pad.Size.Y / 2 - 2, `{name}: a road {x}, {z} from the middle of a house of {pad.Size} at {at.X}, {at.Z}`)
		end
	end
end
local spawn = state:GetAttribute('Spawn')
local up = height(spawn.X, spawn.Z)
assert(up > 0.2 and up < 12, `{name}: ashore at {up} m`)
)");
	};
	suite.Go(1.5f);
	suite.Does("assert(state:GetAttribute('Made') == 1)");
	sound();
	for (const char *seed : {"1234"}) {
		remade("control:FireServer('Seed', " + std::string(seed) + ")");
		sound();
	}
	for (const char *kind : {"High isle", "Skerries"}) {
		remade("control:FireServer('Kind', '" + std::string(kind) + "')");
		sound();
	}

	// Nonsense makes no island and changes nothing.
	suite.Does(R"(
for _, name in { 'Made', 'Seed', 'Hour' } do keep(name, state:GetAttribute(name)) end
control:FireServer('Seed', 0 / 0) control:FireServer('Seed', 'much') control:FireServer('Kind', 'Atlantis')
control:FireServer('Hour', 'noon') control:FireServer(7, 7) control:FireServer('Here', Vector3.new(0 / 0, 0, 0))
control:FireServer('Swing', 'hard') control:FireServer('Search') control:FireServer('Fire', 3)
)");
	suite.Go(1);
	suite.Does(
		"for _, name in { 'Made', 'Seed', 'Hour' } do assert(state:GetAttribute(name) == was(name), name) end"
	);
}

TEST_CASE(
	"one lives on an island: searches a house, fells a tree, burns its wood and eats", "[examples][isles]"
) {
	WildSuite suite("SurvivalIsles.luau", "Place=Harbour,Panel=false");
	suite.Go(20);
	suite.Does(R"(
assert(player ~= nil, 'nobody plays')
assert(state:GetAttribute('Built') > 2 and #houses:GetChildren() == state:GetAttribute('Built'))
assert(player:GetAttribute('Health') == 100)
for _, house in houses:GetChildren() do
	for _, mark in house.Anchor:GetChildren() do
		if was('mark') == nil and mark:GetAttribute('Loot') then keep('mark', mark.WorldPosition) end
	end
end
control:FireServer('Here', was('mark'))
control:FireServer('Search', was('mark'))
)");
	suite.Go(0.3f);
	suite.Does(R"(
local searched = 0
for _, house in houses:GetChildren() do
	for _, mark in house.Anchor:GetChildren() do
		searched += if mark:GetAttribute('Searched') then 1 else 0
	end
end
assert(searched == 1, `{searched} marks searched`)
player:SetAttribute('Axe', 1) player:SetAttribute('Tin', 1) player:SetAttribute('Wood', 0) player:SetAttribute('Matches', 3)
for x = -700, 700, 60 do
	for z = -700, 700, 60 do
		local up = height(x, z)
		if was('tree') == nil and up > 8 then
			for _, plant in Vegetation:GetPlantsNear(Vector3.new(x, up, z), 12, wood, { Ground = false }) do
				if plant.Height > 8 then keep('tree', plant.Position) break end
			end
		end
	end
end
assert(was('tree') ~= nil, 'no tree')
keep('near', was('tree') + Vector3.new(1.3, 1.3, 0))
control:FireServer('Here', was('near'))
)");
	for (int blow = 0; blow < 12; ++blow) {
		// The player's own machine keeps saying where its camera is, so each blow says it again.
		suite.Does(
			"control:FireServer('Here', was('near')) control:FireServer('Swing', { was('near'), was('tree') "
			"+ Vector3.new(0, 1.2, 0) - was('near') })"
		);
		suite.Go(0.5f);
	}
	suite.Go(8);
	suite.Does(R"(
assert(player:GetAttribute('Wood') >= 3, `{player:GetAttribute('Wood')} wood`)
assert(#Vegetation:GetPlantsNear(was('tree'), 0.5, wood, { Ground = false }) == 0)
keep('food', player:GetAttribute('Food'))
control:FireServer('Here', was('near'))
control:FireServer('Fire', was('near') + Vector3.new(1, -1.3, 1))
control:FireServer('Eat')
)");
	suite.Go(0.3f);
	suite.Does(R"(
assert(workspace:FindFirstChild('Campfire') ~= nil and player:GetAttribute('Matches') == 2)
assert(player:GetAttribute('Food') > was('food') and player:GetAttribute('Tin') == 0)
)");
}
