// A tool's Script and LocalScript follow a player's gear: storage while the
// tool is a template, running once it is in a Backpack, and restarted each
// time a spawn refills the Backpack.
//
// One host that is server and client at once, the way single-player and Studio
// Play run, with `UpdateScripts` called before each beat as every host's
// `script-heartbeat` does. Along the way: StarterPack and StarterGear are
// storage, a LocalScript moved out of the tool into Workspace stops and its
// Heartbeat connection goes quiet, moved into PlayerScripts it starts from the
// top again, a respawn stops the old copies and starts the new ones, and a
// second player's Backpack runs the Script but not the LocalScript, which
// belongs to a player this host is not looking through.

#include "ScriptWorld.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.e2e.toolscripts")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.scene.services")
TEST_DEPENDS("engine.scene.characters")

using engine::ecs::Entity;
using engine::ecs::Store;
using engine::script::HostRole;
using engine::script::Language;
using engine::script::RuntimeLimits;
using namespace engine::scripthost::e2e;

namespace {
	// Each program counts its starts once and its beats on every Heartbeat,
	// in workspace attributes the test reads back.
	constexpr const char *SERVER_PROGRAM = R"(
		workspace:SetAttribute('ServerRuns', (workspace:GetAttribute('ServerRuns') or 0) + 1)
		game:GetService('RunService').Heartbeat:Connect(function()
			workspace:SetAttribute('ServerBeats', (workspace:GetAttribute('ServerBeats') or 0) + 1)
		end)
	)";
	// A client may change only the instances it made, so each start makes its
	// own counter part and counts its beats on that.
	constexpr const char *CLIENT_PROGRAM = R"(
		assert(game:GetService('Players').LocalPlayer.Name == 'Ada', 'a LocalScript ran for somebody else')
		local counter = Instance.new('Part')
		counter.Name = 'ClientRun'
		counter.Parent = workspace
		game:GetService('RunService').Heartbeat:Connect(function()
			counter:SetAttribute('Beats', (counter:GetAttribute('Beats') or 0) + 1)
		end)
	)";

	// How many client starts there were, or how many beats they heard in all.
	double ClientCount(const Store &store, bool beats) {
		double total = 0.0;
		store.EachChild(engine::scene::WorkspaceOf(store), [&](Entity child) {
			if (store.InstanceNameOf(child) != engine::core::Name("ClientRun")) return;
			engine::ecs::AttributeValue value;
			if (!beats)
				total += 1.0;
			else if (engine::ecs::GetAttribute(store, child, engine::core::Name("Beats"), value))
				total += value.Double;
		});
		return total;
	}
}

