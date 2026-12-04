#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.game.defaultplayerscripts")
TEST_DEPENDS("engine.script.defaultplayerscripts")

using namespace engine;

namespace game_default_player_scripts_test {
	constexpr std::string_view MOTOR_KEY = "engine/PlayerModule/PlayerModule/CharacterController/Motor.luau";
	constexpr std::string_view EDITED_MOTOR = "return { Step = function(ctx) end } -- edited";

	ecs::Entity PlayerModuleOf(const ecs::Store &store) {
		const ecs::Entity scripts = scene::ServiceUnder(
			store, scene::StarterPlayerOf(store), ecs::Classes::Find(core::Name("StarterPlayerScripts"))
		);
		return store.FindFirstChild(scripts, script::PLAYER_MODULE_NAME);
	}

	// A counter in `<name>Log` under Workspace: starts and heartbeats.
	std::string Counter(std::string_view name, bool luau) {
		const std::string log = std::string(name) + "Log";
		if (luau)
			return "local log = Instance.new('Folder')\nlog.Name = '" + log +
				   "'\nlog.Parent = workspace\nlog:SetAttribute('Starts', 1)\n"
				   "game:GetService('RunService').Heartbeat:Connect(function()\n"
				   "    log:SetAttribute('Beats', (log:GetAttribute('Beats') or 0) + 1)\nend)\n";
		return "const log = Instance.new('Folder');\nlog.Name = '" + log +
			   "';\nlog.Parent = workspace;\nlog.SetAttribute('Starts', 1);\n"
			   "game.GetService('RunService').Heartbeat.Connect(function() {\n"
			   "    log.SetAttribute('Beats', (log.GetAttribute('Beats') || 0) + 1);\n});\n";
	}

	double Count(const ecs::Store &store, std::string_view name, std::string_view counter) {
		const ecs::Entity log = store.FindFirstChild(scene::WorkspaceOf(store), std::string(name) + "Log");
		ecs::AttributeValue value;
		if (log == ecs::NULL_ENTITY || !ecs::GetAttribute(store, log, core::Name(counter), value)) return 0.0;
		switch (value.Type) {
		case ecs::PropertyType::Int32:
			return value.Int32;
		case ecs::PropertyType::Int64:
			return static_cast<double>(value.Int64);
		case ecs::PropertyType::Float:
			return value.Float;
		default:
			return value.Double;
		}
	}
}

TEST_CASE("an edited PlayerModule survives save and load and is not reinstalled", "[game][defaults]") {
	using namespace game_default_player_scripts_test;
	game::RegisterGameClasses();
	world::Universe worlds;
	world::WorldSettings settings;
	settings.Name = core::Name("Defaults");
	const world::WorldId world = worlds.Create(settings);
	worlds.Enter(world, [&](ecs::Store &store) {
		scene::InstallServices(store);
		REQUIRE(script::InstallDefaultPlayerScripts(store) != ecs::NULL_ENTITY);
		store.ResourceMutable<script::SourceCache>()->Set(core::Name(MOTOR_KEY), EDITED_MOTOR);
	});

	std::string error;
	const std::string document = game::WriteWorldDocument(worlds, world, error);
	REQUIRE(error.empty());
	const world::WorldId loaded = game::ReadWorldDocument(worlds, document, core::Name("Loaded"), error);
	REQUIRE(loaded.IsValid());
	worlds.Enter(loaded, [&](ecs::Store &store) {
		scene::InstallServices(store);
		CHECK(script::InstallDefaultPlayerScripts(store) == ecs::NULL_ENTITY);
		const ecs::Entity module = PlayerModuleOf(store);
		REQUIRE(module != ecs::NULL_ENTITY);
		const ecs::Entity controller = store.FindFirstChild(module, "CharacterController");
		const auto *starter = store.Get<scene::StarterPlayerComponent>(scene::StarterPlayerOf(store));
		REQUIRE(starter != nullptr);
		CHECK(starter->LoadDefaultPlayerScripts);
		CHECK(starter->CharacterController == controller);
		const std::string *motor = store.Resource<script::SourceCache>()->Find(core::Name(MOTOR_KEY));
		REQUIRE(motor != nullptr);
		CHECK(*motor == EDITED_MOTOR);
	});
}

TEST_CASE("a JavaScript world runs the Luau defaults in a companion runtime", "[game][defaults][language]") {
	using namespace game_default_player_scripts_test;
	scene::RegisterSceneClasses();
	script::RegisterScriptComponents();
	ecs::Store store("javascript defaults");
	ecs::Scheduler scheduler;
	scene::InstallServices(store);
	store.SetResource(script::SourceCache{});
	// A loader the place already carries is kept, so this stands in for it.
	store.ResourceMutable<script::SourceCache>()->Set(
		core::Name("engine/PlayerModule/PlayerScriptsLoader.luau"), Counter("Defaults", true)
	);
	REQUIRE(script::InstallDefaultPlayerScripts(store) != ecs::NULL_ENTITY);
	store.ResourceMutable<script::SourceCache>()->Set(core::Name("game/Game.js"), Counter("Game", false));
	const ecs::Entity game = script::MakeScript(store, "game/Game.js", "Game");
	REQUIRE(store.SetParent(game, scene::WorkspaceOf(store)));
	REQUIRE(scene::AddPlayer(store, "Player", true, 1) != ecs::NULL_ENTITY);

	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfBoth();
	std::string error;
	const auto runtime = game::StartWorldScripts(store, scheduler, limits, error);
	INFO(error);
	REQUIRE(runtime != nullptr);
	CHECK(error.empty());
	CHECK(runtime->Which() == script::Language::JavaScript);
	REQUIRE(runtime->Companion() != nullptr);
	CHECK(runtime->Luau() == runtime->Companion());
	CHECK(runtime->Companion()->Which() == script::Language::Luau);
	CHECK(Count(store, "Game", "Starts") == 1);
	CHECK(Count(store, "Defaults", "Starts") == 1);

	for (int tick = 0; tick < 2; ++tick)
		scheduler.Tick(store, 1.0f / 60.0f);
	CHECK(Count(store, "Game", "Beats") == 2);
	CHECK(Count(store, "Defaults", "Beats") == 2);
}
