#include "PlayKey.hpp"

#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <vector>

TEST_SUITE_ID("client.playkey")

TEST_CASE("a client plays under the same key next time and never under one in use", "[client][multiplayer]") {
	namespace fs = std::filesystem;
	const fs::path folder = engine::core::Paths::Base() / "play-key-test" / "identity";
	fs::remove_all(folder.parent_path());

	std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> mine{};
	std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> second{};
	{
		client::PlayKey first;
		REQUIRE(client::TakePlayKey(folder, first));
		REQUIRE(first.Seat);
		mine = first.Seed;
		client::PlayKey beside;
		REQUIRE(client::TakePlayKey(folder, beside));
		REQUIRE(beside.Seat);
		second = beside.Seed;
		CHECK(second != mine);
#ifndef _WIN32
		CHECK(
			(fs::status(folder / "play-key-1").permissions() &
			 (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none
		);
#endif
	}
	{
		client::PlayKey again;
		REQUIRE(client::TakePlayKey(folder, again));
		CHECK(again.Seed == mine);
		client::PlayKey beside;
		REQUIRE(client::TakePlayKey(folder, beside));
		CHECK(beside.Seed == second);
	}

	// A damaged file is put aside and not written over.
	std::ofstream(folder / "play-key-1") << "half a ke";
	{
		client::PlayKey fresh;
		REQUIRE(client::TakePlayKey(folder, fresh));
		CHECK(fresh.Seat);
		CHECK(fresh.Seed != mine);
		CHECK(fs::exists(folder / "play-key-1.damaged"));
	}

	// With every seat taken, and with no folder, the key ends with the run.
	std::vector<client::PlayKey> seated(client::PLAY_KEY_SEATS);
	for (client::PlayKey &key : seated) {
		REQUIRE(client::TakePlayKey(folder, key));
		CHECK(key.Seat);
	}
	client::PlayKey guest;
	REQUIRE(client::TakePlayKey(folder, guest));
	CHECK_FALSE(guest.Seat);
	client::PlayKey nowhere;
	REQUIRE(client::TakePlayKey({}, nowhere));
	CHECK_FALSE(nowhere.Seat);
	CHECK(nowhere.Seed != guest.Seed);
	fs::remove_all(folder.parent_path());
}
