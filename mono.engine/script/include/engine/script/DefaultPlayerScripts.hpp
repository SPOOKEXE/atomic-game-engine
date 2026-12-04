#pragma once

// The engine's default player scripts: `PlayerModule` and its loader.
//
// The Luau files live in `mono.engine/script/defaults/StarterPlayerScripts`,
// laid out as the instance tree they become (`init.luau` is its folder,
// `X.client.luau` is a `LocalScript`), and are embedded into the binary at
// build time by `mono.build/EmbedScripts.cmake`. `InstallDefaultPlayerScripts`
// turns them into ordinary saved, replicated, editable instances under
// `StarterPlayer.StarterPlayerScripts`.
//
// @tier L9 · shared
// @since v0.26

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <span>
#include <string_view>

namespace engine::script {

	// One shipped script file: its path relative to the defaults folder and
	// its text.
	struct EmbeddedScriptFile {
		std::string_view File;
		std::string_view Source;
	};

	// Every file under `defaults/StarterPlayerScripts`, sorted by path. Defined
	// in a source the build generates.
	std::span<const EmbeddedScriptFile> DefaultPlayerScriptFiles();

	// The source-key prefix that marks an engine default script.
	//
	// **The marker is the key, not a component.** Every program the engine
	// ships is stored in `SourceCache` under a key starting with this
	// (`engine/PlayerModule/...`, `engine/DefaultChat.luau`), the key survives
	// save, load, clone and editing in place, and a place cannot reach that
	// namespace by loading a file from disk.
	inline constexpr std::string_view ENGINE_SOURCE_PREFIX = "engine/";

	// Where the default player scripts' sources are keyed: this, then the
	// instance path under `StarterPlayerScripts`, then `.luau`.
	inline constexpr std::string_view DEFAULT_PLAYER_SOURCE_PREFIX = "engine/PlayerModule/";

	// The module `InstallDefaultPlayerScripts` looks for and creates.
	inline constexpr std::string_view PLAYER_MODULE_NAME = "PlayerModule";

	// Whether `instance` runs or holds an engine default program, by its active
	// source key (`ENGINE_SOURCE_PREFIX`). `game::StartWorldScripts` leaves
	// these out of the one-language check and runs them in a Luau companion
	// runtime when the world's language is JavaScript.
	//
	// @param store    The world.
	// @param instance A script or module.
	// @return True for an engine default.
	bool IsEngineDefaultScript(const ecs::Store &store, ecs::Entity instance);

	// Adds the default `PlayerModule` tree to `StarterPlayer.StarterPlayerScripts`.
	//
	// Does nothing when `StarterPlayer.LoadDefaultPlayerScripts` is false, when
	// `StarterPlayerScripts` already has a child named `PlayerModule`, or in a
	// replica (its authority installs them). Otherwise creates the tree, writes
	// each source into `SourceCache` unless the place already carries that key,
	// and points `StarterPlayer.CharacterController` at the installed
	// `PlayerModule.CharacterController` when it is null. A top-level instance
	// whose name is already taken (a place's own `PlayerScriptsLoader`) is left
	// alone. Idempotent: hosts call it wherever a world is created or loaded.
	//
	// @param store The world, with `scene::InstallServices` already run.
	// @return The installed `PlayerModule`, or null when nothing was installed.
	ecs::Entity InstallDefaultPlayerScripts(ecs::Store &store);
}
