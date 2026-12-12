#include <algorithm>
#include <buildoverlap/Overlap.hpp>
#include <filesystem>
#include <set>
#include <sstream>

namespace buildoverlap {

	namespace {

		namespace fs = std::filesystem;

		bool Under(std::string_view path, std::string_view directory) {
			return path.size() > directory.size() && path.substr(0, directory.size()) == directory &&
				   path[directory.size()] == '/';
		}

		// An absolute path under the source root becomes relative to the tree,
		// the rewrite `CCACHE_BASEDIR` makes. Anything else is hashed as written.
		std::string
		Hashed(const std::string &path, const std::string &treeDir, const std::string &sourceRoot) {
			if (!Under(path, sourceRoot)) {
				return path;
			}
			return fs::path(path).lexically_normal().lexically_relative(treeDir).generic_string();
		}

		// Flags whose value is the next word. Each pair is kept as one entry.
		bool TakesValue(std::string_view flag) {
			static const std::set<std::string_view> flags = {
				"-I",
				"-isystem",
				"-iquote",
				"-idirafter",
				"-include",
				"-imacros",
				"-isysroot",
				"--sysroot",
				"-D",
				"-U",
				"-x",
				"-arch",
				"-target",
				"-Xclang"
			};
			return flags.count(flag) != 0;
		}

		// Flags whose value is an include path written straight after them.
		constexpr std::string_view JoinedPathFlags[] = {
			"-isystem", "-iquote", "-idirafter", "-include", "-I"
		};

		// Output paths and depfile plumbing: none of it reaches the cache key.
		bool Unhashed(std::string_view flag) {
			return flag == "-o" || flag == "-MF" || flag == "-MT" || flag == "-MQ";
		}

		std::string Basename(const std::string &path) {
			return fs::path(path).filename().string();
		}

		std::string Join(const std::vector<std::string> &words) {
			std::string out;
			for (const std::string &word : words) {
				out += (out.empty() ? "" : " ") + word;
			}
			return out;
		}

		std::string
		Authored(const std::string &absolute, const std::string &treeDir, const std::string &sourceRoot) {
			const std::string normal = fs::path(absolute).lexically_normal().generic_string();
			if (Under(normal, treeDir)) {
				return "<tree>/" + normal.substr(treeDir.size() + 1);
			}
			if (Under(normal, sourceRoot)) {
				return normal.substr(sourceRoot.size() + 1);
			}
			return normal;
		}

		struct Cause {
			size_t Sources = 0;
			std::vector<std::string> Examples;
		};

	}

	std::vector<std::string> SplitCommand(std::string_view line) {
		std::vector<std::string> words;
		std::string word;
		bool inWord = false;
		char quote = 0;
		for (size_t i = 0; i < line.size(); ++i) {
			const char c = line[i];
			if (quote == '\'') {
				if (c == '\'') {
					quote = 0;
				} else {
					word += c;
				}
				continue;
			}
			if (c == '\\' && i + 1 < line.size() &&
				(quote == 0 || line[i + 1] == '"' || line[i + 1] == '\\')) {
				word += line[++i];
				inWord = true;
				continue;
			}
			if (quote == '"') {
				if (c == '"') {
					quote = 0;
				} else {
					word += c;
				}
				continue;
			}
			if (c == '"' || c == '\'') {
				quote = c;
				inWord = true;
			} else if (c == ' ' || c == '\t') {
				if (inWord) {
					words.push_back(std::move(word));
					word.clear();
					inWord = false;
				}
			} else {
				word += c;
				inWord = true;
			}
		}
		if (inWord) {
			words.push_back(std::move(word));
		}
		return words;
	}

