// Somebody edits a place, saves it, keeps editing, then reopens the file: the
// reopened place is what was saved and not what was typed afterwards. Along
// the way it checks the modified marker, the adopted path, the undo history a
// reopen leaves, a second save over the first, and that a missing or
// unreadable file leaves the open place alone.

#include "EditorDriver.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

TEST_SUITE_ID("studio.e2e.save-and-reload")
TEST_TIER("e2e")
TEST_DEPENDS("studio.tools")
TEST_DEPENDS("engine.game.roundtrip")
TEST_DEPENDS("engine.scene.part")

using editordriver::InWorkspace;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using studio::ToolsProbe;

namespace {
	float TransparencyOf(studio::Editor &editor, engine::world::WorldId world, const std::string &name) {
		float value = -1.0f;
		const Entity instance = InWorkspace(editor, world, name);
		REQUIRE(instance != NULL_ENTITY);
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			REQUIRE(store.GetProperty(instance, engine::core::Name("Transparency"), &value, sizeof(value)));
		});
		return value;
	}
}

TEST_CASE("editing, saving and reopening a place", "[studio][e2e]") {
	editordriver::TemporaryRoot root("studio-e2e-save-and-reload");
	const std::filesystem::path path = root.Root / "place.agame";
	studio::Editor editor;
	auto world = ToolsProbe::PlaceOpenEmpty(editor);

	// Build: a part, renamed and made see-through from the command bar.
	REQUIRE(ToolsProbe::PlaceInsertPart(editor, world) != NULL_ENTITY);
	REQUIRE(ToolsProbe::PlaceCommand(editor, "workspace.Part.Name = 'Crate'"));
	REQUIRE(ToolsProbe::PlaceCommand(editor, "workspace.Crate.Transparency = 0.25"));
	REQUIRE(ToolsProbe::PlaceModified(editor));

	// Save adopts the path and clears the marker.
	REQUIRE(ToolsProbe::PlaceSave(editor, path));
	CHECK(std::filesystem::exists(path));
	CHECK(ToolsProbe::PlacePath(editor) == path);
	CHECK_FALSE(ToolsProbe::PlaceModified(editor));

	// Keep editing after the save.
	REQUIRE(ToolsProbe::PlaceInsertPart(editor, world) != NULL_ENTITY);
	CHECK(ToolsProbe::PlaceModified(editor));

	// Reopen: what was saved comes back, the later insert does not, and the
	// history starts empty because the old one described other handles.
	REQUIRE(ToolsProbe::PlaceOpen(editor, path));
	world = ToolsProbe::PlaceActive(editor);
	REQUIRE(world.IsValid());
	CHECK(InWorkspace(editor, world, "Crate") != NULL_ENTITY);
	CHECK(InWorkspace(editor, world, "Part") == NULL_ENTITY);
	// 0.25 is exact in a float, so the value survives the file bit for bit.
	CHECK(TransparencyOf(editor, world, "Crate") == 0.25f);
	CHECK_FALSE(ToolsProbe::PlaceModified(editor));
	CHECK_FALSE(ToolsProbe::PlaceCanUndo(editor));
	CHECK(ToolsProbe::PlacePath(editor) == path);

	// A second save over the first is what the next open reads.
	REQUIRE(ToolsProbe::PlaceCommand(editor, "workspace.Crate.Transparency = 0.5"));
	REQUIRE(ToolsProbe::PlaceSave(editor, path));
	REQUIRE(ToolsProbe::PlaceOpen(editor, path));
	world = ToolsProbe::PlaceActive(editor);
	CHECK(TransparencyOf(editor, world, "Crate") == 0.5f);

	// A missing file and a malformed one are refused and the place stays.
	REQUIRE(ToolsProbe::PlaceInsertPart(editor, world) != NULL_ENTITY);
	CHECK_FALSE(ToolsProbe::PlaceOpen(editor, root.Root / "missing.agame"));
	std::ofstream(root.Root / "broken.agame") << "not a game";
	CHECK_FALSE(ToolsProbe::PlaceOpen(editor, root.Root / "broken.agame"));
	CHECK(ToolsProbe::PlaceActive(editor) == world);
	CHECK(InWorkspace(editor, world, "Part") != NULL_ENTITY);
	CHECK(ToolsProbe::PlaceModified(editor));
	CHECK(ToolsProbe::PlacePath(editor) == path);
}
