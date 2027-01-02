#pragma once

// Discovers the demo assets shipped with the engine.
//
// A demo is one folder, `<root>/<demo>/`, with the script or the authored world
// of the same name in it. Script demos and authored worlds have different load
// paths. Keeping the layout and the classification here stops each program from
// rebuilding the same filesystem rules.
//
// @tier L12 · shared

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::examples {

	// Distinguishes source-script demos from authored-world demos.
	enum class DemoKind {
		Script,
		World,
	};

	// One discovered runnable demo and its load path.
	struct DemoEntry {
		// User-visible demo name derived from its staged file.
		std::string Name;
		// Load path selected for this demo.
		DemoKind Kind = DemoKind::Script;
		// Staged file to load when this demo is selected.
		std::filesystem::path Path;
		// True for a script that menus list under games, apart from the other scripts.
		bool Game = false;
		// The worlds this script reads its place from, when it needs more than one: each
		// runs the same script and a doorway or a pad leads from one to the next. Empty
		// for a demo of one world, which may have any name.
		std::vector<std::string> Worlds;
	};

	// The other worlds of the demo that a world of this name is one of, or none.
	std::vector<std::string> DemoWorldsBeside(std::string_view world);

	// One view of the staged demo tree.
	class DemosLoader {
	  public:
		// Uses the staged demo root when root is empty.
		explicit DemosLoader(std::filesystem::path root = {});

		// Returns the staged root searched for script and world demos.
		const std::filesystem::path &Root() const;

		// The folder of the demo with this stem, `Rally` for `Rally.luau`. It need not
		// exist.
		std::filesystem::path Folder(std::string_view stem) const;

		// Resolves a runnable file without allowing it to leave the tree.
		// Scripts default to `.luau`; `TownCadence.js`, `BufferCompute.js` and
		// `ForestVillage.js` are the listed JavaScript companions. Worlds must be
		// `.aworld`. Returns an empty path for an invalid, unsupported or missing
		// entry.
		std::filesystem::path Resolve(DemoKind kind, std::string_view name) const;

		// Lists one kind, sorted by file name. Script listings contain canonical
		// `.luau` demos and the three listed JavaScript companions above. World
		// listings contain `.aworld` demos. `ArenaPad.luau` and `PlaygroundPad.luau`
		// are in the folder of the demo they belong to: `Resolve` finds them and this
		// leaves them out.
		std::vector<DemoEntry> List(DemoKind kind) const;

		// Lists scripts followed by authored worlds, sorted within each kind.
		std::vector<DemoEntry> List() const;

		// Finds a listed demo by its file name using the same rules as `List`.
		std::optional<DemoEntry> Find(DemoKind kind, std::string_view name) const;

		// Finds a listed demo of either kind, a script before a world.
		std::optional<DemoEntry> Find(std::string_view name) const;

		// The file name of every listed demo, sorted without regard to case. `Find` takes each.
		std::vector<std::string> Names() const;

		// Resolves the demo root from the current assets configuration.
		static std::filesystem::path DefaultRoot();

	  private:
		std::filesystem::path Root_;
	};
}
