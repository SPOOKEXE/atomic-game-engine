#pragma once

// Keeps the profiles of the people at this machine as files, one for each map and
// local player.
//
// A host that has a folder for them makes one keeper and tells it once a frame
// which world its player is in. A profile is read when its map is first seen and
// written a moment after it changes.
//
// @tier L8 · shared

#include <engine/inputactions/InputActions.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace engine::inputactions {

	// The file one map's profile is kept in. Told by the map's name alone, so an
	// updated map finds what was saved for the last one.
	std::string ProfileFileName(std::string_view map, uint8_t slot);

	// Loads and saves the profiles of one played world at a time.
	//
	// @since v0.28
	class ProfileKeeper {
	  public:
		// @param folder Where the files go. Made when the first one is written.
		explicit ProfileKeeper(std::filesystem::path folder) : Folder(std::move(folder)) {}

		// Writes what still waits.
		~ProfileKeeper() {
			Flush();
		}

		ProfileKeeper(const ProfileKeeper &) = delete;
		ProfileKeeper &operator=(const ProfileKeeper &) = delete;

		// Loads the profile of every player the world has gained, or of all of them
		// once the map has another name, and saves the ones that changed.
		//
		// @param world      Tells this world from the last. Any number that does.
		// @param nowSeconds Any clock that only rises.
		void Follow(uint64_t world, InputActions &actions, double nowSeconds);

		// Writes every change that waits, now.
		void Flush();

		// Why the last file could not be read or written, or empty.
		const std::string &Problem() const {
			return Trouble;
		}

	  private:
		struct Player {
			// Whether its file was looked for.
			bool Loaded = false;
			// Whether the file held something this build did not take, so it is put
			// aside before it is written over.
			bool KeepOld = false;
			// The revision of `SlotState` that is on disk or waits.
			uint32_t Revision = 0;
			// What waits to be written, and when.
			//@{
			std::optional<InputProfile> Waiting;
			double WriteAt = 0.0;
			//@}
		};

		void Load(uint8_t slot, InputActions &actions, bool renamed);
		void Write(uint8_t slot);
		void Report(std::string problem);

		std::filesystem::path Folder;
		std::array<Player, MAXIMUM_SLOTS> Players;
		uint64_t World = UINT64_MAX;
		uint32_t MapRevision = 0;
		std::string Map;
		std::string Signature;
		std::string Trouble;
	};
}
