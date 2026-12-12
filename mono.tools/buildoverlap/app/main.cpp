#include <engine/core/Arguments.hpp>
#include <engine/parallel/Capture.hpp>

#include <algorithm>
#include <buildoverlap/Overlap.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// Ask Ninja for each tree's commands, read the unity sources they name, print
// the overlap. The parsing and comparing live in `buildoverlap/Overlap.hpp`.

namespace {

	namespace fs = std::filesystem;

	bool ReadFile(const fs::path &path, std::string &out) {
		std::ifstream file(path, std::ios::binary);
		if (!file) {
			return false;
		}
		std::ostringstream contents;
		contents << file.rdbuf();
		out = contents.str();
		return true;
	}

	// The source root CMake configured the tree from, which is also the ccache
	// base directory CompilerCache.cmake passes. Empty when the cache is missing.
	std::string SourceRoot(const fs::path &tree) {
		std::string cache;
		if (!ReadFile(tree / "CMakeCache.txt", cache)) {
			return {};
		}
		const std::string key = "CMAKE_HOME_DIRECTORY:INTERNAL=";
		const size_t at = cache.find(key);
		if (at == std::string::npos) {
			return {};
		}
		const size_t end = cache.find('\n', at);
		std::string root = cache.substr(at + key.size(), end - at - key.size());
		while (!root.empty() && (root.back() == '\r' || root.back() == '/')) {
			root.pop_back();
		}
		return root;
	}

}

int main(int argc, char **argv) {
	engine::core::Arguments arguments(
		"buildoverlap",
		"Finds sources that are compiled more than once, from the build graph only:\n"
		"nothing is built. Give one or more configured build trees:\n"
		"\n"
		"  buildoverlap .cache/build/dev .cache/build/ci\n"
		"\n"
		"Inside each tree it lists sources that reach more than one object. For each\n"
		"pair of trees it counts the sources whose ccache key agrees (one tree can\n"
		"reuse the other's object) and ranks the flags that keep the rest apart."
	);
	arguments.Value("target", "NAME", "Ninja target to walk in every tree (default all)");
	arguments.Value("causes", "N", "Causes listed per pair of trees (default 6)");
	arguments.Value("examples", "N", "Sources listed under each cause (default 2)");

	const auto parsed = arguments.Parse(argc, argv);
	if (parsed.VersionRequested) {
		std::cout << arguments.VersionLine();
		return 0;
	}
	if (parsed.HelpRequested) {
		std::cout << arguments.Help();
		return 0;
	}
	if (parsed.DescribeRequested) {
		std::fputs(arguments.Describe().c_str(), stdout);
		return 0;
	}
	if (!parsed.Ok) {
		std::cerr << "buildoverlap: " << parsed.Error << "\n";
		return 2;
	}
	if (arguments.Positional().empty()) {
		std::cerr << "buildoverlap: give at least one configured build tree (see --help)\n";
		return 2;
	}

	const std::string target(arguments.Get("target").value_or("all"));
	std::vector<buildoverlap::Tree> trees;
	for (std::string_view given : arguments.Positional()) {
		std::error_code error;
		const fs::path treePath = fs::weakly_canonical(fs::path(given), error);
		if (error || !fs::is_regular_file(treePath / "build.ninja", error)) {
			std::cerr << "buildoverlap: no build.ninja in " << given << " (configure it first)\n";
			return 1;
		}
		const std::string treeDir = treePath.generic_string();
		std::string sourceRoot = SourceRoot(treePath);
		if (sourceRoot.empty()) {
			sourceRoot = fs::current_path().generic_string();
		}

		const engine::parallel::CaptureResult commands =
			engine::parallel::Capture({"ninja", "-C", treeDir, "-t", "commands", target});
		if (!commands.Started || commands.ExitCode != 0) {
			std::cerr << "buildoverlap: ninja -t commands " << target << " failed in " << given << "\n"
					  << commands.Output;
			return 1;
		}

		buildoverlap::Tree tree;
		tree.Name = std::string(given);
		std::istringstream lines(commands.Output);
		std::string line;
		while (std::getline(lines, line)) {
			buildoverlap::Compile compile;
			if (!buildoverlap::ParseCompile(line, treeDir, sourceRoot, compile)) {
				continue;
			}
			std::vector<std::string> members;
			std::string text;
			if (buildoverlap::IsUnitySource(compile.Unit) && ReadFile(compile.Unit, text)) {
				members = buildoverlap::UnityMembers(text);
			}
			buildoverlap::Add(tree, compile, members, treeDir, sourceRoot);
		}
		trees.push_back(std::move(tree));
	}

	const auto count = [&](std::string_view name, int64_t fallback) {
		return static_cast<size_t>(std::max<int64_t>(0, arguments.GetInteger(name, fallback)));
	};
	std::cout << buildoverlap::Report(trees, count("causes", 6), count("examples", 2));
	return 0;
}
