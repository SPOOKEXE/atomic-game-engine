// What the script editor offers, and where it decides that from.
//
// **Both halves fail silently, which is why they are reachable from here.** A
// scanner that misreads the caret offers the wrong list - and a wrong list looks
// exactly like an engine whose API does not have the thing you wanted. A list
// containing a name the VM does not have is worse: an author picks it, writes
// it, and finds out at run time in whatever scene reaches that line first.
// Neither needs a window to happen, and neither is visible in a screenshot.
//
// `engine.script.vocabulary` covers the other end of the same pipe - that the
// names handed to this file are names a VM actually installs. This covers what
// is done with them.

#include "ApiDump.hpp"
#include "CompletionChoice.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Vocabulary.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <studio/Complete.hpp>
#include <vector>

TEST_SUITE_ID("studio.complete")
TEST_DEPENDS("engine.scene.part")

using engine::ecs::Classes;
using engine::script::Language;
using engine::script::NameKind;
using engine::script::ScriptSurface;
using studio::CompleteAt;
using studio::Completion;
using studio::CompletionDomain;
using studio::CompletionKind;
using studio::CompletionQuery;
using studio::CompletionSources;
using studio::InsertableClasses;
using studio::ScanBackwards;

namespace {

	// The caret is written as `|` so that a case reads as the thing somebody
	// typed rather than as a string and a number that have to be counted apart.
	CompletionQuery Scan(const std::string &marked) {
		const size_t caret = marked.find('|');
		REQUIRE(caret != std::string::npos);

		static std::string text;
		text = marked;
		text.erase(caret, 1);
		return ScanBackwards(text, caret);
	}

	// A surface standing in for a walked VM, so these cases do not depend on
	// which globals the engine happens to install today - only on what this
	// file does with whatever it is handed.
	ScriptSurface Surface() {
		ScriptSurface surface;
		surface.Globals.push_back({"workspace", NameKind::Value, {}});
		surface.Globals.push_back({"print", NameKind::Function, {}});
		surface.Globals.push_back({"task", NameKind::Container, {"wait", "spawn", "defer"}});
		surface.InstanceMembers = {"Destroy", "FindFirstChild", "GetChildren", "Changed"};
		return surface;
	}

	std::vector<Completion> Complete(
		const std::string &marked,
		const std::vector<std::string> &children = {},
		const Language language = Language::Luau
	) {
		const size_t caret = marked.find('|');
		REQUIRE(caret != std::string::npos);

		std::string text = marked;
		text.erase(caret, 1);

		static ScriptSurface surface;
		surface = Surface();

		CompletionSources sources;
		sources.Language = language;
		sources.Surface = &surface;
		sources.Children = children;

		return CompleteAt(text, caret, sources);
	}

	std::vector<Completion> CompleteShader(const std::string &marked) {
		const size_t caret = marked.find('|');
		REQUIRE(caret != std::string::npos);

		std::string text = marked;
		text.erase(caret, 1);

		CompletionSources sources;
		sources.Domain = CompletionDomain::Shader;
		return CompleteAt(text, caret, sources);
	}

	bool Offers(const std::vector<Completion> &entries, const std::string_view wanted) {
		return std::any_of(entries.begin(), entries.end(), [wanted](const Completion &entry) {
			return entry.Text == wanted;
		});
	}

	// The dimmed hint beside one entry, which is where a narrowed list says
	// whose property it is offering.
	std::string Detail(const std::vector<Completion> &entries, const std::string_view wanted) {
		const auto hit = std::find_if(entries.begin(), entries.end(), [wanted](const Completion &entry) {
			return entry.Text == wanted;
		});
		return hit == entries.end() ? std::string("<not offered>") : hit->Detail;
	}

	struct Fixture {
		Fixture() {
			engine::scene::EnsureClassTree();
			engine::gui::RegisterGuiClasses();
		}
	};

}

namespace {

	// The hover position is marked `|` before the character it rests on, the
	// same convention `Scan` uses for the caret.
	std::string HoverAt(
		const std::string &marked,
		const std::vector<std::string> &children = {},
		const Language language = Language::Luau
	) {
		const size_t offset = marked.find('|');
		REQUIRE(offset != std::string::npos);

		std::string text = marked;
		text.erase(offset, 1);

		static ScriptSurface surface;
		surface = Surface();

		CompletionSources sources;
		sources.Language = language;
		sources.Surface = &surface;
		sources.Children = children;

		return studio::HoverText(text, offset, sources);
	}

}

