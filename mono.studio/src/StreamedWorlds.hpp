#pragma once

// The editor's side of streamed worlds: publishing bakes their cells, and a
// document that left its cells in bundles is made whole when it is opened.
//
// @tier client

#include <engine/world/Universe.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <studio/ContentSources.hpp>

namespace studio {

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

	// Puts back the cells that partitioned documents left in bundles, so that the
	// editor only ever edits and saves whole worlds. Waits for the content, and
	// does nothing when every world is whole already.
	//
	// @return False with `error` set when a cell could not be read. That world is
	//         then as its document was, and must not be edited.
	bool RestoreStreamedWorlds(
		engine::world::Universe &universe,
		std::span<const engine::world::WorldId> worlds,
		const ContentSources &content,
		std::string &error
	);
}
