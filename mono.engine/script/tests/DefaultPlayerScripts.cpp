#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.script.defaultplayerscripts")

using namespace engine;

namespace default_player_scripts_test {
	ecs::Entity StarterPlayerScripts(const ecs::Store &store) {
		return scene::ServiceUnder(
			store, scene::StarterPlayerOf(store), ecs::Classes::Find(core::Name("StarterPlayerScripts"))
		);
	}

	const scene::StarterPlayerComponent &Settings(const ecs::Store &store) {
		const auto *settings = store.Get<scene::StarterPlayerComponent>(scene::StarterPlayerOf(store));
		REQUIRE(settings != nullptr);
		return *settings;
	}

	// A script with its program in the cache, parented under `parent`.
	ecs::Entity AddScript(ecs::Store &store, ecs::Entity parent, std::string_view name, bool local) {
		const std::string path = "tests/" + std::string(name) + ".luau";
		store.ResourceMutable<script::SourceCache>()->Set(core::Name(path), "-- test");
		const ecs::Entity instance = script::MakeScript(store, path, name, local);
		REQUIRE(instance != ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(instance, parent));
		return instance;
	}

	size_t ChildCount(const ecs::Store &store, ecs::Entity parent) {
		size_t count = 0;
		store.EachChild(parent, [&](ecs::Entity) { ++count; });
		return count;
	}

	bool Selected(const std::vector<ecs::Entity> &scripts, ecs::Entity instance) {
		return std::find(scripts.begin(), scripts.end(), instance) != scripts.end();
	}
}

TEST_CASE("a new world gets PlayerModule and the CharacterController reference", "[script][defaults]") {
	using namespace default_player_scripts_test;
	scene::RegisterSceneClasses();
	script::RegisterScriptComponents();
	ecs::Store store("defaults");
	scene::InstallServices(store);
	CHECK(Settings(store).LoadDefaultPlayerScripts);

	const ecs::Entity module = script::InstallDefaultPlayerScripts(store);
	REQUIRE(module != ecs::NULL_ENTITY);
	const ecs::Entity scripts = StarterPlayerScripts(store);
	CHECK(store.ParentOf(module) == scripts);
	CHECK(store.IsA(module, script::ModuleScriptClass()));
	const ecs::Entity loader = store.FindFirstChild(scripts, "PlayerScriptsLoader");
	REQUIRE(loader != ecs::NULL_ENTITY);
	CHECK(store.IsA(loader, script::LocalScriptClass()));
	for (const char *name : {"CameraController", "ControlModule", "AnimationGraph", "Animations"})
		CHECK(store.IsA(store.FindFirstChild(module, name), script::ModuleScriptClass()));
	const ecs::Entity controller = store.FindFirstChild(module, "CharacterController");
	for (const char *name : {"Motor", "States", "Animate"})
		CHECK(store.IsA(store.FindFirstChild(controller, name), script::ModuleScriptClass()));
	CHECK(Settings(store).CharacterController == controller);

	// Sources are keyed under the engine prefix, which marks them as defaults.
	const core::Name key = script::ActiveSourceOf(store, controller);
	CHECK(key.Text() == "engine/PlayerModule/PlayerModule/CharacterController.luau");
	const std::string *source = store.Resource<script::SourceCache>()->Find(key);
	REQUIRE(source != nullptr);
	CHECK(source->find("Step") != std::string::npos);
	CHECK(script::IsEngineDefaultScript(store, loader));

	// Idempotent: a second call finds the module and adds nothing.
	const size_t children = ChildCount(store, scripts);
	CHECK(script::InstallDefaultPlayerScripts(store) == ecs::NULL_ENTITY);
	CHECK(ChildCount(store, scripts) == children);
}

TEST_CASE("LoadDefaultPlayerScripts false installs nothing", "[script][defaults]") {
	using namespace default_player_scripts_test;
	scene::RegisterSceneClasses();
	script::RegisterScriptComponents();
	ecs::Store store("defaults off");
	scene::InstallServices(store);
	scene::StarterPlayerComponent off = Settings(store);
	off.LoadDefaultPlayerScripts = false;
	store.Set(scene::StarterPlayerOf(store), off);

	CHECK(script::InstallDefaultPlayerScripts(store) == ecs::NULL_ENTITY);
	CHECK(ChildCount(store, StarterPlayerScripts(store)) == 0);
	CHECK(Settings(store).CharacterController == ecs::NULL_ENTITY);
}