TEST_CASE("the scanner reads the word, call and context under the caret", "[studio][complete]") {
	SECTION("the scanner reads what is under the caret") {
		// **The separator is kept rather than folded into a boolean**, because Luau
		// uses the two for different things - `part:Destroy()` passes the instance
		// and `part.Name` does not - so a scanner that reported "there was a
		// separator" would leave the caller unable to tell a method from a property.
		SECTION("a bare word is a prefix and nothing else") {
			const CompletionQuery query = Scan("local wor|");
			CHECK(query.Prefix == "wor");
			CHECK(query.Subject.empty());
			CHECK(query.Separator == '\0');
			CHECK_FALSE(query.InString);
		}

		SECTION("a trailing dot has a subject and an empty prefix") {
			const CompletionQuery query = Scan("part.|");
			CHECK(query.Prefix.empty());
			CHECK(query.Subject == "part");
			CHECK(query.Separator == '.');
		}

		SECTION("a colon is not a dot") {
			const CompletionQuery query = Scan("part:Des|");
			CHECK(query.Prefix == "Des");
			CHECK(query.Subject == "part");
			CHECK(query.Separator == ':');
		}

		SECTION("a chain is kept whole") {
			const CompletionQuery query = Scan("Enum.Material.Pl|");
			CHECK(query.Prefix == "Pl");
			CHECK(query.Subject == "Enum.Material");
		}

		SECTION("a caret past the end is clamped rather than read off the end") {
			const CompletionQuery query = ScanBackwards("abc", 99);
			CHECK(query.Prefix == "abc");
		}
	}

	SECTION("the scanner finds the call a string sits in") {
		SECTION("a class name argument") {
			const CompletionQuery query = Scan(R"(local p = Instance.new("Pa|)");
			CHECK(query.InString);
			CHECK(query.Prefix == "Pa");
			CHECK(query.Call == "Instance.new");
		}

		SECTION("a method call keeps its receiver") {
			const CompletionQuery query = Scan(R"(if part:IsA("Base|)");
			CHECK(query.InString);
			CHECK(query.Call == "part:IsA");
		}

		SECTION("a closed string is not a string") {
			// The case that decides whether completion works at all on a line that
			// already contains one: a quote count that did not pair up would switch
			// the popup off for the rest of the line.
			const CompletionQuery query = Scan(R"(print("hi") then wor|)");
			CHECK_FALSE(query.InString);
			CHECK(query.Prefix == "wor");
		}

		SECTION("an escaped quote does not close the string") {
			const CompletionQuery query = Scan(R"(print("a\"b|)");
			CHECK(query.InString);
		}

		SECTION("a string on a previous line does not leak into this one") {
			// Counted from the start of the line rather than the file, because one
			// apostrophe in a comment would otherwise disable everything below it.
			const CompletionQuery query = Scan("-- don't\nwor|");
			CHECK_FALSE(query.InString);
			CHECK(query.Prefix == "wor");
		}
	}

	SECTION("a word is read off any byte inside it") {
		using studio::WordAt;

		const std::string_view text = "local part = 1";

		SECTION("first byte, middle byte, last byte are one word") {
			CHECK(WordAt(text, 6) == "part");
			CHECK(WordAt(text, 8) == "part");
			CHECK(WordAt(text, 9) == "part");
		}

		SECTION("whitespace and punctuation are no word") {
			CHECK(WordAt(text, 5).empty());
			CHECK(WordAt("a.b", 1).empty());
		}

		SECTION("past the end is no word") {
			CHECK(WordAt(text, text.size()).empty());
			CHECK(WordAt(text, 999).empty());
		}
	}
}

namespace {

	// A small world: `Workspace > Map > {Door, Script}` and a `Lighting` root.
	// The script being edited is the `Script` under `Map`.
	std::vector<studio::CompletionNode> SampleTree() {
		return {
			{"Workspace", "Workspace", -1},
			{"Lighting", "Lighting", -1},
			{"Map", "Model", 0},
			{"Door", "Part", 2},
			{"Script", "Script", 2},
		};
	}

