#include <engine/assets/Signature.hpp>
#include <engine/game/PlayerAccount.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <set>

TEST_SUITE_ID("engine.game.playeraccount")

TEST_CASE("a key has one user id for good and a script can hold it", "[game][multiplayer]") {
	using namespace engine;
	std::set<int64_t> seen;
	for (int value = 0; value < 200; value++) {
		assets::PublicKey key;
		key.Value[static_cast<size_t>(value) % key.Value.size()] = static_cast<uint8_t>(value + 1);
		const int64_t id = game::UserIdOf(key);
		CHECK(id == game::UserIdOf(key));
		CHECK(id >= scene::FIRST_PROVED_USER_ID);
		CHECK(static_cast<int64_t>(static_cast<double>(id)) == id);
		CHECK(id < 2 * scene::FIRST_PROVED_USER_ID);
		seen.insert(id);
	}
	CHECK(seen.size() == 200);

	// Saved games are kept under this number. If it changes, they are lost.
	assets::PublicKey key;
	key.Value.fill(7);
	CHECK(game::UserIdOf(key) == 6'900'196'604'483'891);
}
