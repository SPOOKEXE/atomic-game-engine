#include <engine/core/Arguments.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <smellscan/Scan.hpp>
#include <sstream>
#include <string>
#include <vector>

// Walks first-party C++ and prints every finding as `path:line: rule: detail`.

namespace {

	namespace fs = std::filesystem;

	bool IsSource(const fs::path &path) {
		const std::string extension = path.extension().string();
		return extension == ".cpp" || extension == ".hpp" || extension == ".h" || extension == ".inl";
	}

	// Dot directories hold build trees; vendor code and fixtures are not ours
	// to fix, and a fixture is smelly on purpose.
	bool SkipDirectory(const fs::path &path) {
		const std::string name = path.filename().string();
		return (name.size() > 1 && name[0] == '.') || name == "mono.vendor" || name == "fixtures" ||
			   name.starts_with("build");
	}

	bool ReadFile(const fs::path &path, std::string &out) {
		std::ifstream file(path, std::ios::binary);
		if (!file) return false;
		std::ostringstream contents;
		contents << file.rdbuf();
		out = contents.str();
		return true;
	}

	std::string Detail(const smellscan::Finding &finding) {
		switch (finding.Kind) {
		case smellscan::Rule::CompareChain:
			return std::to_string(finding.Count) + " string comparisons on `" + finding.Subject +
				   "`; use a table or an enum";
		case smellscan::Rule::MagicSwitch:
			return std::to_string(finding.Count) + " integer case labels; name them with an enum";
		case smellscan::Rule::MagicDef:
			return std::to_string(finding.Count) + " integer magic arguments; name them with an enum";
		}
		return {};
	}
}

int main(int argc, char **argv) {
	engine::core::Arguments arguments(
		"smellscan",
		"Finds string-comparison chains and unnamed integer dispatch (integer case\n"
		"labels, QuickJS magic numbers) in C++ sources. See docs/CODE_BAD_PRACTICES.md.\n"
		"With no paths it walks mono.engine, mono.client, mono.server and mono.tools.\n"
		"\n"
		"  smellscan mono.engine/scriptluau"
	);
	arguments.Value("chain", "N", "Comparisons on one variable before a chain is reported (default 6)");
	arguments.Value("cases", "N", "Integer case labels before a switch is reported (default 3)");
	arguments.Value("magic", "N", "Integer magic rows in a file before they are reported (default 3)");
	arguments.Value("rule", "NAME", "Report only this rule: compare-chain, magic-switch or magic-def");
	arguments.Flag("strict", "Exit 1 when anything is found");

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
		std::cerr << "smellscan: " << parsed.Error << "\n";
		return 2;
	}

	smellscan::Thresholds thresholds;
	thresholds.Chain = static_cast<size_t>(arguments.GetInteger("chain", 6));
	thresholds.Cases = static_cast<size_t>(arguments.GetInteger("cases", 3));
	thresholds.MagicRows = static_cast<size_t>(arguments.GetInteger("magic", 3));
	const std::string only(arguments.Get("rule").value_or(""));

	std::vector<std::string> roots(arguments.Positional().begin(), arguments.Positional().end());
	if (roots.empty()) roots = {"mono.engine", "mono.client", "mono.server", "mono.tools"};

	std::vector<fs::path> files;
	for (const std::string &root : roots) {
		std::error_code error;
		if (fs::is_regular_file(root, error)) {
			files.emplace_back(root);
			continue;
		}
		if (!fs::is_directory(root, error)) continue;
		fs::recursive_directory_iterator walk(root, fs::directory_options::skip_permission_denied, error);
		for (auto entry = walk; !error && entry != fs::recursive_directory_iterator();
			 entry.increment(error)) {
			if (entry->is_directory() && SkipDirectory(entry->path())) {
				entry.disable_recursion_pending();
			} else if (entry->is_regular_file() && IsSource(entry->path())) {
				files.push_back(entry->path());
			}
		}
	}
	std::ranges::sort(files);

	size_t total = 0;
	for (const fs::path &path : files) {
		std::string text;
		if (!ReadFile(path, text)) {
			std::cerr << "smellscan: cannot read " << path.generic_string() << "\n";
			continue;
		}
		for (const smellscan::Finding &finding : smellscan::Scan(text, thresholds)) {
			if (!only.empty() && smellscan::RuleName(finding.Kind) != only) continue;
			std::cout << path.generic_string() << ":" << finding.Line << ": "
					  << smellscan::RuleName(finding.Kind) << ": " << Detail(finding) << "\n";
			total++;
		}
	}
	std::cerr << "smellscan: " << total << " finding(s) in " << files.size() << " file(s)\n";
	return arguments.Has("strict") && total > 0 ? 1 : 0;
}