TEST_CASE("a place's own PlayerModule and sources are left alone", "[script][defaults]") {
	using namespace default_player_scripts_test;
	scene::RegisterSceneClasses();
	script::RegisterScriptComponents();
	ecs::Store store("defaults kept");
	scene::InstallServices(store);
	store.SetResource(script::SourceCache{});

	SECTION("an existing PlayerModule blocks the whole install") {
		const ecs::Entity own = script::MakeModule(store, "mine/PlayerModule.luau", "PlayerModule");
		REQUIRE(store.SetParent(own, StarterPlayerScripts(store)));
		CHECK(script::InstallDefaultPlayerScripts(store) == ecs::NULL_ENTITY);
		CHECK(ChildCount(store, StarterPlayerScripts(store)) == 1);
		CHECK(Settings(store).CharacterController == ecs::NULL_ENTITY);
	}
	SECTION("a source the place carries is not overwritten") {
		const core::Name key("engine/PlayerModule/PlayerModule/CharacterController/Motor.luau");
		store.ResourceMutable<script::SourceCache>()->Set(key, "return { Step = function() end }");
		REQUIRE(script::InstallDefaultPlayerScripts(store) != ecs::NULL_ENTITY);
		CHECK(*store.Resource<script::SourceCache>()->Find(key) == "return { Step = function() end }");
	}
}

TEST_CASE(
	"template scripts do not run and a character LocalScript runs for its owner only", "[script][defaults]"
) {
	using namespace default_player_scripts_test;
	scene::RegisterSceneClasses();
	script::RegisterScriptComponents();
	ecs::Store store("selection");
	scene::InstallServices(store);
	store.SetResource(script::SourceCache{});
	const ecs::Entity starterPlayer = scene::StarterPlayerOf(store);
	const ecs::Entity characterScripts =
		scene::ServiceUnder(store, starterPlayer, ecs::Classes::Find(core::Name("StarterCharacterScripts")));
	const ecs::Entity starterGui = store.FindFirstRoot("StarterGui");

	const ecs::Entity templateServer = AddScript(store, StarterPlayerScripts(store), "TemplateServer", false);
	const ecs::Entity templateGui = AddScript(store, starterGui, "TemplateGui", false);
	const ecs::Entity characterLocal = AddScript(store, characterScripts, "CharacterLocal", true);
	const ecs::Entity playerScriptsServer = AddScript(store, StarterPlayerScripts(store), "Client", false);

	const ecs::Entity alice = scene::AddPlayer(store, "alice", true, 1);
	const ecs::Entity bob = scene::AddPlayer(store, "bob", false, 2);
	const ecs::Entity model = scene::LoadCharacter(store, alice);
	REQUIRE(model != ecs::NULL_ENTITY);
	REQUIRE(scene::PlayerOf(store, model) == alice);
	const ecs::Entity copy = store.FindFirstChild(model, "CharacterLocal");
	REQUIRE(copy != ecs::NULL_ENTITY);
	const ecs::Entity aliceScripts =
		store.FindFirstChild(store.FindFirstChild(alice, scene::PLAYER_SCRIPTS_NAME), "Client");
	REQUIRE(aliceScripts != ecs::NULL_ENTITY);

	const std::vector<ecs::Entity> host = script::ScriptsIn(store, true, true);
	for (const ecs::Entity templated : {templateServer, templateGui, characterLocal, playerScriptsServer})
		CHECK_FALSE(Selected(host, templated));
	// A `Script` in a player's `PlayerScripts` is client code.
	CHECK_FALSE(Selected(host, aliceScripts));
	// Alice is this host's local player, so her character's LocalScript runs.
	CHECK(Selected(host, copy));
	CHECK(Selected(script::ClientScriptsIn(store), copy));

	// On Bob's client it does not.
	store.SetResource(scene::LocalPlayer{bob});
	CHECK_FALSE(Selected(script::ScriptsIn(store, false, true), copy));
	CHECK_FALSE(Selected(script::ClientScriptsIn(store), copy));
}