	bool ParseCompile(
		std::string_view line, const std::string &treeDir, const std::string &sourceRoot, Compile &out
	) {
		std::vector<std::string> words = SplitCommand(line);
		if (std::find(words.begin(), words.end(), "&&") != words.end()) {
			return false;
		}
		// CompilerCache.cmake's form: `cmake -P CompilerCache.cmake ccache <root> -- c++ ...`.
		const auto separator = std::find(words.begin(), words.end(), "--");
		if (separator != words.end()) {
			words.erase(words.begin(), separator + 1);
		}
		if (!words.empty()) {
			const std::string launcher = Basename(words.front());
			if (launcher == "ccache" || launcher == "sccache") {
				words.erase(words.begin());
			}
		}
		if (words.empty()) {
			return false;
		}

		Compile compile;
		compile.Key.push_back(words.front());
		bool sawCompile = false;
		for (size_t i = 1; i < words.size(); ++i) {
			const std::string &word = words[i];
			const bool hasValue = i + 1 < words.size();
			if (word == "-c" && hasValue) {
				sawCompile = true;
				const std::string &input = words[++i];
				compile.Unit = (fs::path(treeDir) / input).lexically_normal().generic_string();
				compile.Input =
					fs::path(input).is_absolute() ? Hashed(compile.Unit, treeDir, sourceRoot) : input;
				continue;
			}
			if (Unhashed(word) && hasValue) {
				if (word == "-o") {
					compile.Object = words[i + 1];
				}
				++i;
				continue;
			}
			if (word == "-MD" || word == "-MMD") {
				continue;
			}
			if (TakesValue(word) && hasValue) {
				const std::string &value = words[++i];
				compile.Key.push_back(word + " " + Hashed(value, treeDir, sourceRoot));
				continue;
			}
			std::string entry = word;
			for (std::string_view flag : JoinedPathFlags) {
				if (word.size() > flag.size() && word.compare(0, flag.size(), flag) == 0 &&
					word[flag.size()] == '/') {
					entry = std::string(flag) + Hashed(word.substr(flag.size()), treeDir, sourceRoot);
					break;
				}
			}
			if (!entry.empty() && entry.front() == '/') {
				entry = Hashed(entry, treeDir, sourceRoot);
			}
			compile.Key.push_back(std::move(entry));
		}
		if (!sawCompile || compile.Object.empty()) {
			return false;
		}
		out = std::move(compile);
		return true;
	}

	bool IsUnitySource(std::string_view unit) {
		const fs::path path(unit);
		return path.parent_path().filename() == "Unity" && path.filename().string().rfind("unity_", 0) == 0;
	}

	std::vector<std::string> UnityMembers(std::string_view text) {
		std::vector<std::string> members;
		std::istringstream lines{std::string(text)};
		std::string line;
		while (std::getline(lines, line)) {
			const size_t hash = line.find_first_not_of(" \t");
			if (hash == std::string::npos || line.compare(hash, 8, "#include") != 0) {
				continue;
			}
			const size_t open = line.find('"', hash + 8);
			const size_t close = open == std::string::npos ? open : line.find('"', open + 1);
			if (close != std::string::npos) {
				members.push_back(line.substr(open + 1, close - open - 1));
			}
		}
		return members;
	}

	void
	Add(Tree &tree,
		const Compile &compile,
		const std::vector<std::string> &members,
		const std::string &treeDir,
		const std::string &sourceRoot) {
		++tree.Units;
		Built built{compile.Object, compile.Input, compile.Key, {}};
		for (const std::string &member : members) {
			built.Batch.push_back(Authored(member, treeDir, sourceRoot));
		}
		if (built.Batch.empty()) {
			tree.Sources[Authored(compile.Unit, treeDir, sourceRoot)].push_back(built);
			return;
		}
		for (const std::string &source : built.Batch) {
			tree.Sources[source].push_back(built);
		}
	}

