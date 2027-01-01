#include <engine/assets/ContentHash.hpp>
#include <engine/game/PlayerAccount.hpp>
#include <engine/scene/Services.hpp>

#include <span>
#include <string_view>

namespace engine::game {
	namespace {
		// Both are part of what a saved key means. See `UserIdOf`.
		constexpr std::string_view DOMAIN_TAG = "atomic.player.user-id.1";
		constexpr int ROUNDS = 1024;
	}

	int64_t UserIdOf(const assets::PublicKey &key) {
		assets::Hasher hasher;
		hasher.Update(std::as_bytes(std::span(DOMAIN_TAG)));
		hasher.Update(std::as_bytes(std::span(key.Value)));
		assets::ContentHash digest = hasher.Finish();
		for (int round = 1; round < ROUNDS; round++) {
			hasher.Reset();
			hasher.Update(std::as_bytes(std::span(digest.Digest)));
			hasher.Update(std::as_bytes(std::span(key.Value)));
			digest = hasher.Finish();
		}
		uint64_t number = 0;
		for (size_t at = 0; at < sizeof(number); at++)
			number |= static_cast<uint64_t>(digest.Digest[at]) << (8 * at);
		constexpr auto FIRST = static_cast<uint64_t>(scene::FIRST_PROVED_USER_ID);
		return static_cast<int64_t>(FIRST | (number & (FIRST - 1)));
	}
}
