#pragma once

// The files of a program that ships as one file.
//
//     engine::assets::OpenBundle(engine::assets::LinkedBundle());
//
// `mono.build/Bundle.cmake` links two zip archives into such a program. `Files` holds
// what the engine opens by path: typefaces, shader sources, the demos, the icon. They are
// small, so they are unpacked once a version under the user's engine folder, and
// `core::Paths::Assets` names that place from then on. `Demos` holds the demo assets, which
// are hundreds of megabytes, so `ReadPackaged` takes each one out of the program as it is
// asked for and no copy is written.
//
// A development build links neither and reads what is staged beside it. A page links neither
// and fetches each demo asset from beside itself.
//
// @tier L8 · shared
// @since v0.29

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::assets {

	// Where the demo assets come from in a program that cannot hold them. Any thread may call
	// either, and `Read` returns once the bytes are here.
	struct RemoteDemos {
		bool (*Has)(std::string_view name) = nullptr;
		std::optional<std::vector<std::byte>> (*Read)(std::string_view name) = nullptr;
	};

	// The archives linked into a program. Both empty in one that was staged as a folder.
	struct BundleArchives {
		std::span<const std::byte> Files = {};
		std::span<const std::byte> Demos = {};
		// Asked for what `Demos` lacks. Both members or neither.
		RemoteDemos Remote = {};
	};

	// What was linked into the running program.
	BundleArchives LinkedBundle();

	// Makes a bundle the place this program reads its files from. Call it as the program
	// starts, before anything reads a file and only where no other assets folder was asked
	// for. A file that is missing or cut short is written again, so the folder may be deleted
	// at any time that no program runs.
	//
	// @param root Where the unpacked files of every version go. Empty means `BundleFolder`.
	// @return The folder of this version, or an empty path when `Files` is empty or could be
	//         unpacked nowhere.
	std::filesystem::path OpenBundle(const BundleArchives &bundle, const std::filesystem::path &root = {});

	// `~/Documents/atomic-game-engine/program-files`.
	std::filesystem::path BundleFolder();

	// Whether the open bundle's `Demos` or `Remote` has a file of this name.
	//
	// @threadsafe
	bool HasBundledDemo(std::string_view name);

	// Reads one file of the open bundle's `Demos`, or else of its `Remote`.
	//
	// @param name The name in the archive, such as `demoassets/IceThrone/pillar.amesh`.
	// @return Its bytes, or nothing when no bundle is open or it has no such file.
	// @threadsafe
	std::optional<std::vector<std::byte>> ReadBundledDemo(std::string_view name);
}
