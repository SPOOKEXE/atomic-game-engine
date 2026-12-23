#pragma once

// The editor's side of streamed worlds: publishing bakes their cells, and a
// document that left its cells in bundles is made whole when it is opened.
//
// @tier client

#include <engine/world/Universe.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <studio/AssetGrounding.hpp>
#include <studio/ContentSources.hpp>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::game {
	class CellBaker;
	class CellProxyBaker;
}
namespace engine::delivery {
	class AssetClient;
}

namespace studio {

	// Writes a finished bake's bundles below `baked/` and then their names to the
	// rows, so a world never names a bundle that was not written.
	//
	// @return False with `error` set when a cell was refused, is left, or could
	//         not be written. Every row then names what it did before.
	bool FinishCellBake(
		engine::ecs::Store &store,
		engine::game::CellBaker &baker,
		const std::filesystem::path &baked,
		std::string_view world,
		std::string &error
	);

	class CommandLog;

	// One world's bake, a few cells a frame, so the editor keeps drawing.
	struct WorldBake {
		std::unique_ptr<engine::game::CellBaker> Baker;
		// The store it reads, by `Store::Identity`, and the edit history it was
		// begun at. An edit half way would put two worlds in one bake.
		uint64_t World = 0;
		uint64_t History = 0;
		// The name the world is baked under.
		std::string Place;
		// Whether the bundles are written and named, or only compared.
		bool Writes = false;

		WorldBake();
		~WorldBake();
		WorldBake(WorldBake &&) noexcept;
		WorldBake &operator=(WorldBake &&) noexcept;
	};

	// Starts a bake of what is declared now.
	WorldBake BeginWorldBake(engine::ecs::Store &store, std::string place, uint64_t history, bool writes);

	enum class WorldBakeStep : uint8_t {
		Working,
		Done,
		Failed,
	};

	// Goes on with a bake for about `seconds`, and writes it once every cell is
	// encoded.
	//
	// @param history The edit history now.
	// @param error   Why it failed. A bake that refused a cell goes on to the
	//                last one first, so its report names them all.
	WorldBakeStep StepWorldBake(
		WorldBake &bake,
		engine::ecs::Store &store,
		uint64_t history,
		const std::filesystem::path &baked,
		double seconds,
		std::string &error
	);

	// Whether this machine's content store has a file.
	bool IsStored(std::string_view name);

	// One world's proxies being baked (`game::CellProxyBaker`), a few a frame, out
	// of what this machine's content store holds.
	struct WorldProxyBake {
		struct Content;
		// What the bake reads, which has to outlast it.
		std::unique_ptr<Content> Source;
		std::unique_ptr<engine::game::CellProxyBaker> Baker;
		// As `WorldBake` has them.
		uint64_t World = 0;
		uint64_t History = 0;

		WorldProxyBake();
		~WorldProxyBake();
		WorldProxyBake(WorldProxyBake &&) noexcept;
		WorldProxyBake &operator=(WorldProxyBake &&) noexcept;
	};

	// Starts a bake of what is in the cells declared now.
	//
	// @param baked The folder the proxies are written below. One whose files are
	//              neither there nor in the content store is made again.
	// @param all   Makes the proxies that still match their cells again too.
	WorldProxyBake BeginProxyBake(
		engine::ecs::Store &store,
		std::string_view place,
		uint64_t history,
		const std::filesystem::path &baked,
		bool all
	);

	// Goes on with a bake for about `seconds`, and once every proxy is made writes
	// them below `baked/`. The world is only read.
	WorldBakeStep StepProxyBake(
		WorldProxyBake &bake,
		engine::ecs::Store &store,
		uint64_t history,
		const std::filesystem::path &baked,
		double seconds,
		std::string &error
	);

	// Puts the proxies of a bake that is done in the world and names them by their
	// cells. Run it inside a recording: each edit is recorded.
	bool FinishProxyBake(
		WorldProxyBake &bake,
		engine::ecs::Store &store,
		engine::world::WorldId world,
		CommandLog &commands,
		std::string &error
	);

	// Bakes the cells of every streamed world below a content store's `baked/`
	// folder, so the publish that follows carries them. Each cell's row records
	// the bundle it got and nothing else in the worlds changes.
	//
	// @param cells How many bundles were written.
	// @return False with `error` set when a cell was refused. Nothing may be
	//         published then, because the folder no longer matches the worlds.
	bool BakeStreamedWorlds(
		engine::world::Universe &universe,
		const std::filesystem::path &baked,
		size_t &cells,
		std::string &error
	);

	// The names of the bundles partitioned worlds wait for, once each.
	std::vector<std::string>
	MissingCellBundles(engine::world::Universe &universe, std::span<const engine::world::WorldId> worlds);

	// Bundles a worker fetched, and the client that knows the rest of the content.
	struct FetchedCells {
		std::unique_ptr<engine::delivery::AssetClient> Client;
		std::map<std::string, std::vector<std::byte>, std::less<>> Bundles;

		FetchedCells();
		~FetchedCells();
		FetchedCells(FetchedCells &&) noexcept;
		FetchedCells &operator=(FetchedCells &&) noexcept;
	};

	// Waits for bundles and touches no world, so a worker may. One that no source
	// has is left out, and `RestoreStreamedWorlds` says which cell wanted it.
	//
	// @param progress As for `FillStreamedWorld`.
	// @return False when `progress` gave up.
	bool FetchCellBundles(
		std::span<const std::string> names,
		const ContentSources &content,
		const std::function<bool(float)> &progress,
		FetchedCells &out
	);

	// Puts back the cells that partitioned documents left in bundles, so that the
	// editor only ever edits and saves whole worlds. Waits for the content, and
	// does nothing when every world is whole already.
	//
	// @param fetched Bundles already here, which are used up, or null.
	// @return False with `error` set when a cell could not be read. That world is
	//         then as its document was, and must not be edited.
	bool RestoreStreamedWorlds(
		engine::world::Universe &universe,
		std::span<const engine::world::WorldId> worlds,
		const ContentSources &content,
		std::string &error,
		FetchedCells *fetched = nullptr
	);

	// Puts one world's cells back from the bundles they were left in, and does
	// nothing for a world that is whole. Waits for the content, so a worker may
	// run it on a store of its own.
	//
	// @param place    The name the world was baked under.
	// @param progress Told how much of it is in, from zero to one, and asked
	//                 while it waits. False gives up.
	// @return False with `error` set, and then the store is as it was.
	bool FillStreamedWorld(
		engine::ecs::Store &store,
		std::string_view place,
		const ContentSources &content,
		const std::function<bool(float)> &progress,
		std::string &error
	);

	// How many of an export's files are cell bundles, and how many of those are
	// in.
	std::pair<size_t, size_t> CellBundlesIn(const AssetGrounding &grounding);
}
