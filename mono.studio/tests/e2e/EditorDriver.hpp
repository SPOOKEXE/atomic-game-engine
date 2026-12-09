// Drives a headless `studio::Editor` through the actions a person takes in a
// place: insert, duplicate, delete, undo, redo, the command bar, save and open.
// Shared by the Studio e2e suites. The `Place` prefix keeps these members apart
// from the other `ToolsProbe` members the unit suites define.

#pragma once

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <system_error>
#include <vector>

namespace studio {
	struct ToolsProbe {
		// Replaces the editor's universe with one empty place, active and
		// clean, with an undo log, the way a fresh game opens.
		static engine::world::WorldId PlaceOpenEmpty(Editor &editor) {
			engine::scene::RegisterSceneClasses();
			editor.Universe = std::make_unique<engine::world::Universe>();
			engine::world::WorldSettings settings;
			settings.Name = engine::core::Name("Place");
			const engine::world::WorldId world = editor.Universe->Create(settings);
			editor.Universe->Enter(world, [](engine::ecs::Store &store) {
				engine::scene::InstallServices(store);
			});
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.Modified = false;
			return world;
		}
		static engine::ecs::Entity PlaceInsertPart(Editor &editor, engine::world::WorldId world) {
			return editor.InsertInstance(world, engine::scene::PartClass(), engine::ecs::NULL_ENTITY);
		}
		static void PlaceSelect(Editor &editor, engine::world::WorldId world, engine::ecs::Entity instance) {
			editor.SelectionWorld = world;
			editor.Selection = {instance};
		}
		static const std::vector<engine::ecs::Entity> &PlaceSelection(const Editor &editor) {
			return editor.Selection;
		}
		static void PlaceDuplicate(Editor &editor) {
			editor.DuplicateSelection();
		}
		static void PlaceDelete(Editor &editor) {
			editor.DeleteSelection();
		}
		static void PlaceUndo(Editor &editor) {
			editor.UndoEdit();
		}
		static void PlaceRedo(Editor &editor) {
			editor.RedoEdit();
		}
		static bool PlaceCanUndo(const Editor &editor) {
			return editor.Commands->CanUndo();
		}
		static bool PlaceCanRedo(const Editor &editor) {
			return editor.Commands->CanRedo();
		}
		static std::string PlaceNextUndo(const Editor &editor) {
			return std::string(editor.Commands->NextUndo());
		}
		static bool PlaceCommand(Editor &editor, const std::string &source) {
			return editor.RunCommand(source);
		}
		static bool PlaceModified(const Editor &editor) {
			return editor.Modified;
		}
		static bool PlaceSave(Editor &editor, const std::filesystem::path &path) {
			return editor.SaveGame(path);
		}
		static bool PlaceOpen(Editor &editor, const std::filesystem::path &path) {
			return editor.OpenGame(path);
		}
		static const std::filesystem::path &PlacePath(const Editor &editor) {
			return editor.GamePath;
		}
		static engine::world::WorldId PlaceActive(const Editor &editor) {
			return editor.Active;
		}
	};
}

namespace editordriver {
	// A config root of its own, removed afterwards, so a save cannot touch the
	// preferences or recent list of whoever runs the suite.
	struct TemporaryRoot {
		std::filesystem::path Root;

		explicit TemporaryRoot(const std::string &name) {
			const auto base = std::filesystem::temp_directory_path();
			for (size_t index = 0;; ++index) {
				Root = base / (name + "-" + std::to_string(index));
				if (std::filesystem::create_directory(Root)) break;
			}
			studio::SetConfigRoot(Root);
		}

		~TemporaryRoot() {
			std::error_code error;
			std::filesystem::remove_all(Root, error);
		}

		TemporaryRoot(const TemporaryRoot &) = delete;
		TemporaryRoot &operator=(const TemporaryRoot &) = delete;
	};

	// The first instance named `name` directly under Workspace, or null.
	inline engine::ecs::Entity
	InWorkspace(studio::Editor &editor, engine::world::WorldId world, const std::string &name) {
		engine::ecs::Entity found = engine::ecs::NULL_ENTITY;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			found = store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
		});
		return found;
	}

	// How many instances named `name` sit directly under Workspace.
	inline size_t
	CountInWorkspace(studio::Editor &editor, engine::world::WorldId world, const std::string &name) {
		size_t count = 0;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			store.EachChild(engine::scene::WorkspaceOf(store), [&](engine::ecs::Entity child) {
				if (store.InstanceNameOf(child) == engine::core::Name(name)) count++;
			});
		});
		return count;
	}
}
