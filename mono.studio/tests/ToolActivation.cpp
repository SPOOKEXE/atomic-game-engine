#include <engine/ecs/Attributes.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <memory>
#include <string>
#include <studio/PlayLink.hpp>

TEST_SUITE_ID("studio.tool_activation")
TEST_DEPENDS("engine.scene.tool_activation")

using namespace engine;

TEST_CASE("Studio play carries a held tool's use from the replica to the authority", "[studio][tools]") {
	parallel::Jobs::Start(1);
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	(void)script::ScriptClass();
	world::Universe worlds;
	world::WorldSettings settings;
	settings.Name = core::Name("tools.studio");
	settings.TickRate = 60;
	const world::WorldId authority = worlds.Create(settings);
	std::shared_ptr<script::Runtime> runtime;
	worlds.Enter(authority, [&](ecs::Store &store, ecs::Scheduler &systems) {
		scene::InstallServices(store);
		const std::string path = "studio-tools.luau";
		const auto server = script::MakeScript(store, path, "Counter");
		REQUIRE(store.SetParent(server, store.FindFirstRoot("ServerScriptService")));
		script::SourceCache sources;
		sources.Set(
			core::Name(path),
			"local sword = Instance.new('Tool')\n"
			"sword.Name = 'Sword'\n"
			"sword.Parent = game:GetService('StarterPack')\n"
			"local heard = ''\n"
			"game:GetService('RunService').Heartbeat:Connect(function()\n"
			"	for _, player in game:GetService('Players'):GetPlayers() do\n"
			"		local tool = player.Backpack:FindFirstChild('Sword')\n"
			"		if tool and player.Character then\n"
			"			tool.Parent = player.Character\n"
			"			tool.Activated:Connect(function() heard ..= 'down;' "
			"workspace:SetAttribute('Heard', heard) end)\n"
			"			tool.Deactivated:Connect(function() heard ..= 'up;' "
			"workspace:SetAttribute('Heard', heard) end)\n"
			"		end\n"
			"	end\n"
			"end)\n"
		);
		store.SetResource(sources);
		script::SourceMirror mirror;
		script::MirrorSourcePrograms(store, mirror);
		script::RuntimeLimits limits;
		limits.Role = {.Server = true, .Client = false, .Studio = true};
		std::string failure;
		runtime = game::StartWorldScripts(store, systems, limits, failure);
		INFO(failure);
		REQUIRE(runtime != nullptr);
	});

	studio::PlayLink link;
	std::string failure;
	REQUIRE(link.Start(worlds, authority, 60, failure, "first"));
	std::array<studio::PlayLink *, 1> stepped{&link};
	const auto run = [&](int ticks) {
		for (int tick = 0; tick < ticks; ++tick) {
			studio::PlayLink::StepMany(worlds, stepped, [&](world::WorldId world) {
				return world == authority ? runtime.get() : nullptr;
			});
			worlds.Tick(1.0f / 60.0f);
		}
	};
	run(80);

	// The player clicks in the replica, where the tool is already in hand.
	worlds.Enter(link.ReplicaWorld(), [&](ecs::Store &store) {
		REQUIRE(scene::ClickedTool(store) != ecs::NULL_ENTITY);
		scene::PressTool(store);
		scene::ReleaseTool(store);
	});
	run(10);

	worlds.Enter(authority, [&](ecs::Store &store) {
		INFO(runtime->LastError());
		ecs::AttributeValue heard;
		REQUIRE(ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name("Heard"), heard));
		CHECK(heard.String == "down;up;");
	});

	link.Stop(worlds);
	worlds.Enter(authority, [&](ecs::Store &) { runtime.reset(); });
	(void)worlds.Destroy(authority);
	parallel::Jobs::Stop();
}
