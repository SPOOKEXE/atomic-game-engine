#include <engine/datastore/Sqlite.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <random>
#include <sqlite3.h>
#include <string>
#include <system_error>
#include <vector>

TEST_SUITE_ID("engine.datastore.sqlite")
TEST_DEPENDS("engine.world.sharedstorefile")

namespace {
	using engine::core::Name;
	using engine::world::BusKind;
	using engine::world::DataStoreStatus;
	using engine::world::SharedStoreEntry;

	// A fresh directory per call. The random suffix keeps two processes
	// running this binary at once (agents, parallel runners) off one database.
	std::filesystem::path Scratch() {
		const std::filesystem::path root =
			std::filesystem::temp_directory_path() /
			("atomic-sqlite-datastore-" + std::to_string(std::random_device{}()));
		std::error_code ignored;
		std::filesystem::remove_all(root, ignored);
		return root;
	}

	struct SqliteHandle {
		sqlite3 *Handle = nullptr;
		~SqliteHandle() {
			if (Handle != nullptr) sqlite3_close(Handle);
		}
	};
}

TEST_CASE("SQLite datastore saves, loads, and atomically replaces an image", "[datastore][sqlite]") {
	const std::filesystem::path root = Scratch();
	auto adapter =
		engine::datastore::MakeSqliteDataStoreAdapter(root, engine::world::SharedStoreEnvironment::Live);
	const Name store("players");
	std::vector<SharedStoreEntry> loaded;
	std::string error;
	CHECK(adapter->Load(store, loaded, error) == DataStoreStatus::NotFound);

	const std::vector<SharedStoreEntry> first{
		{BusKind::DataStore, Name("score"), {std::byte{4}, std::byte{2}}, 1},
	};
	REQUIRE(adapter->Save(store, first, error) == DataStoreStatus::Ok);
	REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
	CHECK(loaded == first);
	CHECK(
		engine::datastore::SqliteDataStorePath(root, engine::world::SharedStoreEnvironment::Live) ==
		root / "live" / "datastores.sqlite3"
	);

	const std::vector<SharedStoreEntry> second{
		{BusKind::DataStore, Name("level"), {std::byte{9}}, 7},
	};
	REQUIRE(adapter->Save(store, second, error) == DataStoreStatus::Ok);
	REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
	CHECK(loaded == second);

	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);
}

TEST_CASE("SQLite datastore leaves the caller unchanged on malformed input", "[datastore][sqlite]") {
	const std::filesystem::path root = Scratch();
	auto adapter =
		engine::datastore::MakeSqliteDataStoreAdapter(root, engine::world::SharedStoreEnvironment::Mock);
	const std::vector<SharedStoreEntry> malformed{
		{BusKind::MemoryStore, Name("wrong"), {}, 0},
	};
	std::string error;
	CHECK(adapter->Save(Name("main"), malformed, error) == DataStoreStatus::Malformed);
	CHECK_FALSE(error.empty());
	CHECK_FALSE(
		std::filesystem::exists(
			engine::datastore::SqliteDataStorePath(root, engine::world::SharedStoreEnvironment::Mock)
		)
	);
}

TEST_CASE("SQLite datastore preserves the prior image when replacement fails", "[datastore][sqlite]") {
	const std::filesystem::path root = Scratch();
	auto adapter =
		engine::datastore::MakeSqliteDataStoreAdapter(root, engine::world::SharedStoreEnvironment::Live);
	const Name store("players");
	const std::vector<SharedStoreEntry> original{
		{BusKind::DataStore, Name("score"), {std::byte{4}, std::byte{2}}, 1},
	};
	std::string error;
	REQUIRE(adapter->Save(store, original, error) == DataStoreStatus::Ok);

	{
		SqliteHandle database;
		const std::string path =
			engine::datastore::SqliteDataStorePath(root, engine::world::SharedStoreEnvironment::Live)
				.string();
		REQUIRE(sqlite3_open(path.c_str(), &database.Handle) == SQLITE_OK);
		REQUIRE(
			sqlite3_exec(
				database.Handle,
				"CREATE TRIGGER reject_replacement BEFORE INSERT ON datastores "
				"BEGIN SELECT RAISE(ABORT, 'forced replacement failure'); END",
				nullptr,
				nullptr,
				nullptr
			) == SQLITE_OK
		);
	}

	const std::vector<SharedStoreEntry> replacement{
		{BusKind::DataStore, Name("level"), {std::byte{9}}, 2},
	};
	CHECK(adapter->Save(store, replacement, error) == DataStoreStatus::IoError);
	CHECK_FALSE(error.empty());

	std::vector<SharedStoreEntry> loaded;
	REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
	CHECK(loaded == original);
	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);
}

