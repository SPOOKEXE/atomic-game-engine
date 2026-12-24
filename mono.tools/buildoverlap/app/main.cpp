#include <engine/core/Arguments.hpp>
#include <engine/parallel/Capture.hpp>

#include <algorithm>
#include <buildoverlap/Overlap.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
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

	// Every first-party C and C++ file, for the rules that read text. Vendored
	// code, fixtures and hidden directories are not ours to repair.
	std::vector<buildoverlap::SourceText> ReadSources(const fs::path &root) {
		static const std::set<std::string> extensions = {".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".inl"};
		std::vector<buildoverlap::SourceText> texts;
		const auto options = fs::directory_options::skip_permission_denied;
		for (const fs::directory_entry &top : fs::directory_iterator(root, options)) {
			const std::string name = top.path().filename().string();
			if (!top.is_directory() || name.rfind("mono.", 0) != 0 || name == "mono.vendor") {
				continue;
			}
			for (auto it = fs::recursive_directory_iterator(top.path(), options);
				 it != fs::recursive_directory_iterator();
				 ++it) {
				const std::string entry = it->path().filename().string();
				if (it->is_directory()) {
					if (entry.front() == '.' || entry == "fixtures" || entry == "node_modules") {
						it.disable_recursion_pending();
					}
					continue;
				}
				buildoverlap::SourceText text;
				if (extensions.count(it->path().extension().string()) != 0 &&
					ReadFile(it->path(), text.Text)) {
					text.Path = it->path().lexically_relative(root).generic_string();
					texts.push_back(std::move(text));
				}
			}
		}
		std::sort(texts.begin(), texts.end(), [](const auto &left, const auto &right) {
			return left.Path < right.Path;
		});
		return texts;
	}

	// A depfile naming every file the check read, so Ninja repeats it when one
	// changes and skips it otherwise.
	bool WriteDepfile(
		const fs::path &depfile,
		const std::string &output,
		const std::string &root,
		const std::vector<buildoverlap::SourceText> &texts
	) {
		std::ofstream file(depfile, std::ios::binary);
		const auto escaped = [](const std::string &path) {
			std::string out;
			for (const char c : path) {
				out += c == ' ' ? "\\ " : std::string(1, c);
			}
			return out;
		};
		file << escaped(output) << ":";
		for (const buildoverlap::SourceText &text : texts) {
			file << " \\\n  " << escaped(root + "/" + text.Path);
		}
		file << "\n";
		return file.good();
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
		"reuse the other's object) and ranks the flags that keep the rest apart.\n"
		"\n"
		"With --check it lists every cause of repeated compiling in each tree at once\n"
		"and exits 1 when there is one. The build runs that itself."
	);
	arguments.Flag("check", "List every cause of repeated compiling and exit 1 if any");
	arguments.Value("stamp", "FILE", "With --check: file to touch when nothing was found");
	arguments.Value("depfile", "FILE", "With --stamp: dependency file for Ninja");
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
	const bool check = arguments.Has("check");
	// Source root -> its first-party text, read once for every tree under it.
	std::map<std::string, std::vector<buildoverlap::SourceText>> texts;
	size_t findingCount = 0;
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
		if (check) {
			if (texts.count(sourceRoot) == 0) {
				texts[sourceRoot] = ReadSources(sourceRoot);
			}
			const std::vector<buildoverlap::Finding> findings =
				buildoverlap::Check(tree, sourceRoot, texts[sourceRoot]);
			findingCount += findings.size();
			if (!findings.empty()) {
				std::cerr << "buildoverlap: " << findings.size() << " cause(s) of repeated compiling in "
						  << given << "\n"
						  << buildoverlap::Describe(findings);
			}
			continue;
		}
		trees.push_back(std::move(tree));
	}

	if (check) {
		if (findingCount > 0) {
			return 1;
		}
		const std::string stamp(arguments.Get("stamp").value_or(""));
		const std::string depfile(arguments.Get("depfile").value_or(""));
		if (!depfile.empty() && !WriteDepfile(depfile, stamp, texts.begin()->first, texts.begin()->second)) {
			std::cerr << "buildoverlap: cannot write " << depfile << "\n";
			return 1;
		}
		if (!stamp.empty() && !(std::ofstream(stamp) << "ok\n")) {
			std::cerr << "buildoverlap: cannot write " << stamp << "\n";
			return 1;
		}
		return 0;
	}

	const auto count = [&](std::string_view name, int64_t fallback) {
		return static_cast<size_t>(std::max<int64_t>(0, arguments.GetInteger(name, fallback)));
	};
	std::cout << buildoverlap::Report(trees, count("causes", 6), count("examples", 2));
	return 0;
}
