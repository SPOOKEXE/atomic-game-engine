// `Tool.Activated`, `Tool.Deactivated`, `Tool:Activate()` and
// `Tool:Deactivate()`, from both languages.

#include "e2e/ScriptWorld.hpp"

#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("engine.scripthost.tool_activation")
TEST_DEPENDS("engine.scene.tool_activation")

using namespace engine;
using namespace engine::scripthost::e2e;

namespace {
	struct World {
		ecs::Store Store{"script.tool_activation"};
		ecs::Entity Player;
		ecs::Entity Sword;

		World() {
			scene::RegisterSceneClasses();
			scene::InstallServices(Store);
			Player = scene::AddPlayer(Store, "me", true, 3);
			const ecs::Entity body = scene::LoadCharacter(Store, Player);
			REQUIRE(body != ecs::NULL_ENTITY);
			Sword = Store.CreateInstance(scene::ToolClass(), "Sword");
			REQUIRE(scene::EquipTool(Store, body, Sword));
			// Scripts find it as a child of the character, which is in Workspace.
			Store.SetInstanceName(body, "Body");
		}
	};
}

TEST_CASE("a script hears a held tool used and uses it itself in both languages", "[script][tools]") {
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		World world;
		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfBoth();
		const auto runtime = script::MakeRuntime(world.Store, language, limits);
		const bool luau = language == script::Language::Luau;

		MustRunNoted(
			*runtime,
			language,
			luau ? R"(
local tool = workspace.Body.Sword
tool.Activated:Connect(function(...)
	assert(select('#', ...) == 0)
	note('down')
end)
tool.Deactivated:Connect(function() note('up') end)
assert(tool.Enabled and not tool.ManualActivationOnly)
assert(not pcall(function() workspace.Body:Activate() end))
)"
				 : R"(
const tool = workspace.FindFirstChild('Body').FindFirstChild('Sword');
tool.Activated.Connect((...args) => {
	if (args.length !== 0) throw new Error('arguments');
	note('down');
});
tool.Deactivated.Connect(() => note('up'));
if (!tool.Enabled || tool.ManualActivationOnly) throw new Error('defaults');
let refused = false;
try { workspace.FindFirstChild('Body').Activate(); } catch (error) { refused = true; }
if (!refused) throw new Error('a model activated');
)"
		);

		// The mouse, which is what the hosts call.
		scene::PressTool(world.Store);
		scene::ReleaseTool(world.Store);
		Beat(world.Store, *runtime);
		CHECK(Log(world.Store) == "down;up;");

		MustRun(
			*runtime,
			luau ? "workspace.Body.Sword:Activate() workspace.Body.Sword:Deactivate()"
				 : "workspace.FindFirstChild('Body').FindFirstChild('Sword').Activate();"
				   "workspace.FindFirstChild('Body').FindFirstChild('Sword').Deactivate();"
		);
		Beat(world.Store, *runtime);
		CHECK(Log(world.Store) == "down;up;down;up;");

		MustRun(
			*runtime,
			luau ? "local tool = workspace.Body.Sword tool.Enabled = false tool:Activate()"
				 : "workspace.FindFirstChild('Body').FindFirstChild('Sword').Enabled = false;"
				   "workspace.FindFirstChild('Body').FindFirstChild('Sword').Activate();"
		);
		scene::PressTool(world.Store);
		Beat(world.Store, *runtime);
		CHECK(Log(world.Store) == "down;up;down;up;");
	}
}

TEST_CASE("a client script's Activate is heard there and queued for the server", "[script][tools]") {
	World world;
	world.Store.SetAdoptOnly(true);
	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfClient();
	const auto runtime = script::MakeRuntime(world.Store, script::Language::Luau, limits);
	MustRun(*runtime, R"(
local tool = workspace.Body.Sword
local heard = 0
tool.Activated:Connect(function() heard += 1 end)
tool.Deactivated:Connect(function() assert(heard == 1) heard += 1 end)
tool:Activate()
tool:Deactivate()
)");
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	const auto sent = scene::TakeToolActivationOutbox(world.Store);
	REQUIRE(sent.size() == 2);
	CHECK(sent[0].Tool == world.Sword);
	CHECK(sent[0].Active);
	CHECK_FALSE(sent[1].Active);
	MustRun(*runtime, "assert(not pcall(function() workspace:Deactivate() end))");
}
