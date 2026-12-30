// The floating islands without a picture: rock that hangs free, ropes that carry one from island to island,
// water in its place, and airs that change on demand.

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

TEST_SUITE_ID("engine.examples.e2e.floatingislands")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.smoothterrain")
TEST_DEPENDS("engine.scripthost.vegetationservice")

namespace {
	constexpr float TICK = 1.0f / 20.0f;

	// What every check may name: the islands, and one of them by its number.
	constexpr const char *KNOWN = R"(
local Replicated, Lighting = game:GetService('ReplicatedStorage'), game:GetService('Lighting')
local isles = workspace:FindFirstChild('Floating islands')
local wish = Replicated:FindFirstChild('FloatingIslandsWish')
local function island(index)
	for _, part in isles:GetChildren() do
		if string.find(part.Name, `^Island {index} `) then return part end
	end
	error(`no island {index}`)
end
)";

	struct IslandSuite {
		std::filesystem::path Previous = engine::core::Paths::Assets();
		engine::ecs::Store World{"floating_islands_suite"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		IslandSuite() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
			engine::core::Flags::Reset();
			REQUIRE(engine::examples::DeclareFlags());
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfBoth();
			engine::physics::PreparePhysicsWorld(World);
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World,
				Systems,
				engine::examples::ExamplePath("FloatingIslands.luau"),
				error,
				&Runtime,
				&limits
			);
			INFO(error);
			REQUIRE(loaded);
			engine::physics::RegisterPhysicsSystems(Systems);
		}
		IslandSuite(const IslandSuite &) = delete;
		IslandSuite &operator=(const IslandSuite &) = delete;
		~IslandSuite() {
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

TEST_CASE(
	"the floating islands hang free, their ropes lead from one to the next and their pool holds water",
	"[examples][floatingislands]"
) {
	IslandSuite suite;
	suite.Go(12);
	// None of them stands on the valley but the stacks, and all are dressed.
	suite.Does(R"(
local rocks = 0
for _, part in isles:GetChildren() do
	if string.find(part.Name, '^Island %d') then
		rocks += 1
		local foot = part.Position - Vector3.new(0, part.Size.Y / 2, 0)
		local ground = workspace.Terrain:FindGround(foot + Vector3.new(0, 900, 0), Vector3.new(0, -2000, 0))
		assert(ground ~= nil, `{part.Name} hangs over nothing`)
		local stands = string.find(part.Name, 'stack') ~= nil
		assert((foot.Y < ground.Y) == stands, `{part.Name} ends {foot.Y - ground.Y} m over the ground`)
	end
end
assert(rocks >= 18, `{rocks} rocks`)
local plants = isles['Island plants']
assert(#plants:GetChildren() >= 18 and plants:GetPlantCount() > 10000, `{plants:GetPlantCount()} plants`)
)");
	// Whoever walks a rope finds a step after each step, and an island at both its ends.
	suite.Does(R"(
local steps, ends = {}, 0
local rocks = {}
for _, part in isles:GetChildren() do
	if part.Name == 'Footing' then table.insert(steps, part) elseif string.find(part.Name, '^Island %d') then table.insert(rocks, part) end
end
assert(#steps > 60, `{#steps} steps`)
local around = RaycastParams.new()
around.FilterType = 'Include'
around.FilterDescendantsInstances = rocks
for index, step in steps do
	local tail, head = step.CFrame * Vector3.new(0, 0, step.Size.Z / 2), step.CFrame * Vector3.new(0, 0, -step.Size.Z / 2)
	local before, after = steps[index - 1], steps[index + 1]
	local follows = before ~= nil and (before.CFrame * Vector3.new(0, 0, -before.Size.Z / 2) - tail).Magnitude < 0.6
	local leads = after ~= nil and (after.CFrame * Vector3.new(0, 0, after.Size.Z / 2) - head).Magnitude < 0.6
	assert(follows or leads, `step {index} stands alone`)
	if not (follows and leads) then
		ends += 1
		local at = if follows then head else tail
		assert(#workspace:OverlapSphere(at, 3, around) > 0, `the rope ends in the air at {at}`)
	end
end
assert(ends >= 8 and ends % 2 == 0, `{ends} ends`)
)");
	// No mesh is read here, so an island is the box around it: the pool lies in the first one, its brook only
	// falls, and three falls go over an edge.
	suite.Does(R"(
local pool, brook, great = isles.Pool, isles.Brook, island(1)
local at, half = great.CFrame:PointToObjectSpace(pool.Position), great.Size / 2
assert(math.abs(at.X) + pool.Size.X / 2 < half.X and math.abs(at.Z) + pool.Size.Z / 2 < half.Z, `the pool hangs over the edge, {at}`)
assert(at.Y < half.Y and at.Y > half.Y - 6, `the pool is {half.Y - at.Y} m under the top`)
local way = brook:GetChildren()
table.sort(way, function(a, b) return a.Name < b.Name end)
assert(#way == 5, `{#way} points`)
for index = 2, #way do
	assert(way[index].Position.Y <= way[index - 1].Position.Y, `the brook climbs to its point {index}`)
end
local last = great.CFrame:PointToObjectSpace(way[#way].Position)
assert(math.abs(last.X) < half.X + 1 and math.abs(last.Z) < half.Z + 1, `the brook leaves the island at {last}`)
local falls = 0
for _, part in isles:GetChildren() do
	if part.Name == 'Fall mist' then falls += 1 end
end
assert(falls == 3 and Lighting:FindFirstChild('IslandStream') ~= nil, `{falls} falls`)
)");
	// Every air is another, the cloud rises on demand, and nonsense changes nothing.
	suite.Does(R"(
local seen = {}
for _ = 1, 4 do
	wish:FireServer('Air')
	task.wait()
end
)");
	suite.Go(0.5f);
	suite.Does(R"(
assert(string.find(wish:GetAttribute('Says'), 'air: White', 1, true), wish:GetAttribute('Says'))
wish:FireServer('Air') wish:FireServer('Cloud') wish:FireServer('Atlantis') wish:FireServer(7)
)");
	suite.Go(0.5f);
	suite.Does(R"(
local says = wish:GetAttribute('Says')
assert(string.find(says, 'air: Grey', 1, true) and string.find(says, 'cloud high', 1, true), says)
assert(Lighting:FindFirstChild('IslandMist') ~= nil and Lighting:FindFirstChild('IslandMistOver') ~= nil)
)");
}
