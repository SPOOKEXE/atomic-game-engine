#pragma once

// Demo assets that ship with the program, read from a folder beside it or from inside it.
//
// `builtin_demos/<demo>/assets/pillar.glb` in the repository is cooked to
// `<assets>/demoassets/<demo>/pillar.amesh`, and a scene names it
// `demoassets/<demo>/pillar.amesh`. The files are trusted as the shaders and
// fonts beside them are: whoever can change them can change the program. So
// there is no manifest and no signature here.
//
// The prefix belongs to these files alone. Whoever takes content from anywhere
// else has to refuse such a name with `IsPackagedName`, or a server could put
// its own bytes under a name the player trusts.
//
// @tier L8 · shared
// @since v0.28

#include <engine/assets/DeliveryProfile.hpp>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace engine::assets {

	// What every packaged name starts with.
	inline constexpr std::string_view PACKAGED_PREFIX = "demoassets/";

	// Whether a name, or the plain name of a variant, is reserved for packaged
	// files. True also for one that no file could have.
	bool IsPackagedName(std::string_view name);

	// The directory that holds `demoassets/`: the assets directory, or the one
	// staged beside a test. The assets directory when neither has it.
	std::filesystem::path PackagedRoot();

	// The file a packaged name is read from. The copy for `profile` comes first
	// and the plain one second. A program that ships as one file has no such file:
	// ask `HasPackaged` whether a name exists, and read it with `ReadPackaged`.
	//
	// A name may come from another machine's world, so one that would leave the
	// folder has no file.
	//
	// @param root The directory that holds `demoassets/`. Empty finds nothing.
	// @return The path, or nothing when the name is not packaged or has no file.
	std::optional<std::filesystem::path> FindPackaged(
		const std::filesystem::path &root,
		std::string_view name,
		DeliveryProfile profile = DeliveryProfile::Base
	);

	// Whether `ReadPackaged` has something to read.
	bool HasPackaged(
		const std::filesystem::path &root,
		std::string_view name,
		DeliveryProfile profile = DeliveryProfile::Base
	);

	// Reads the file `FindPackaged` answers, or the copy inside the program (`Bundle.hpp`).
	//
	// @return Its bytes, or nothing when there is neither or it cannot be read.
	std::optional<std::vector<std::byte>> ReadPackaged(
		const std::filesystem::path &root,
		std::string_view name,
		DeliveryProfile profile = DeliveryProfile::Base
	);
}
