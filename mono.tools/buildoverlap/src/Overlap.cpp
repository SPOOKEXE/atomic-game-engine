#include <algorithm>
#include <buildoverlap/Overlap.hpp>
#include <cctype>
#include <filesystem>
#include <set>
#include <sourcecheck/Source.hpp>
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

		constexpr std::string_view TimeMacros[] = {"__DATE__", "__TIME__", "__TIMESTAMP__"};

		// The `-fsanitize=` flags of an object. An instrumented copy of a source
		// is a different program, not a repeat.
		std::string Sanitizers(const Built &built) {
			std::string out;
			for (const std::string &word : built.Key) {
				if (word.rfind("-fsanitize", 0) == 0) {
					out += word + " ";
				}
			}
			return out;
		}

		// Whether a flag puts the checkout's own path into the ccache key.
		// Include paths are already relative here, and a prefix map only removes
		// the path from the object.
		bool NamesCheckout(const std::string &word, const std::string &sourceRoot) {
			if (word.rfind("-f", 0) == 0 && word.find("-prefix-map=") != std::string::npos) {
				return false;
			}
			for (size_t at = word.find(sourceRoot); at != std::string::npos;
				 at = word.find(sourceRoot, at + 1)) {
				const size_t end = at + sourceRoot.size();
				// `/src/atomic-old` does not name the checkout `/src/atomic`.
				if (end == word.size() || (std::isalnum(static_cast<unsigned char>(word[end])) == 0 &&
										   word[end] != '-' && word[end] != '_' && word[end] != '.')) {
					return true;
				}
			}
			return false;
		}

		// `mono.x/CMakeFiles/test_x.dir/tests/A.cpp.o` -> `mono.x/CMakeFiles/test_x.dir`.
		std::string TargetOf(const std::string &object) {
			const size_t at = object.find(".dir/");
			return at == std::string::npos ? object : object.substr(0, at + 4);
		}

		bool IsSource(const std::string &path) {
			const std::string extension = fs::path(path).extension().string();
			return extension == ".c" || extension == ".cc" || extension == ".cpp" || extension == ".cxx";
		}

		bool IsWholeWord(const std::string &text, size_t at, size_t length) {
			const auto isWord = [&](size_t index) {
				return std::isalnum(static_cast<unsigned char>(text[index])) != 0 || text[index] == '_';
			};
			return (at == 0 || !isWord(at - 1)) && (at + length >= text.size() || !isWord(at + length));
		}

		std::string At(const SourceText &file, size_t offset) {
			const auto line =
				std::count(file.Text.begin(), file.Text.begin() + static_cast<std::ptrdiff_t>(offset), '\n');
			return file.Path + ":" + std::to_string(line + 1);
		}

		// Whether `path` ends in the whole path components of `suffix`.
		bool EndsWithPath(const std::string &path, const std::string &suffix) {
			return path == suffix || (path.size() > suffix.size() && path.ends_with(suffix) &&
									  path[path.size() - suffix.size() - 1] == '/');
		}

		// The source file an `#include` at `hash` names, without leading `../`.
		std::string IncludedSource(const std::string &text, size_t hash) {
			size_t at = text.find_first_not_of(" \t", hash + 1);
			if (at == std::string::npos || text.compare(at, 7, "include") != 0) {
				return {};
			}
			at = text.find_first_not_of(" \t", at + 7);
			if (at == std::string::npos || (text[at] != '"' && text[at] != '<')) {
				return {};
			}
			const size_t end = text.find_first_of("\">\n", at + 1);
			if (end == std::string::npos || text[end] == '\n') {
				return {};
			}
			std::string name =
				fs::path(text.substr(at + 1, end - at - 1)).lexically_normal().generic_string();
			while (name.rfind("../", 0) == 0) {
				name.erase(0, 3);
			}
			return IsSource(name) ? name : std::string{};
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

	std::vector<Finding>
	Check(const Tree &tree, const std::string &sourceRoot, const std::vector<SourceText> &texts) {
		std::vector<Finding> findings;

		std::map<std::string, std::set<std::string>> objectsByFlag;
		for (const auto &[source, objects] : tree.Sources) {
			std::map<std::string, std::vector<std::string>> copies;
			for (const Built &built : objects) {
				copies[Sanitizers(built)].push_back(built.Object);
				for (const std::string &word : built.Key) {
					if (NamesCheckout(word, sourceRoot)) {
						objectsByFlag[word].insert(built.Object);
					}
				}
			}
			for (auto &[sanitizers, paths] : copies) {
				if (paths.size() > 1) {
					findings.push_back({"repeated-source", source, std::move(paths)});
				}
			}
		}

		// Included name -> where, and whether a header is among the includers.
		std::map<std::string, std::vector<std::string>> includers;
		std::set<std::string> fromHeader;
		Finding times{"time-macro", "a build time in the source", {}};
		for (const SourceText &file : texts) {
			// Blanking comments and strings costs more than the search, so it
			// waits until a file has something to judge.
			std::string stripped;
			const auto isCode = [&](size_t offset) {
				if (stripped.empty()) {
					stripped = sourcecheck::Strip(file.Text);
				}
				return stripped[offset] == file.Text[offset];
			};
			for (size_t hash = file.Text.find('#'); hash != std::string::npos;
				 hash = file.Text.find('#', hash + 1)) {
				const std::string name = IncludedSource(file.Text, hash);
				if (name.empty() || !isCode(hash)) {
					continue;
				}
				// A preset can leave out the file that does the including.
				if (!IsSource(file.Path)) {
					fromHeader.insert(name);
				} else if (tree.Sources.count(file.Path) == 0) {
					continue;
				}
				includers[name].push_back(At(file, hash));
			}
			for (const std::string_view macro : TimeMacros) {
				for (size_t at = file.Text.find(macro); at != std::string::npos;
					 at = file.Text.find(macro, at + macro.size())) {
					if (isCode(at) && IsWholeWord(file.Text, at, macro.size())) {
						times.Where.push_back(At(file, at));
					}
				}
			}
		}
		for (auto &[name, where] : includers) {
			const bool repeated = where.size() > 1 || fromHeader.count(name) != 0;
			std::vector<std::string> compiled;
			for (const auto &[source, objects] : tree.Sources) {
				if (EndsWithPath(source, name)) {
					for (const Built &built : objects) {
						compiled.push_back("compiled as " + built.Object);
					}
				}
			}
			if (repeated || !compiled.empty()) {
				where.insert(where.end(), compiled.begin(), compiled.end());
				findings.push_back({"included-source", name, std::move(where)});
			}
		}

		for (const auto &[flag, objects] : objectsByFlag) {
			if (objects.size() < 2) {
				continue;
			}
			std::map<std::string, size_t> targets;
			for (const std::string &object : objects) {
				++targets[TargetOf(object)];
			}
			Finding finding{"checkout-path", flag, {}};
			for (const auto &[target, count] : targets) {
				finding.Where.push_back(target + " (" + std::to_string(count) + " objects)");
			}
			findings.push_back(std::move(finding));
		}
		if (!times.Where.empty()) {
			findings.push_back(std::move(times));
		}
		return findings;
	}

	std::string Describe(const std::vector<Finding> &findings) {
		static const std::map<std::string, std::string> repairs = {
			{"repeated-source", "Compile it in one library and link that from every target."},
			{"included-source", "Move what is shared into a header, or compile the source once and link it."},
			{"checkout-path",
			 "Put the define on the one source that reads it (set_source_files_properties), or call "
			 "engine::testing::SourceRoot()."},
			{"time-macro", "Read the version or the clock at run time."},
		};
		std::ostringstream out;
		std::string rule;
		for (const Finding &finding : findings) {
			if (finding.Rule != rule) {
				rule = finding.Rule;
				out << rule << ": " << repairs.at(rule) << "\n";
			}
			out << "  " << finding.Subject << "\n";
			for (const std::string &where : finding.Where) {
				out << "    " << where << "\n";
			}
		}
		return out.str();
	}

}