	constexpr int SAMPLE_SCRIPT = 4;

	CompletionSources TreeSources(const std::vector<studio::CompletionNode> &tree, const Language language) {
		CompletionSources sources;
		sources.Language = language;
		sources.Tree = tree;
		sources.ScriptNode = SAMPLE_SCRIPT;
		return sources;
	}

	std::vector<Completion>
	CompleteTyped(const std::string &marked, const Language language = Language::Luau) {
		const size_t caret = marked.find('|');
		REQUIRE(caret != std::string::npos);
		std::string text = marked;
		text.erase(caret, 1);

		static std::vector<studio::CompletionNode> tree;
		tree = SampleTree();
		return CompleteAt(text, caret, TreeSources(tree, language), 400);
	}

	std::optional<studio::SignatureHelp> SignatureOf(const std::string &marked) {
		const size_t caret = marked.find('|');
		REQUIRE(caret != std::string::npos);
		std::string text = marked;
		text.erase(caret, 1);

		static std::vector<studio::CompletionNode> tree;
		tree = SampleTree();
		return studio::SignatureAt(text, caret, TreeSources(tree, Language::Luau));
	}

}

TEST_CASE("completion offers what fits the caret's context", "[studio][complete]") {
	SECTION("completion selection survives a caret move to no suggestions") {
		const std::string text = "print(\"hello\")";
		const auto suggestions = CompleteAt(text, 10, CompletionSources{});
		REQUIRE(suggestions.empty());
		CHECK(studio::ClampCompletionChoice(0, suggestions.size()) == 0);
		CHECK(studio::ClampCompletionChoice(5, suggestions.size()) == 0);
		CHECK(studio::ClampCompletionChoice(5, 3) == 2);
		CHECK(studio::ClampCompletionChoice(1, 3) == 1);
		CHECK(studio::ClampCompletionChoice(-1, 3) == 0);
	}

	SECTION("a class name is offered where a class name goes") {
		const Fixture fixture;

		SECTION("Instance.new offers what can be inserted") {
			const std::vector<Completion> entries = Complete(R"(Instance.new("Pa|)");
			REQUIRE_FALSE(entries.empty());
			CHECK(Offers(entries, "Part"));

			// **The abstract bases are refused here and nowhere else.** The run time
			// would mint an `Instance` perfectly happily - `LuauInstances.cpp` looks the
			// name up and takes whatever it finds - so offering one produces a row
			// nothing knows how to draw.
			CHECK_FALSE(Offers(entries, "PVInstance"));
			CHECK_FALSE(Offers(entries, "BasePart"));

			for (const Completion &entry : entries) {
				CHECK(entry.Kind == CompletionKind::Class);
			}
		}

		SECTION("IsA offers the bases, because that is what it is for") {
			const std::vector<Completion> entries = Complete(R"(part:IsA("Base|)");
			CHECK(Offers(entries, "BasePart"));
		}

		SECTION("prose in a string is left alone") {
			// The popup must not appear over every quoted literal in the file. A
			// list of eighty class names on top of a chat message is worse than no
			// completion at all.
			CHECK(Complete(R"(print("hel|)").empty());
		}
	}

	SECTION("a dot and a colon offer different things") {
		const Fixture fixture;

		// Luau's colon passes the instance and its dot does not, so a method after
		// a dot would be a call missing its first argument.
		const std::vector<Completion> methods = Complete("part:Des|");
		CHECK(Offers(methods, "Destroy"));

		const std::vector<Completion> properties = Complete("part.Anch|");
		CHECK(Offers(properties, "Anchored"));
		CHECK_FALSE(Offers(properties, "Destroy"));
	}

	SECTION("a local declared with Instance.new resolves to its class") {
		const Fixture fixture;

		// **Read rather than inferred.** The class is written on the line, so
		// resolving it is not type inference and does not pretend to be - a local
		// from `FindFirstChild` falls back to the union, which is a longer list and
		// never a wrong one.
		const std::vector<Completion> entries = Complete("local p = Instance.new(\"Part\")\np.Anch|");
		CHECK(Offers(entries, "Anchored"));

		// **Every row says whose property it is.** A narrowed row names the class
		// it is claiming for and a union row does not name one at all, which is the
		// only thing that lets an author tell "Part has this" from "something has
		// this" - see `Complete.hpp`.
		CHECK(Detail(entries, "Anchored") == "bool on Part");
	}

	SECTION("an assignment is followed only where the class is written") {
		const Fixture fixture;

		SECTION("a clone is its receiver's class") {
			// A clone of a `Part` is a `Part` whatever else is true of the file, so
			// carrying the class across `:Clone()` is reading rather than guessing.
			const std::vector<Completion> entries =
				Complete("local part = Instance.new(\"Part\")\nlocal copy = part:Clone()\ncopy.Anch|");
			CHECK(Detail(entries, "Anchored") == "bool on Part");
		}

		SECTION("an alias carries the class it was given") {
			const std::vector<Completion> entries =
				Complete("local part = Instance.new(\"Part\")\nlocal same = part\nsame.Anch|");
			CHECK(Detail(entries, "Anchored") == "bool on Part");
		}

		SECTION("a class named in the call is read out of it") {
			const std::vector<Completion> entries =
				Complete("local hit = workspace:FindFirstChildWhichIsA(\"BasePart\")\nhit.Anch|");
			CHECK(Detail(entries, "Anchored") == "bool on BasePart");
		}

		SECTION("FindFirstChild is a child of unknown class, so the union stands") {
			// **The case that decides whether this feature is worth having.** A
			// child of a `Model` is not a `Model`, so narrowing to the receiver
			// would offer `Model`'s properties for a `Part` - a list that says
			// "this class has this" and is wrong, which an author cannot tell from
			// the truth. The union says "one of these classes has this" instead.
			const std::vector<Completion> entries =
				Complete("local m = Instance.new(\"Model\")\nlocal p = m:FindFirstChild(\"Hit\")\np.Anch|");
			CHECK(Offers(entries, "Anchored"));
			CHECK(Detail(entries, "Anchored") == "bool on some class");
		}

		SECTION("a later assignment nobody can read undoes an earlier one") {
			// The stale answer is the dangerous one: the local was a `Part` and is
			// now whatever the tree held, so the class written two lines up is no
			// longer a fact about it.
			const std::vector<Completion> entries = Complete(
				"local p = Instance.new(\"Part\")\nlocal m = Instance.new(\"Model\")\np = "
				"m:FindFirstChild(\"Hit\")\np.Anch|"
			);
			CHECK(Detail(entries, "Anchored") == "bool on some class");
		}

		SECTION("a trailing comment is not part of the expression") {
			// Both comment markers, because both languages are read by the same
			// code - and a declaration with a note beside it is the ordinary way
			// somebody writes one.
			CHECK(
				Detail(Complete("local p = Instance.new(\"Part\") -- the hitbox\np.Anch|"), "Anchored") ==
				"bool on Part"
			);
			CHECK(
				Detail(
					Complete(
						"const p = Instance.new(\"Part\"); // the hitbox\np.Anch|", {}, Language::JavaScript
					),
					"Anchored"
				) == "bool on Part"
			);
		}

		SECTION("a comparison is not an assignment") {
			const std::vector<Completion> entries =
				Complete("local p = Instance.new(\"Part\")\nif p == other then\np.Anch|");
			CHECK(Detail(entries, "Anchored") == "bool on Part");
		}

		SECTION("JavaScript is the same rule with the other accessor") {
			// The feature was asked for in both languages, and neither the shapes
			// being followed nor the class names in them are Luau's - `.Clone()`
			// and `:Clone()` are one rule.
			const std::vector<Completion> entries = Complete(
				"const part = Instance.new(\"Part\");\nconst copy = part.Clone();\ncopy.Anch|",
				{},
				Language::JavaScript
			);
			CHECK(Detail(entries, "Anchored") == "bool on Part");
		}
	}

	SECTION("a global's members come from the walk") {
		const Fixture fixture;

		const std::vector<Completion> entries = Complete("task.wa|");
		CHECK(Offers(entries, "wait"));

		// Not the instance surface: `task` is a table and has nothing to do with an
		// instance, so offering `Destroy` under it would be noise from the fallback.
		CHECK_FALSE(Offers(entries, "Destroy"));
	}

	SECTION("the tree beside a script is offered") {
		const Fixture fixture;

		// The one thing an external language server cannot know, and the reason
		// completion in this editor is worth having at all rather than deferring to
		// luau-lsp.
		const std::vector<Completion> entries = Complete("script.Parent.Hit|", {"HitBox", "Model"});
		CHECK(Offers(entries, "HitBox"));
	}

	SECTION("keywords and file identifiers fill an empty line") {
		const Fixture fixture;

		const std::vector<Completion> entries = Complete("local counter = 1\nloc|");
		CHECK(Offers(entries, "local"));

		// The word being typed is not offered back, and a word already in the file
		// is - which is what makes completion useful on somebody's own code.
		const std::vector<Completion> named = Complete("local counter = 1\ncoun|");
		CHECK(Offers(named, "counter"));
	}

	SECTION("a missing VM degrades the list rather than emptying it") {
		const Fixture fixture;

		// A runtime that could not be made must not take classes, properties and
		// keywords down with it: a popup with no engine names is a worse editor,
		// and a popup with nothing at all is a broken one.
		CompletionSources sources;
		sources.Language = Language::Luau;
		sources.Surface = nullptr;

		const std::string text = "part.Anch";
		const std::vector<Completion> entries = CompleteAt(text, text.size(), sources);
		CHECK(Offers(entries, "Anchored"));
	}

	SECTION("a shader script completes against GLSL rather than the engine VM") {
		SECTION("types, functions and fragment built-ins are offered") {
			CHECK(Offers(CompleteShader("#ver|"), "version"));
			CHECK(Offers(CompleteShader("ve|"), "vec4"));
			CHECK(Offers(CompleteShader("tex|"), "texture"));
			CHECK(Offers(CompleteShader("gl_Frag|"), "gl_FragCoord"));
		}

		SECTION("vector member access offers swizzles") {
			const std::vector<Completion> entries = CompleteShader("colour.r|");
			CHECK(Offers(entries, "r"));
			CHECK(Offers(entries, "rgb"));
			CHECK_FALSE(Offers(entries, "Anchored"));
			CHECK_FALSE(Offers(entries, "Destroy"));
		}

		SECTION("script vocabulary and scene names do not leak into a shader") {
			CHECK_FALSE(Offers(CompleteShader("loc|"), "local"));
			CHECK_FALSE(Offers(CompleteShader("work|"), "workspace"));
			CHECK_FALSE(Offers(CompleteShader("Par|"), "Part"));
		}

		SECTION("identifiers already authored in the shader remain useful") {
			CHECK(Offers(CompleteShader("vec3 surfaceColour;\nsurf|"), "surfaceColour"));
		}

		SECTION("quoted text is not code completion") {
			CHECK(CompleteShader("const charName = \"ve|\";").empty());
		}
	}

	SECTION("insertable classes exclude services and abstract bases") {
		const Fixture fixture;
		engine::ecs::Store world("complete_services");
		engine::scene::InstallServices(world);

		std::vector<std::string> names;
		for (const engine::ecs::ClassId id : InsertableClasses()) {
			names.emplace_back(Classes::Describe(id).Name.Text());
		}

		REQUIRE_FALSE(names.empty());
		CHECK(std::find(names.begin(), names.end(), "Part") != names.end());

		// **A category rather than nine names.** A world has exactly one of each
		// service, so offering one offers a second that nothing resolves.
		CHECK(std::find(names.begin(), names.end(), "Workspace") == names.end());
		CHECK(std::find(names.begin(), names.end(), "Instance") == names.end());
		CHECK(std::find(names.begin(), names.end(), "PVInstance") == names.end());
		CHECK(std::find(names.begin(), names.end(), "BasePart") == names.end());
		CHECK(std::find(names.begin(), names.end(), "WorldRoot") == names.end());
		CHECK(std::find(names.begin(), names.end(), "ValueBase") == names.end());
		CHECK(std::find(names.begin(), names.end(), "Constraint") == names.end());
		CHECK(std::find(names.begin(), names.end(), "JointInstance") == names.end());
		CHECK(std::find(names.begin(), names.end(), "GuiBase") == names.end());
		CHECK(std::find(names.begin(), names.end(), "GuiObject") == names.end());
		CHECK(std::find(names.begin(), names.end(), "GuiService") == names.end());
		CHECK(std::find(names.begin(), names.end(), "Frame") != names.end());
	}

	SECTION("the list is ranked and stable") {
		const Fixture fixture;

		const std::vector<Completion> first = Complete("part.Anch|");
		const std::vector<Completion> second = Complete("part.Anch|");

		REQUIRE_FALSE(first.empty());
		REQUIRE(first.size() == second.size());

		// Ties break by name rather than by the order the class table happened to
		// be walked in, so two runs of the same editor agree.
		for (size_t index = 0; index < first.size(); index++) {
			CHECK(first[index].Text == second[index].Text);
		}

		CHECK(std::is_sorted(first.begin(), first.end(), [](const Completion &a, const Completion &b) {
			return a.Score > b.Score || (a.Score == b.Score && a.Text < b.Text);
		}));
	}

	SECTION("a declared type reads down to the type it walks as") {
		CHECK(studio::ApiTypeKey("Part?") == "Part");
		CHECK(studio::ApiTypeKey("Instance | nil") == "Instance");
		CHECK(studio::ApiTypeKey("(Model?)") == "Model");
		CHECK(studio::ApiTypeKey("Enum.Material") == "Enum.Material");
		CHECK(studio::ApiTypeKey("(boolean, string?)").empty());
		CHECK(studio::ApiTypeKey("{ Instance }").empty());
		CHECK(studio::ApiElementType("{ Instance }") == "Instance");
		CHECK(studio::ApiElementType("{ [string]: any }").empty());
	}

	SECTION("members complete by the resolved type") {
		const Fixture fixture;

		SECTION("a datatype constructor and its value") {
			CHECK(Offers(CompleteTyped("Vector3.|"), "new"));
			CHECK(Offers(CompleteTyped("Vector3.|"), "zero"));
			const std::vector<Completion> value = CompleteTyped("local v = Vector3.new(1, 2, 3)\nv.|");
			CHECK(Offers(value, "Magnitude"));
			CHECK_FALSE(Offers(value, "Dot"));
			CHECK(Offers(CompleteTyped("local v = Vector3.new(1, 2, 3)\nv:|"), "Dot"));
		}

		SECTION("GetService answers the service's own type") {
			const std::vector<Completion> entries =
				CompleteTyped("game:GetService(\"ChangeHistoryService\"):|");
			CHECK(Offers(entries, "SetWaypoint"));
			CHECK(Offers(entries, "TryBeginRecording"));
		}

		SECTION("a method's declared return is followed") {
			CHECK(Offers(CompleteTyped("local menu = plugin:CreatePluginMenu(\"m\")\nmenu:|"), "ShowAsync"));
			CHECK(Offers(CompleteTyped("World:|"), "CreateEntity"));
			CHECK(Offers(CompleteTyped("local e = World:CreateEntity(\"e\")\ne:|"), "Destroy"));
		}

		SECTION("an annotation and a cast name the type") {
			CHECK(Detail(CompleteTyped("local p: Part = thing\np.Anch|"), "Anchored") == "bool on Part");
			CHECK(Detail(CompleteTyped("local p = thing :: Part\np.Anch|"), "Anchored") == "bool on Part");
			CHECK(
				Detail(CompleteTyped("local function f(hit: BasePart)\nhit.Anch|"), "Anchored") ==
				"bool on BasePart"
			);
		}

		SECTION("an enum item has its own members") {
			CHECK(Offers(CompleteTyped("local m = Enum.AlphaMode.Overlay\nm.|"), "Value"));
		}

		SECTION("JavaScript reaches methods with a dot") {
			const std::vector<Completion> entries =
				CompleteTyped("const v = Vector3.new(1, 2, 3);\nv.|", Language::JavaScript);
			CHECK(Offers(entries, "Dot"));
			CHECK(Offers(entries, "Magnitude"));
		}
	}

	SECTION("the edited tree resolves by instance name") {
		const Fixture fixture;

		const std::vector<Completion> siblings = CompleteTyped("script.Parent.|");
		CHECK(Offers(siblings, "Door"));
		CHECK(Detail(siblings, "Door") == "Part in the tree");

		CHECK(Detail(CompleteTyped("script.Parent.Door.Anch|"), "Anchored") == "bool on Part");
		CHECK(Offers(CompleteTyped("workspace:WaitForChild(\"Map\").|"), "Door"));
		CHECK(Offers(CompleteTyped("game.Workspace.Map.|"), "Door"));
		CHECK(Offers(CompleteTyped("local map = workspace:FindFirstChild(\"Map\")\nmap.|"), "Door"));

		// A child the tree does not have stays the union rather than a guess.
		CHECK(
			Detail(CompleteTyped("workspace:FindFirstChild(\"Nope\").Anch|"), "Anchored") ==
			"bool on some class"
		);
	}

	SECTION("code above the caret creates and destroys instances") {
		const Fixture fixture;

		SECTION("an instance parented by code joins the tree") {
			const std::vector<Completion> entries = CompleteTyped(
				"local lamp = Instance.new(\"Part\")\nlamp.Name = \"Lamp\"\nlamp.Parent = "
				"workspace\nworkspace.|"
			);
			CHECK(Offers(entries, "Lamp"));
			CHECK(Detail(entries, "Lamp") == "Part in the tree");
			CHECK(Offers(
				CompleteTyped("local f = Instance.new(\"Folder\", workspace.Map)\nscript.Parent.|"), "Folder"
			));
		}

		SECTION("a destroyed instance leaves the tree") {
			CHECK_FALSE(Offers(CompleteTyped("workspace.Map.Door:Destroy()\nscript.Parent.|"), "Door"));
			CHECK_FALSE(Offers(CompleteTyped("workspace.Map.Door.Parent = nil\nscript.Parent.|"), "Door"));
		}

		SECTION("a destroyed local is not offered as live") {
			const std::vector<Completion> entries =
				CompleteTyped("local part = Instance.new(\"Part\")\npart:Destroy()\npar|");
			CHECK(Detail(entries, "part") == "destroyed above");

			// Assigned again, it is live again.
			const std::vector<Completion> again = CompleteTyped(
				"local part = Instance.new(\"Part\")\npart:Destroy()\npart = Instance.new(\"Part\")\npar|"
			);
			CHECK(Detail(again, "part") == "Part in this file");
		}
	}
}

TEST_CASE("hover, signatures and docs describe what the editor knows", "[studio][complete]") {
	SECTION("every keyword either language offers carries a doc line") {
		// The doc table and `script::Keywords` are two lists of one thing, and
		// this is what holds them together: a keyword added upstream without a
		// sentence here fails by name instead of hovering silent.
		for (const Language language : {Language::Luau, Language::JavaScript}) {
			for (const std::string_view keyword : engine::script::Keywords(language)) {
				INFO("keyword: " << keyword);
				CHECK_FALSE(studio::KeywordDoc(language, keyword).empty());
			}
		}

		SECTION("a word that is not a keyword of that language answers nothing") {
			CHECK(studio::KeywordDoc(Language::Luau, "let").empty());
			CHECK(studio::KeywordDoc(Language::JavaScript, "elseif").empty());
			CHECK(studio::KeywordDoc(Language::Luau, "banana").empty());
		}
	}

	SECTION("every completion kind describes itself") {
		for (const CompletionKind kind :
			 {CompletionKind::Class,
			  CompletionKind::Property,
			  CompletionKind::Member,
			  CompletionKind::Swizzle,
			  CompletionKind::Enum,
			  CompletionKind::Global,
			  CompletionKind::Keyword,
			  CompletionKind::Type,
			  CompletionKind::Function,
			  CompletionKind::Builtin,
			  CompletionKind::Local,
			  CompletionKind::Child}) {
			CHECK_FALSE(studio::Describe(kind).empty());
		}
	}

	SECTION("hover says what the editor knows and stays quiet otherwise") {
		const Fixture fixture;

		SECTION("a keyword gets its doc line") {
			const std::string text = HoverAt("wh|ile true do end");
			CHECK(text.rfind("keyword", 0) == 0);
			CHECK(text.find('\n') != std::string::npos);
		}

		SECTION("the language decides whose keywords count") {
			CHECK_FALSE(HoverAt("l|et x = 1", {}, Language::JavaScript).empty());
			CHECK(HoverAt("l|et x = 1", {}, Language::Luau).empty());
		}

		SECTION("a walked global says what it is") {
			CHECK(HoverAt("pri|nt(1)") == "global function");
			CHECK(HoverAt("ta|sk.wait()").rfind("global with 3 member(s)", 0) == 0);
		}

		SECTION("an instance member is named as one") {
			CHECK_FALSE(HoverAt("part:Dest|roy()").empty());
		}

		SECTION("a class names its parent") {
			const std::string text = HoverAt("local p = Instance.new(Pa|rt)");
			CHECK(text.rfind("class", 0) == 0);
		}

		SECTION("an instance beside the script is recognised") {
			CHECK(HoverAt("Doo|r.Name = 1", {"Door"}) == "an instance beside this script");
		}

		SECTION("a narrowed local names the class its assignment wrote") {
			const std::string text = HoverAt("local part = Instance.new(\"Part\")\npa|rt.Anchored = true");
			CHECK(text.find("Part") != std::string::npos);
			CHECK(text.find("assignment") != std::string::npos);
		}

		SECTION("a property is attributed to the class that declares it") {
			const std::string text = HoverAt("part.Ancho|red = true");
			CHECK(text.find(" on ") != std::string::npos);
		}

		SECTION("prose is prose: strings and comments hover nothing") {
			CHECK(HoverAt("print(\"wh|ile\")").empty());
			CHECK(HoverAt("-- wh|ile this is a comment").empty());
			CHECK(HoverAt("// le|t in a comment", {}, Language::JavaScript).empty());
		}

		SECTION("a number and an unknown word hover nothing") {
			CHECK(HoverAt("x = 12|34").empty());
			CHECK(HoverAt("local zorble = ZZunknownZZ|name").empty());
		}
	}

	SECTION("the embedded API dump carries the engine surface") {
		const studio::ApiDump &api = studio::ApiDump::Engine();

		CHECK(api.Member("Plugin", "SaveFile") != nullptr);
		CHECK(api.Member("Plugin", "OpenFile") != nullptr);
		CHECK(api.Member("PluginMenu", "ShowAsync") != nullptr);
		CHECK(api.Member("ChangeHistoryService", "SetWaypoint") != nullptr);
		CHECK(api.Member("EditableMesh", "AddVertex") != nullptr);
		CHECK(api.Member("EngineWorld", "CreateEntity") != nullptr);
		CHECK(api.Member("@Vector3", "new") != nullptr);
		CHECK(api.Member("Part", "Destroy") != nullptr);
		CHECK(api.IsA("Part", "BasePart"));
		REQUIRE(api.Global("World") != nullptr);
		CHECK(api.Global("World")->Type == "EngineWorld");
		REQUIRE(api.Service("Players") != nullptr);
		CHECK(api.Service("UserInputService")->Capabilities == std::vector<std::string>{"input"});
	}

	SECTION("a call shows its signature") {
		const Fixture fixture;

		SECTION("a datatype constructor") {
			const auto help = SignatureOf("local v = Vector3.new(1, |");
			REQUIRE(help.has_value());
			CHECK(help->Label.rfind("Vector3.new(", 0) == 0);
			CHECK(help->Active == 1);
			REQUIRE(help->Parameters.size() == 3);
			const auto [start, end] = help->Parameters[1];
			CHECK(help->Label.substr(start, end - start) == "y: number?");
		}

		SECTION("a method on a resolved receiver") {
			const auto help = SignatureOf("script.Parent.Door:FindFirstChild(|");
			REQUIRE(help.has_value());
			CHECK(help->Label.find("FindFirstChild(name: string") != std::string::npos);
			CHECK(help->Active == 0);
		}

		SECTION("a global function, inside a string argument") {
			const auto help = SignatureOf("warn(\"a, b|");
			REQUIRE(help.has_value());
			CHECK(help->Active == 0);
		}

		SECTION("nothing outside a call, or after it closed") {
			CHECK_FALSE(SignatureOf("local v = 1|").has_value());
			CHECK_FALSE(SignatureOf("Vector3.new(1, 2, 3)|").has_value());
			CHECK_FALSE(SignatureOf("unknownThing(|").has_value());
		}
	}
}
