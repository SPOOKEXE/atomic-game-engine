#include <engine/core/Name.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/SharedStoreFile.hpp>
#include <engine/world/SharedStores.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.world.sharedstores")

using engine::core::Name;
using engine::world::BusKind;
using engine::world::BusStatus;
using engine::world::Universe;

namespace {
	std::vector<std::byte> Bytes(std::string_view text) {
		const auto *first = reinterpret_cast<const std::byte *>(text.data());
		return {first, first + text.size()};
	}
}

TEST_CASE("shared store administration returns sorted copies", "[world][shared-stores]") {
	Universe universe;
	REQUIRE(universe.SetSharedStoreValue(BusKind::MemoryStore, Name("z"), Bytes("last")) == BusStatus::Ok);
	REQUIRE(universe.SetSharedStoreValue(BusKind::MemoryStore, Name("a"), Bytes("first")) == BusStatus::Ok);

	auto entries = universe.SharedStoreEntries(BusKind::MemoryStore);
	REQUIRE(entries.size() == 2);
	CHECK(entries[0].Key == Name("a"));
	CHECK(entries[1].Key == Name("z"));
	entries[0].Value.clear();

	std::vector<std::byte> held;
	CHECK(universe.Peek(BusKind::MemoryStore, Name("a"), &held) == BusStatus::Ok);
	CHECK(held == Bytes("first"));
}

TEST_CASE("admin datastore edits advance versions and remove by name", "[world][shared-stores]") {
	Universe universe;
	REQUIRE(
		universe.SetSharedStoreValue(BusKind::DataStore, Name("player:7"), Bytes("one")) == BusStatus::Ok
	);
	REQUIRE(
		universe.SetSharedStoreValue(BusKind::DataStore, Name("player:7"), Bytes("two")) == BusStatus::Ok
	);

	const auto entries = universe.SharedStoreEntries(BusKind::DataStore);
	REQUIRE(entries.size() == 1);
	CHECK(entries[0].Version == 2);
	CHECK(entries[0].Value == Bytes("two"));

	CHECK(universe.RemoveSharedStoreValue(BusKind::DataStore, Name("player:7")) == BusStatus::Ok);
	CHECK(universe.RemoveSharedStoreValue(BusKind::DataStore, Name("player:7")) == BusStatus::NotFound);
	CHECK(universe.SharedStoreEntries(BusKind::DataStore).empty());
}

TEST_CASE("only shared key value stores accept administration", "[world][shared-stores]") {
	Universe universe;
	CHECK(
		universe.SetSharedStoreValue(BusKind::Messaging, Name("key"), Bytes("value")) ==
		BusStatus::Unsupported
	);
	CHECK(universe.RemoveSharedStoreValue(BusKind::Teleport, Name("key")) == BusStatus::Unsupported);
	CHECK(universe.SharedStoreEntries(BusKind::Channel).empty());
}

TEST_CASE("shared store replacement preserves versions and refuses partial input", "[world][shared-stores]") {
	Universe universe;
	const std::vector<engine::world::SharedStoreEntry> replacement{
		{BusKind::DataStore, Name("a"), Bytes("one"), 4},
		{BusKind::DataStore, Name("b"), Bytes("two"), 9},
	};
	REQUIRE(universe.ReplaceSharedStoreEntries(BusKind::DataStore, replacement) == BusStatus::Ok);
	CHECK(universe.SharedStoreEntries(BusKind::DataStore) == replacement);

	auto invalid = replacement;
	invalid[1].Key = invalid[0].Key;
	CHECK(universe.ReplaceSharedStoreEntries(BusKind::DataStore, invalid) == BusStatus::Unsupported);
	CHECK(universe.SharedStoreEntries(BusKind::DataStore) == replacement);
}

TEST_CASE("a store is full at what its image can hold, and stays savable", "[world][shared-stores]") {
	Universe universe;
	const std::vector<std::byte> quarter(64u << 20);
	for (const char *key : {"a", "b", "c"})
		REQUIRE(universe.SetSharedStoreValue(BusKind::DataStore, Name(key), quarter) == BusStatus::Ok);

	// The fourth would leave no room for the framing, so nothing of it lands.
	CHECK(universe.SetSharedStoreValue(BusKind::DataStore, Name("d"), quarter) == BusStatus::Overflow);
	CHECK(universe.Peek(BusKind::DataStore, Name("d"), nullptr) == BusStatus::NotFound);
	// The other store has a cap of its own, and rewriting a value takes no room.
	CHECK(universe.SetSharedStoreValue(BusKind::MemoryStore, Name("d"), quarter) == BusStatus::Ok);
	CHECK(universe.SetSharedStoreValue(BusKind::DataStore, Name("a"), quarter) == BusStatus::Ok);

	std::vector<std::byte> image;
	std::string error;
	CHECK(
		engine::world::EncodeSharedStoreImage(
			BusKind::DataStore, universe.SharedStoreEntries(BusKind::DataStore), image, error
		) == engine::world::SharedStoreFileStatus::Ok
	);

	// Removing gives the room back, and a replacement is counted from new.
	CHECK(universe.RemoveSharedStoreValue(BusKind::DataStore, Name("a")) == BusStatus::Ok);
	CHECK(universe.SetSharedStoreValue(BusKind::DataStore, Name("d"), quarter) == BusStatus::Ok);
	CHECK(universe.SetSharedStoreValue(BusKind::DataStore, Name("e"), quarter) == BusStatus::Overflow);
	REQUIRE(universe.ReplaceSharedStoreEntries(BusKind::DataStore, {}) == BusStatus::Ok);
	CHECK(universe.SetSharedStoreValue(BusKind::DataStore, Name("e"), quarter) == BusStatus::Ok);
}
