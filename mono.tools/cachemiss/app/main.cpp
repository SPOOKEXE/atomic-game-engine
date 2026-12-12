#include <engine/core/Arguments.hpp>

#include <algorithm>
#include <cachemiss/Dump.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

// Find the dumps, pair each object's consecutive compiles, print what changed.
// The parsing and comparing live in `cachemiss/Dump.hpp`.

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

	// The debug directory mirrors the object's absolute path, so the object's
	// depfile is the same path outside it. CMake's Ninja generator writes
	// `<object>.d`; a plain `-MF` usually swaps the extension.
	std::vector<std::string> Depfile(const std::string &relativeObject) {
		const fs::path object = fs::path("/") / fs::path(relativeObject);
		for (const fs::path &candidate :
			 {fs::path(object.string() + ".d"), fs::path(object).replace_extension(".d")}) {
			std::string text;
			if (ReadFile(candidate, text)) {
				return cachemiss::ReadDepfile(text);
			}
		}
		return {};
	}

}

int main(int argc, char **argv) {
	engine::core::Arguments arguments(
		"cachemiss",
		"Finds ccache keys that change between compiles of the same object, and\n"
		"names the input that changed. Build twice with ccache's debug dumps on,\n"
		"then point it at the dump directory:\n"
		"\n"
		"  export CCACHE_DEBUG=1 CCACHE_DEBUGDIR=/tmp/ccdbg\n"
		"  ninja -C .cache/build/dev engine_scene && ninja -C .cache/build/dev -t clean engine_scene\n"
		"  ninja -C .cache/build/dev engine_scene\n"
		"  cachemiss /tmp/ccdbg\n"
		"\n"
		"Nothing changed between the builds, so every changed key is a cache-miss\n"
		"bug, and the input at the top of the report is the one to fix."
	);
	arguments.Value("examples", "N", "Objects listed under each cause (default 3)");
	arguments.Flag("fail", "Exit 1 when any key changed");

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
		std::cerr << "cachemiss: " << parsed.Error << "\n";
		return 2;
	}

	const std::vector<std::string_view> &positional = arguments.Positional();
	if (positional.empty()) {
		std::cerr << "cachemiss: give the CCACHE_DEBUGDIR to read (see --help)\n";
		return 2;
	}
	const fs::path root(positional[0]);
	std::error_code error;
	if (!fs::is_directory(root, error)) {
		std::cerr << "cachemiss: no directory at " << root.string() << "\n";
		return 1;
	}

	// object -> stamp -> dump path; the stamp sorts in time order.
	std::map<std::string, std::map<std::string, fs::path>> dumps;
	for (auto it = fs::recursive_directory_iterator(root, error); it != fs::recursive_directory_iterator();
		 it.increment(error)) {
		if (error || !it->is_regular_file(error)) {
			continue;
		}
		std::string object;
		std::string stamp;
		const fs::path relative = fs::relative(it->path(), root, error);
		if (cachemiss::SplitDumpName(relative.generic_string(), object, stamp)) {
			dumps[object][stamp] = it->path();
		}
	}
	if (dumps.empty()) {
		std::cerr << "cachemiss: no *.ccache-input-text under " << root.string()
				  << " (was CCACHE_DEBUG=1 set for the build?)\n";
		return 1;
	}

	cachemiss::Report report(static_cast<size_t>(std::max<int64_t>(0, arguments.GetInteger("examples", 3))));
	size_t single = 0;
	for (const auto &[object, byStamp] : dumps) {
		if (byStamp.size() < 2) {
			++single;
			continue;
		}
		const std::vector<std::string> prerequisites = Depfile(object);
		std::vector<cachemiss::Entry> previous;
		bool first = true;
		for (const auto &[stamp, path] : byStamp) {
			std::string text;
			if (!ReadFile(path, text)) {
				continue;
			}
			std::vector<cachemiss::Entry> entries = cachemiss::ParseInputText(text);
			cachemiss::NameIncludes(entries, prerequisites);
			if (!first) {
				report.Add(object, cachemiss::Compare(previous, entries));
			}
			previous = std::move(entries);
			first = false;
		}
	}

	std::cout << report.Text();
	if (single > 0) {
		std::cout << "\n" << single << " object(s) compiled once, nothing to compare\n";
	}
	return arguments.Has("fail") && report.Pairs() != report.Stable() ? 1 : 0;
}
