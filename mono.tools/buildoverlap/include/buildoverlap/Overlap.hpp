#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Finds sources that get compiled more than once, from the build graph alone.
//
// Two kinds of overlap cost compile time:
// - inside one build tree, one source reaching several objects (two targets
//   list it, or a static and a shared copy of one library);
// - across build trees (presets, worktrees), one source compiled with a ccache
//   key that differs, so no tree can reuse another's object.
//
// The input is `ninja -t commands <target>`, which prints every command a target
// needs without running any of them. Nothing has to be built first.
//
// The ccache key is modelled the way `mono.build/CompilerCache.cmake` sets
// ccache up: `CCACHE_BASEDIR` is the source root and `CCACHE_NOHASHDIR` is set,
// so an absolute path under the root is hashed relative to the build tree, and
// the tree's own directory is not hashed. Output paths (`-o`, `-MF`, `-MT`) are
// not hashed. Header contents are hashed but are not visible here, so "shared"
// means the commands agree, not that the cache is guaranteed to hit.
namespace buildoverlap {

	// The words of one POSIX shell command line, with quotes and backslash
	// escapes removed. CMake's Ninja generator quotes for `sh` on this platform.
	std::vector<std::string> SplitCommand(std::string_view line);

	// One compiler call, reduced to what ccache hashes.
	struct Compile {
		// The translation unit, absolute and lexically normal.
		std::string Unit;
		// The input path as ccache hashes it (relative to the tree when under the root).
		std::string Input;
		// The `-o` path as written.
		std::string Object;
		// The compiler, then every hashed flag in order. A flag and its separate
		// value (`-isystem dir`, `-D X`) are one entry.
		std::vector<std::string> Key;
	};

	// Reads one line of `ninja -t commands`. False for anything that is not a
	// single compile: links, custom commands, `cd dir && ...`. A compiler
	// launcher (`ccache`, `sccache`, or CompilerCache.cmake's `... -- c++`) is
	// skipped. `treeDir` and `sourceRoot` are absolute.
	bool ParseCompile(
		std::string_view line, const std::string &treeDir, const std::string &sourceRoot, Compile &out
	);

	// True when `unit` is a source CMake generated for a unity build.
	bool IsUnitySource(std::string_view unit);

	// The files a CMake unity source includes, in order.
	std::vector<std::string> UnityMembers(std::string_view text);

	// One object a source ends up in.
	struct Built {
		std::string Object;
		std::string Input;
		std::vector<std::string> Key;
		// The authored sources sharing the unit, when it is a unity source.
		std::vector<std::string> Batch;
	};

	// What one build tree compiles, by authored source.
	struct Tree {
		std::string Name;
		size_t Units = 0;
		// Authored source (root-relative, or `<tree>/...` for generated) -> its objects.
		std::map<std::string, std::vector<Built>> Sources;
	};

	// Files `compile` under each authored source it covers. `members` is the
	// unity source's include list, empty for an ordinary unit.
	void
	Add(Tree &tree,
		const Compile &compile,
		const std::vector<std::string> &members,
		const std::string &treeDir,
		const std::string &sourceRoot);

	// Why two objects of one source cannot share a cache entry, as
	// "only-in-first | only-in-second" pieces. Empty when they can.
	std::string Difference(const Built &first, const Built &second);

	// The report: per tree, sources compiled more than once; per pair of trees
	// with any source in common, how many share a key, and the top `causes`
	// reasons the rest do not, each with up to `examples` sources.
	std::string Report(const std::vector<Tree> &trees, size_t causes, size_t examples);

	// One first-party file, for the rules that read source rather than commands.
	struct SourceText {
		// Relative to the source root, with forward slashes.
		std::string Path;
		std::string Text;
	};

	// One cause of repeated compiling, with every place it occurs.
	struct Finding {
		// `repeated-source`, `included-source`, `checkout-path` or `time-macro`.
		std::string Rule;
		// What is repeated: a source, or the flag that carries the path.
		std::string Subject;
		// Objects, targets with a count, or `path:line`.
		std::vector<std::string> Where;
	};

	// Everything in `tree` and `texts` that makes the same code compile again.
	// The build fails on any, so each rule is exact rather than a judgement:
	// - `repeated-source`: a source reaches several objects. Objects that differ
	//   in `-fsanitize=` are apart on purpose, as a fuzz target's are.
	// - `included-source`: a header includes a source file, or a source file is
	//   included and also compiled, or included from two places.
	// - `checkout-path`: a hashed flag names the checkout and reaches several
	//   objects, so no other checkout can reuse any of them.
	// - `time-macro`: `__DATE__`, `__TIME__` or `__TIMESTAMP__`. The launcher
	//   tells ccache to ignore them, so a hit would carry a stale value.
	std::vector<Finding>
	Check(const Tree &tree, const std::string &sourceRoot, const std::vector<SourceText> &texts);

	// Every finding with every occurrence, and how to repair each rule. Empty
	// when there are none.
	std::string Describe(const std::vector<Finding> &findings);

}
