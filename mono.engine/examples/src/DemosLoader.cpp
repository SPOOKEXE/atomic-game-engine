#include <engine/core/Paths.hpp>
#include <engine/examples/DemosLoader.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <system_error>
#include <utility>

namespace engine::examples {

	namespace {
		constexpr std::string_view DEMOS_DIRECTORY = "examples";
		constexpr std::array<std::string_view, 3> JAVASCRIPT_SCRIPT_DEMOS{
			"TownCadence.js", "BufferCompute.js", "ForestVillage.js"
		};

		// Add a script here when menus should list it as a game and not as a feature
		// on show. A name that is not staged is never listed.
		constexpr std::array<std::string_view, 7> GAME_SCRIPT_DEMOS{
			"IceThrone.luau",
			"Island.luau",
			"Oasis.luau",
			"Rally.luau",
			"Reef.luau",
			"Space Demo.luau",
			"Tuft.luau"
		};

		// Scripts that a place adds to another demo's world, in whose folder they are.
		// Alone each is a pad over nothing that leads to a world that is not there, so
		// no menu lists them.
		constexpr std::array<std::string_view, 2> ADDED_SCRIPTS{"ArenaPad.luau", "PlaygroundPad.luau"};

		bool IsAdded(DemoKind kind, std::string_view name) {
			return kind == DemoKind::Script &&
				   std::find(ADDED_SCRIPTS.begin(), ADDED_SCRIPTS.end(), name) != ADDED_SCRIPTS.end();
		}

		// The scripts of several worlds, with the names each looks for in `game.JobId`
		// or `game.PlaceId`.
		struct WorldSet {
			std::string_view Script;
			std::vector<std::string> Worlds;
		};

		const std::vector<WorldSet> &WorldSets() {
			static const std::vector<WorldSet> sets{
				{"CrossWorldSeam.luau", {"seam.one", "seam.two"}},
				{"ImmersivePortals.luau", {"immersive-portals-demo-1", "immersive-portals-demo-2"}},
				{"Teleport.luau", {"TeleportLobby", "TeleportArena"}},
				{"WormholeHub.luau", {"hub.meadow", "hub.dunes", "hub.lagoon", "hub.starfield"}},
				{"WormholeLightWorlds.luau", {"wormhole.near", "wormhole.far"}},
				{"WormholeLoop.luau", {"loop.one", "loop.two"}},
				{"WormholeWorlds.luau", {"wormhole.near", "wormhole.far"}},
			};
			return sets;
		}

		std::vector<std::string> WorldsOf(DemoKind kind, std::string_view name) {
			for (const WorldSet &set : WorldSets())
				if (kind == DemoKind::Script && set.Script == name) return set.Worlds;
			return {};
		}

		bool IsGame(DemoKind kind, std::string_view name) {
			return kind == DemoKind::Script &&
				   std::find(GAME_SCRIPT_DEMOS.begin(), GAME_SCRIPT_DEMOS.end(), name) !=
					   GAME_SCRIPT_DEMOS.end();
		}

		// The client half of a demo, `Rally.client.luau`, is no demo of its own.
		bool IsListed(DemoKind kind, const std::filesystem::path &path) {
			if (kind != DemoKind::Script) return path.extension() == ".aworld";
			if (path.stem().extension() == ".client") return false;
			if (path.extension() == ".luau") return true;
			if (path.extension() != ".js") return false;
			const std::string name = path.filename().string();
			return std::find(
					   JAVASCRIPT_SCRIPT_DEMOS.begin(), JAVASCRIPT_SCRIPT_DEMOS.end(), std::string_view(name)
				   ) != JAVASCRIPT_SCRIPT_DEMOS.end();
		}

		bool IsLeaf(std::string_view name) {
			if (name.empty()) {
				return false;
			}
			const std::filesystem::path path(name);
			return !path.is_absolute() && path.filename() == path && path != "." && path != "..";
		}
	}

	std::vector<std::string> DemoWorldsBeside(std::string_view world) {
		for (const WorldSet &set : WorldSets()) {
			std::vector<std::string> others = set.Worlds;
			if (std::erase(others, world) != 0) return others;
		}
		return {};
	}

	DemosLoader::DemosLoader(std::filesystem::path root)
		: Root_(root.empty() ? DefaultRoot() : std::move(root)) {}