TEST_CASE("a tool's scripts follow a player's gear through spawns", "[scripting][e2e]") {
	engine::scene::EnsureClassTree();
	Store store("tool_scripts");
	engine::scene::InstallServices(store);
	engine::script::RegisterScriptComponents();
	store.SetResource(engine::script::SourceCache{});
	auto &cache = *store.ResourceMutable<engine::script::SourceCache>();
	cache.Set(engine::core::Name("tool-server.luau"), SERVER_PROGRAM);
	cache.Set(engine::core::Name("tool-client.luau"), CLIENT_PROGRAM);

	// The template: a Tool in StarterPack holding one of each script.
	const Entity tool = store.CreateInstance(engine::scene::ToolClass(), "Torch");
	REQUIRE(store.SetParent(tool, store.FindFirstRoot("StarterPack")));
	REQUIRE(store.SetParent(engine::script::MakeScript(store, "tool-server.luau", "Server"), tool));
	REQUIRE(store.SetParent(engine::script::MakeScript(store, "tool-client.luau", "Client", true), tool));

	RuntimeLimits limits;
	limits.Role = HostRole::OfBoth();
	const auto runtime = engine::script::MakeRuntime(store, Language::Luau, limits);
	const auto beat = [&] {
		(void)runtime->UpdateScripts();
		INFO(runtime->LastError());
		Beat(store, *runtime);
	};

	// A template runs nowhere.
	CHECK(runtime->UpdateScripts() == 0);

	// Joining copies StarterPack into StarterGear, which is storage too.
	const Entity ada = engine::scene::AddPlayer(store, "Ada", true);
	REQUIRE(ada != engine::ecs::NULL_ENTITY);
	const Entity gear = store.FindFirstChild(ada, engine::scene::STARTER_GEAR_NAME);
	REQUIRE(store.FindFirstChild(gear, "Torch") != engine::ecs::NULL_ENTITY);
	CHECK(runtime->UpdateScripts() == 0);

	// Spawning refills the Backpack from StarterGear, and both copies start.
	REQUIRE(engine::scene::LoadCharacter(store, ada) != engine::ecs::NULL_ENTITY);
	const Entity backpack = store.FindFirstChild(ada, engine::scene::BACKPACK_NAME);
	const Entity held = store.FindFirstChild(backpack, "Torch");
	REQUIRE(held != engine::ecs::NULL_ENTITY);
	CHECK(runtime->UpdateScripts() == 2);
	INFO(runtime->LastError());
	CHECK(Counter(store, "ServerRuns") == 1.0);
	CHECK(ClientCount(store, false) == 1.0);

	beat();
	beat();
	CHECK(Counter(store, "ServerBeats") == 2.0);
	CHECK(ClientCount(store, true) == 2.0);

	// Out of the tool into Workspace: a LocalScript runs nowhere there, even on
	// a host that is also a server, and stopping it releases its connection.
	const Entity client = store.FindFirstChild(held, "Client");
	REQUIRE(client != engine::ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(client, engine::scene::WorkspaceOf(store)));
	beat();
	beat();
	CHECK(Counter(store, "ServerBeats") == 4.0);
	CHECK(ClientCount(store, true) == 2.0);

	// Into the player's PlayerScripts: it starts again from the top, once.
	REQUIRE(store.SetParent(client, store.FindFirstChild(ada, engine::scene::PLAYER_SCRIPTS_NAME)));
	CHECK(runtime->UpdateScripts() == 1);
	CHECK(ClientCount(store, false) == 2.0);
	beat();
	CHECK(ClientCount(store, true) == 3.0);

	// A respawn empties and refills the Backpack: the old Script stops, its
	// fresh copy and the fresh LocalScript start, and the moved LocalScript in
	// PlayerScripts keeps running. One server connection per beat, not two.
	REQUIRE(engine::scene::LoadCharacter(store, ada) != engine::ecs::NULL_ENTITY);
	CHECK_FALSE(store.Alive(held));
	CHECK(runtime->UpdateScripts() == 2);
	CHECK(Counter(store, "ServerRuns") == 2.0);
	CHECK(ClientCount(store, false) == 3.0);
	beat();
	CHECK(Counter(store, "ServerBeats") == 6.0);
	CHECK(ClientCount(store, true) == 5.0);

	// A second player's Backpack runs its Script here, the authority; its
	// LocalScript belongs to a player this host is not looking through.
	const Entity grace = engine::scene::AddPlayer(store, "Grace", false);
	REQUIRE(grace != engine::ecs::NULL_ENTITY);
	REQUIRE(engine::scene::LoadCharacter(store, grace) != engine::ecs::NULL_ENTITY);
	CHECK(runtime->UpdateScripts() == 1);
	CHECK(Counter(store, "ServerRuns") == 3.0);
	CHECK(ClientCount(store, false) == 3.0);

	// Disabled, the moved LocalScript stops; enabled, it starts once more.
	store.Set(client, engine::script::Disabled{});
	beat();
	CHECK(ClientCount(store, true) == 6.0);
	store.Remove<engine::script::Disabled>(client);
	CHECK(runtime->UpdateScripts() == 1);
	CHECK(ClientCount(store, false) == 4.0);
	CHECK(runtime->LastError().empty());
}
