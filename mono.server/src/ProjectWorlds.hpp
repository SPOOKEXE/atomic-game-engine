#pragma once

// Reading the worlds of a hosted project, for the two callers that need them:
// the server that runs them, and a host that has to say which game it holds
// before a driver lets it in.

#include <engine/game/Game.hpp>
#include <engine/game/Project.hpp>
#include <engine/world/Universe.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace server {
	// Whether `--game` names a project that declares its own worlds, rather
	// than one scene script or nothing.
	bool IsProject(const std::filesystem::path &path);

	// Opens a project and loads every world it declares.
	//
	// @param universe  Where the worlds go. It should hold none.
	// @param path      What `--game` was given.
	// @param[out] info What the project says about itself.
	// @return The open project, which owns any temporary extraction its worlds
	//         came from, or nothing. The reason is logged.
	std::optional<engine::game::OpenedProject> LoadProjectWorlds(
		engine::world::Universe &universe, const std::filesystem::path &path, engine::game::GameInfo &info
	);

	// Every local world of a universe as the document that builds it, by name.
	//
	// @return The documents, or nothing when a world cannot be written. The
	//         reason is logged.
	std::optional<std::map<std::string, std::string>> WorldDocuments(engine::world::Universe &universe);

	// Names the game a process would run, so two that loaded different ones can
	// tell. Two processes of one engine version agree exactly when they would
	// build the same worlds.
	//
	// @param documents What `WorldDocuments` gave for a project.
	// @param split     How one of them is split, or empty.
	std::string IdentityOf(const std::map<std::string, std::string> &documents, std::string_view split = {});

	// The same for a scene script, or for the default scene.
	//
	// @param script   The script, or empty for the default scene.
	// @param entities How many parts the default scene is built with.
	// @return The identity, or nothing when the script cannot be read.
	std::optional<std::string> IdentityOfScene(const std::filesystem::path &script, uint32_t entities);
}
