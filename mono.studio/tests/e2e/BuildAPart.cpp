// Somebody builds a part in an empty place and walks the history back and
// forward: insert it, query it from the command bar, duplicate it, delete the
// copy, then undo every step and redo every step. Each step checks what the
// place holds, what is selected, whether the game is marked modified, and what
// the Edit menu says undo would reverse.

#include "EditorDriver.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("studio.e2e.build-a-part")
TEST_TIER("e2e")
TEST_DEPENDS("studio.commands")
TEST_DEPENDS("studio.tools")
TEST_DEPENDS("engine.scene.part")

using editordriver::CountInWorkspace;
using editordriver::InWorkspace;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using studio::ToolsProbe;

TEST_CASE("building a part and walking its history back and forward", "[studio][commands][e2e]") {
	editordriver::TemporaryRoot root("studio-e2e-build-a-part");
	studio::Editor editor;
	const auto world = ToolsProbe::PlaceOpenEmpty(editor);
	CHECK_FALSE(ToolsProbe::PlaceCanUndo(editor));
	CHECK_FALSE(ToolsProbe::PlaceModified(editor));

	// Insert Object with nothing selected lands in Workspace, selected.
	const Entity part = ToolsProbe::PlaceInsertPart(editor, world);
	REQUIRE(part != NULL_ENTITY);
	CHECK(InWorkspace(editor, world, "Part") == part);
	REQUIRE(ToolsProbe::PlaceSelection(editor).size() == 1);
	CHECK(ToolsProbe::PlaceSelection(editor).front() == part);
	CHECK(ToolsProbe::PlaceModified(editor));
	CHECK(ToolsProbe::PlaceNextUndo(editor) == "Insert Part");

	// A command bar query is not an edit and leaves the history alone.
	REQUIRE(ToolsProbe::PlaceCommand(editor, "print(workspace.Part.Name)"));
	CHECK(ToolsProbe::PlaceNextUndo(editor) == "Insert Part");

	// Duplicate selects the copy.
	ToolsProbe::PlaceSelect(editor, world, InWorkspace(editor, world, "Part"));
	ToolsProbe::PlaceDuplicate(editor);
	CHECK(CountInWorkspace(editor, world, "Part") == 2);
	REQUIRE(ToolsProbe::PlaceSelection(editor).size() == 1);
	const Entity copy = ToolsProbe::PlaceSelection(editor).front();
	CHECK(copy != InWorkspace(editor, world, "Part"));
	CHECK(ToolsProbe::PlaceNextUndo(editor) == "Duplicate Part");

	// Delete takes only the selected copy.
	ToolsProbe::PlaceDelete(editor);
	CHECK(CountInWorkspace(editor, world, "Part") == 1);
	CHECK(ToolsProbe::PlaceSelection(editor).empty());
	CHECK(ToolsProbe::PlaceNextUndo(editor) == "Delete Part");

	// Undo walks back: the copy returns, then leaves, then the part itself
	// goes. Undo clears the selection rather than guess at a handle the
	// rebuild replaced.
	ToolsProbe::PlaceUndo(editor);
	CHECK(CountInWorkspace(editor, world, "Part") == 2);
	CHECK(ToolsProbe::PlaceSelection(editor).empty());
	ToolsProbe::PlaceUndo(editor);
	CHECK(CountInWorkspace(editor, world, "Part") == 1);
	ToolsProbe::PlaceUndo(editor);
	CHECK(InWorkspace(editor, world, "Part") == NULL_ENTITY);
	CHECK_FALSE(ToolsProbe::PlaceCanUndo(editor));
	REQUIRE(ToolsProbe::PlaceCanRedo(editor));

	// Redo walks forward to the same place.
	ToolsProbe::PlaceRedo(editor);
	CHECK(CountInWorkspace(editor, world, "Part") == 1);
	ToolsProbe::PlaceRedo(editor);
	CHECK(CountInWorkspace(editor, world, "Part") == 2);
	ToolsProbe::PlaceRedo(editor);
	CHECK(CountInWorkspace(editor, world, "Part") == 1);
	CHECK_FALSE(ToolsProbe::PlaceCanRedo(editor));

	// A new edit after an undo drops the branch that was undone.
	ToolsProbe::PlaceUndo(editor);
	REQUIRE(ToolsProbe::PlaceCanRedo(editor));
	ToolsProbe::PlaceInsertPart(editor, world);
	CHECK_FALSE(ToolsProbe::PlaceCanRedo(editor));
	CHECK(CountInWorkspace(editor, world, "Part") == 3);
}
