#pragma once

// The key a person plays under, kept between runs.
//
// A server knows people by the key their client proves it holds
// (`game::UserIdOf`), so the key has to be the same next time. It is a file in
// the person's own folder, readable by them alone. Copied to another machine it
// is the same person there. Lost, it is a stranger.
//
// @tier L13 · client

#include <engine/assets/Signature.hpp>
#include <engine/parallel/FileLock.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>

namespace client {

	struct PlayKey {
		std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> Seed{};
		// Held for as long as the key is in use. Nothing when the key is not kept.
		std::optional<engine::parallel::FileLock> Seat;
	};

	// How many clients of one person have a key of their own at the same time.
	inline constexpr int PLAY_KEY_SEATS = 16;

	// Takes the first key in a folder that no other client has in use, and draws
	// it when there is none yet. So two clients started on one machine are two
	// people, and each is the same one next time.
	//
	// An empty folder path, a folder nobody can write and a seventeenth client get
	// a key that ends with the run.
	//
	// @return `false` when the system gives no random numbers.
	bool TakePlayKey(const std::filesystem::path &folder, PlayKey &out);
}
