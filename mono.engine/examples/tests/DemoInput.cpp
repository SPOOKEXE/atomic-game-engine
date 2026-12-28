// A demo's own script runs on the server in Play, where nobody sits at a screen.
// Input, the pointer and the camera belong to its client companion, which asks the
// server through a RemoteEvent. What the script makes must also reach the player.

#include <engine/examples/DemosLoader.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.demo-input")
TEST_TIER("fast")

namespace {
	namespace fs = std::filesystem;

	// The words by which a script hears a player or reads what one sees.
	constexpr std::array<std::string_view, 12> PLAYER_SIDE{
		"UserInputService",
		"ContextActionService",
		"CurrentCamera",
		"ViewportPointToRay",
		"ScreenPointToRay",
		"GetMouse",
		"BindToRenderStep",
		".Activated",
		".MouseButton1",
		".MouseButton2",
		"RenderStepped",
		"InputBegan",
	};

	// The source without its comments, which may name what the companion does.
	std::string Code(std::string_view source, bool javascript) {
		const std::string_view line = javascript ? "//" : "--";
		const std::string_view open = javascript ? "/*" : "--[[";
		const std::string_view close = javascript ? "*/" : "]]";
		std::string code;
		for (size_t at = 0; at < source.size();) {
			const bool block = source.substr(at).starts_with(open);
			if (block || source.substr(at).starts_with(line)) {
				const size_t end = block ? source.find(close, at) : source.find('\n', at);
				if (end == std::string_view::npos) break;
				at = block ? end + close.size() : end;
				continue;
			}
			code.push_back(source[at++]);
		}
		return code;
	}

	std::vector<std::string_view> PlayerSideWords(std::string_view source, bool javascript) {
		const std::string code = Code(source, javascript);
		std::vector<std::string_view> found;
		for (const std::string_view word : PLAYER_SIDE)
			if (code.find(word) != std::string::npos) found.push_back(word);
		return found;
	}

	// The variables that hold a new editable mesh or picture and are never given a
	// parent. A replica gets no instance that is nowhere, so a player sees a plain part.
	std::vector<std::string> UnparentedContent(std::string_view source, bool javascript) {
		const std::string code = Code(source, javascript);
		static const std::regex CREATED(
			R"re((?:local|const|let)\s+(\w+)[^\n=]*=\s*Instance\.new\("Editable(?:Mesh|Image)"\))re"
		);
		std::vector<std::string> found;
		for (std::sregex_iterator at(code.begin(), code.end(), CREATED), end; at != end; ++at) {
			const std::string name = (*at)[1].str();
			const std::regex parented("\\b" + name + "\\.Parent\\s*=");
			if (!std::regex_search(code.begin() + at->position(), code.end(), parented))
				found.push_back(name);
		}
		return found;
	}

	std::string Read(const fs::path &path) {
		std::ifstream input(path, std::ios::binary);
		REQUIRE(input);
		std::ostringstream text;
		text << input.rdbuf();
		return text.str();
	}
}

TEST_CASE("a demo's server script leaves input and the camera to its companion", "[examples][demos]") {
	// The check sees code and not a comment about it.
	CHECK(PlayerSideWords("local eye = workspace.CurrentCamera\n", false).size() == 1);
	CHECK(PlayerSideWords("-- UserInputService\n--[[ CurrentCamera\n]] local x = 1\n", false).empty());
	CHECK(
		PlayerSideWords("/* CurrentCamera */ button.Activated.Connect(go); // InputBegan", true).size() == 1
	);

	CHECK(UnparentedContent("local a = Instance.new(\"EditableMesh\")\na.Parent = here\n", false).empty());
	CHECK(
		UnparentedContent("local a = Instance.new(\"EditableImage\")\nb.Parent = here\n", false).size() == 1
	);

	const engine::examples::DemosLoader demos(engine::testing::SourceRoot() / "builtin_demos");
	std::vector<fs::path> scripts;
	for (const engine::examples::DemoEntry &demo : demos.List(engine::examples::DemoKind::Script))
		scripts.push_back(demo.Path);
	// No menu lists these two, and they run on a server all the same.
	for (const char *added : {"ArenaPad.luau", "PlaygroundPad.luau"})
		scripts.push_back(demos.Resolve(engine::examples::DemoKind::Script, added));
	size_t checked = 0;
	for (const fs::path &path : scripts) {
		const bool javascript = path.extension() == ".js";
		const std::string source = Read(path);
		INFO(path.filename().string());
		for (const std::string_view word : PlayerSideWords(source, javascript)) {
			INFO("reads " << word << ": move it to " << path.stem().string() << ".client");
			CHECK(false);
		}
		for (const std::string &name : UnparentedContent(source, javascript)) {
			INFO(name << " has no parent, so no player gets it: parent it to ReplicatedStorage");
			CHECK(false);
		}
		// Attributes set on a companion that is not there make no view, and nothing says so.
		if (Code(source, javascript).find("DemoCamera") != std::string::npos) {
			const std::string companion = path.stem().string() + ".client" + path.extension().string();
			CHECK(fs::is_regular_file(path.parent_path() / companion));
		}
		checked++;
	}
	CHECK(checked > 90);
}

TEST_CASE("a demo of several worlds is listed with the names its script looks for", "[examples][demos]") {
	const fs::path assets = engine::testing::SourceRoot() / "builtin_demos";
	size_t sets = 0;
	for (const engine::examples::DemoEntry &demo : engine::examples::DemosLoader(assets).List()) {
		if (demo.Kind != engine::examples::DemoKind::Script) continue;
		INFO(demo.Name);
		const std::string code = Code(Read(demo.Path), demo.Path.extension() == ".js");
		for (const std::string &world : demo.Worlds) {
			INFO(world);
			CHECK(code.find('"' + world + '"') != std::string::npos);
			CHECK(engine::examples::DemoWorldsBeside(world).size() == demo.Worlds.size() - 1);
		}
		sets += demo.Worlds.empty() ? 0 : 1;
		// Nothing says that a doorway leads to a world that no menu makes.
		if (code.find("DestinationWorld =") != std::string::npos) CHECK(demo.Worlds.size() > 1);
	}
	CHECK(sets == 7);
	CHECK(engine::examples::DemoWorldsBeside("Start").empty());
}