	std::string Difference(const Built &first, const Built &second) {
		if (first.Key == second.Key && first.Input == second.Input && first.Batch == second.Batch) {
			return {};
		}
		std::vector<std::string> parts;
		if (first.Key.empty() || second.Key.empty() || first.Key.front() != second.Key.front()) {
			parts.push_back(
				"compiler " + (first.Key.empty() ? "" : first.Key.front()) + " | " +
				(second.Key.empty() ? "" : second.Key.front())
			);
		}

		const bool firstUnity = !first.Batch.empty();
		const bool secondUnity = !second.Batch.empty();
		if (firstUnity != secondUnity) {
			parts.push_back(firstUnity ? "unity | standalone" : "standalone | unity");
		} else if (firstUnity && first.Batch != second.Batch) {
			parts.push_back("unity batch");
		} else if (first.Input != second.Input) {
			parts.push_back("input " + first.Input + " | " + second.Input);
		}

		std::multiset<std::string> a, b;
		if (!first.Key.empty()) {
			a.insert(first.Key.begin() + 1, first.Key.end());
		}
		if (!second.Key.empty()) {
			b.insert(second.Key.begin() + 1, second.Key.end());
		}
		std::vector<std::string> onlyFirst, onlySecond;
		std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(onlyFirst));
		std::set_difference(b.begin(), b.end(), a.begin(), a.end(), std::back_inserter(onlySecond));
		if (!onlyFirst.empty() || !onlySecond.empty()) {
			parts.push_back(
				(onlyFirst.empty() ? "-" : Join(onlyFirst)) + " | " +
				(onlySecond.empty() ? "-" : Join(onlySecond))
			);
		}
		if (parts.empty()) {
			parts.push_back("flag order");
		}

		std::string out;
		for (const std::string &part : parts) {
			out += (out.empty() ? "" : "; ") + part;
		}
		return out;
	}

	std::string Report(const std::vector<Tree> &trees, size_t causes, size_t examples) {
		std::ostringstream out;

		for (const Tree &tree : trees) {
			std::vector<const std::pair<const std::string, std::vector<Built>> *> repeated;
			for (const auto &entry : tree.Sources) {
				if (entry.second.size() > 1) {
					repeated.push_back(&entry);
				}
			}
			out << tree.Name << ": " << tree.Units << " compiles, " << tree.Sources.size() << " sources, "
				<< repeated.size() << " compiled more than once\n";
			for (const auto *entry : repeated) {
				const std::vector<Built> &objects = entry->second;
				out << "  " << entry->first << " (" << objects.size() << " objects)\n";
				for (size_t i = 0; i < objects.size(); ++i) {
					const std::string difference = i == 0 ? "" : Difference(objects.front(), objects[i]);
					out << "    " << objects[i].Object;
					if (i > 0) {
						out << "  " << (difference.empty() ? "same key as the first" : difference);
					}
					out << "\n";
				}
			}
		}

		for (size_t i = 0; i < trees.size(); ++i) {
			for (size_t j = i + 1; j < trees.size(); ++j) {
				const Tree &first = trees[i];
				const Tree &second = trees[j];
				size_t common = 0;
				size_t shared = 0;
				std::map<std::string, Cause> tally;
				for (const auto &[source, objects] : first.Sources) {
					const auto other = second.Sources.find(source);
					if (other == second.Sources.end()) {
						continue;
					}
					++common;
					const std::string difference = Difference(objects.front(), other->second.front());
					if (difference.empty()) {
						++shared;
						continue;
					}
					Cause &cause = tally[difference];
					++cause.Sources;
					if (cause.Examples.size() < examples) {
						cause.Examples.push_back(source);
					}
				}

				// Trees of unrelated projects (a vendored tool's own tree) overlap nowhere.
				if (common == 0) {
					continue;
				}
				out << "\n"
					<< first.Name << " vs " << second.Name << ": " << common << " sources in both, " << shared
					<< " share a cache key (" << (100 * shared / common) << "%)\n";

				std::vector<std::pair<std::string, Cause>> ranked(tally.begin(), tally.end());
				std::stable_sort(ranked.begin(), ranked.end(), [](const auto &left, const auto &right) {
					return left.second.Sources > right.second.Sources;
				});
				size_t hidden = 0;
				for (size_t k = 0; k < ranked.size(); ++k) {
					if (k >= causes) {
						hidden += ranked[k].second.Sources;
						continue;
					}
					out << "  " << ranked[k].second.Sources << "  " << ranked[k].first << "\n";
					for (const std::string &example : ranked[k].second.Examples) {
						out << "        " << example << "\n";
					}
				}
				if (hidden > 0) {
					out << "  " << hidden << "  in " << (ranked.size() - causes) << " more cause(s)\n";
				}
			}
		}
		return out.str();
	}

}