TEST_CASE("SQLite datastore observes external file and schema changes", "[datastore][sqlite]") {
	const auto root = Scratch();
	const auto environment = engine::world::SharedStoreEnvironment::Live;
	auto adapter = engine::datastore::MakeSqliteDataStoreAdapter(root, environment);
	const Name store("players");
	const std::vector<SharedStoreEntry> original{
		{BusKind::DataStore, Name("score"), {std::byte{1}}, 3},
	};
	const std::vector<SharedStoreEntry> replacement{
		{BusKind::DataStore, Name("score"), {std::byte{9}, std::byte{2}}, 11},
	};
	std::string error;
	std::vector<SharedStoreEntry> loaded;
	REQUIRE(adapter->Save(store, original, error) == DataStoreStatus::Ok);
	REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
	REQUIRE(loaded == original);
	const auto path = engine::datastore::SqliteDataStorePath(root, environment);

	SECTION("replacement and removal are visible to the same adapter") {
		const auto replacementRoot = root / "replacement";
		{
			auto writer = engine::datastore::MakeSqliteDataStoreAdapter(replacementRoot, environment);
			REQUIRE(writer->Save(store, replacement, error) == DataStoreStatus::Ok);
		}
		// Retain the old inode so a cached handle cannot accidentally pass by
		// continuing to read the previous image after the path is replaced.
		std::filesystem::rename(path, root / "previous.sqlite3");
		std::filesystem::rename(engine::datastore::SqliteDataStorePath(replacementRoot, environment), path);
		REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
		CHECK(loaded == replacement);
		REQUIRE(std::filesystem::remove(path));
		loaded = original;
		CHECK(adapter->Load(store, loaded, error) == DataStoreStatus::NotFound);
		CHECK(loaded == original);
		REQUIRE(adapter->Save(store, replacement, error) == DataStoreStatus::Ok);
		REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
		CHECK(loaded == replacement);
	}

	SECTION("missing schema refuses a load and a later save recreates it") {
		{
			SqliteHandle external;
			REQUIRE(sqlite3_open(path.string().c_str(), &external.Handle) == SQLITE_OK);
			REQUIRE(
				sqlite3_exec(
					external.Handle, "ALTER TABLE datastores RENAME TO archived", nullptr, nullptr, nullptr
				) == SQLITE_OK
			);
		}
		loaded = replacement;
		CHECK(adapter->Load(store, loaded, error) != DataStoreStatus::Ok);
		CHECK_FALSE(error.empty());
		CHECK(loaded == replacement);
		REQUIRE(adapter->Save(store, replacement, error) == DataStoreStatus::Ok);
		REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
		CHECK(loaded == replacement);
		{
			SqliteHandle external;
			REQUIRE(sqlite3_open(path.string().c_str(), &external.Handle) == SQLITE_OK);
			REQUIRE(
				sqlite3_exec(
					external.Handle,
					"DROP TABLE datastores; ALTER TABLE archived RENAME TO datastores",
					nullptr,
					nullptr,
					nullptr
				) == SQLITE_OK
			);
		}
		REQUIRE(adapter->Load(store, loaded, error) == DataStoreStatus::Ok);
		CHECK(loaded == original);
	}
	adapter.reset();
	std::filesystem::remove_all(root);
}
