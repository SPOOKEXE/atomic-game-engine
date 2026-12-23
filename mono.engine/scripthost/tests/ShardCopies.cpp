// What a script may do to the copy of an instance that another shard owns.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.shardcopies")
TEST_DEPENDS("engine.scripthost.clientinstances")

using namespace engine;

TEST_CASE("a script reads a copy of another shard and may not write it", "[scripting][shards]") {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	const bool luau = language == script::Language::Luau;
	scene::RegisterSceneClasses();
	ecs::Store store("Town");
	scene::InstallServices(store);
	const auto workspace = scene::WorkspaceOf(store);
	const auto make = [&](std::string_view name, ecs::Entity parent) {
		const ecs::Entity part = store.CreateInstance(scene::PartClass(), name);
		REQUIRE(store.SetParent(part, parent));
		return part;
	};
	const ecs::Entity copy = make("Copy", workspace);
	const ecs::Entity below = make("Below", copy);
	store.SetResource(
		scene::WorldShard{
			*world::CellTable::Create(core::Name("Town"), *world::ParseCellSplit("x:0")), 0, 1, {}, {}, 0, {}
		}
	);
	for (const ecs::Entity row : {copy, below}) {
		store.Set(row, scene::ShardGhost{1, 0});
		store.Set(row, scene::Suspended{});
	}
	const std::string_view source = luau ? R"(
local copy = workspace:WaitForChild("Copy")
assert(copy:FindFirstChild("Below") and copy.Transparency == 0 and copy:GetAttribute("a") == nil)
local function refused(what)
	local ok, message = pcall(what)
	assert(not ok, "it was written")
	assert(string.find(message, "Town~1", 1, true), message)
end
refused(function() copy.Transparency = 1 end)
refused(function() copy.Name = "Mine" end)
refused(function() copy:SetAttribute("a", 1) end)
refused(function() copy:Destroy() end)
refused(function() copy.Below:AddTag("t") end)
refused(function() Instance.new("Part", copy) end)
local own = Instance.new("Part")
assert(not pcall(function() own.Parent = copy end))
local clone = copy:Clone()
clone.Name = "Mine"
clone.Parent = workspace
)"
										 : R"(
const copy = workspace.WaitForChild('Copy');
if (!copy.FindFirstChild('Below') || copy.Transparency !== 0) throw new Error('it cannot be read');
function refused(what) {
	let message = '';
	try { what(); } catch (error) { message = String(error.message); }
	if (!message.includes('Town~1')) throw new Error('it was written or did not say why: ' + message);
}
refused(() => { copy.Transparency = 1; });
refused(() => { copy.Name = 'Mine'; });
refused(() => { copy.SetAttribute('a', 1); });
refused(() => { copy.Destroy(); });
refused(() => { copy.FindFirstChild('Below').AddTag('t'); });
refused(() => { Instance.new('Part', copy); });
const clone = copy.Clone();
clone.Name = 'Mine';
clone.Parent = workspace;
)";
	const std::string path = luau ? "copies.luau" : "copies.js";
	store.SetResource(script::SourceCache{});
	store.ResourceMutable<script::SourceCache>()->Set(core::Name(path), source);
	const ecs::Entity server = script::MakeScript(store, path, "Server", false);
	REQUIRE(store.SetParent(server, workspace));
	const auto runtime = script::MakeRuntime(store, language, {});
	REQUIRE(runtime != nullptr);
	const bool ran = runtime->RunInstance(server);
	INFO(runtime->LastError());
	CHECK(ran);

	CHECK(store.Get<scene::Visual>(copy)->Transparency == 0.0f);
	CHECK(store.FindFirstChild(workspace, "Copy") == copy);
	// What was made from it is this shard's own, and moves.
	const ecs::Entity clone = store.FindFirstChild(workspace, "Mine");
	REQUIRE(clone != ecs::NULL_ENTITY);
	CHECK_FALSE(scene::IsGhost(store, clone));
	CHECK_FALSE(store.Has<scene::Suspended>(clone));
	const ecs::Entity cloneBelow = store.FindFirstChild(clone, "Below");
	REQUIRE(cloneBelow != ecs::NULL_ENTITY);
	CHECK_FALSE(scene::IsGhost(store, cloneBelow));
}