	const std::filesystem::path &DemosLoader::Root() const {
		return Root_;
	}

	std::filesystem::path DemosLoader::Folder(std::string_view stem) const {
		return Root_ / stem;
	}

	std::filesystem::path DemosLoader::Resolve(DemoKind kind, std::string_view name) const {
		if (!IsLeaf(name) || !IsListed(kind, std::filesystem::path(name))) {
			return {};
		}

		const std::filesystem::path leaf(name);
		std::error_code failure;
		if (const auto own = Folder(leaf.stem().string()) / leaf;
			std::filesystem::is_regular_file(own, failure)) {
			return own;
		}
		// A script added to another demo is in that demo's folder.
		for (std::filesystem::directory_iterator folders(Root_, failure), end; folders != end && !failure;
			 folders.increment(failure)) {
			std::error_code absent;
			if (const auto path = folders->path() / leaf; std::filesystem::is_regular_file(path, absent)) {
				return path;
			}
		}
		return {};
	}

	std::vector<DemoEntry> DemosLoader::List(DemoKind kind) const {
		std::vector<DemoEntry> found;
		std::error_code failure;
		for (std::filesystem::directory_iterator folders(Root_, failure), end; folders != end && !failure;
			 folders.increment(failure)) {
			std::error_code unreadable;
			if (!folders->is_directory(unreadable)) continue;
			for (std::filesystem::directory_iterator entries(folders->path(), unreadable);
				 entries != end && !unreadable;
				 entries.increment(unreadable)) {
				std::string name = entries->path().filename().string();
				if (!entries->is_regular_file(unreadable) || !IsListed(kind, entries->path()) ||
					IsAdded(kind, name)) {
					continue;
				}
				found.push_back(
					DemoEntry{
						.Name = name,
						.Kind = kind,
						.Path = entries->path(),
						.Game = IsGame(kind, name),
						.Worlds = WorldsOf(kind, name),
					}
				);
			}
		}

		std::sort(found.begin(), found.end(), [](const DemoEntry &left, const DemoEntry &right) {
			return left.Name < right.Name;
		});
		return found;
	}

	std::vector<DemoEntry> DemosLoader::List() const {
		std::vector<DemoEntry> found = List(DemoKind::Script);
		std::vector<DemoEntry> worlds = List(DemoKind::World);
		found.insert(
			found.end(), std::make_move_iterator(worlds.begin()), std::make_move_iterator(worlds.end())
		);
		return found;
	}

	std::optional<DemoEntry> DemosLoader::Find(DemoKind kind, std::string_view name) const {
		const std::filesystem::path path = Resolve(kind, name);
		if (path.empty() || !IsListed(kind, path)) {
			return std::nullopt;
		}
		return DemoEntry{
			.Name = std::string(name),
			.Kind = kind,
			.Path = path,
			.Game = IsGame(kind, name),
			.Worlds = WorldsOf(kind, name)
		};
	}

	std::optional<DemoEntry> DemosLoader::Find(std::string_view name) const {
		std::optional<DemoEntry> script = Find(DemoKind::Script, name);
		return script ? script : Find(DemoKind::World, name);
	}

	std::vector<std::string> DemosLoader::Names() const {
		std::vector<std::string> names;
		for (DemoEntry &demo : List())
			names.push_back(std::move(demo.Name));
		const auto lower = [](char character) { return std::tolower(static_cast<unsigned char>(character)); };
		std::sort(names.begin(), names.end(), [&](const std::string &left, const std::string &right) {
			return std::lexicographical_compare(
				left.begin(), left.end(), right.begin(), right.end(), [&](char one, char other) {
					return lower(one) < lower(other);
				}
			);
		});
		return names;
	}

	std::filesystem::path DemosLoader::DefaultRoot() {
		const std::filesystem::path preferred = core::Paths::Assets() / DEMOS_DIRECTORY;
		std::error_code failure;
		if (std::filesystem::is_directory(preferred, failure)) {
			return preferred;
		}

		const std::filesystem::path sibling = core::Paths::Base().parent_path() / "assets" / DEMOS_DIRECTORY;
		failure.clear();
		return std::filesystem::is_directory(sibling, failure) ? sibling : preferred;
	}
}
