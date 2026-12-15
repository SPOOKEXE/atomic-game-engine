// A streamed world's cells come back after the server restarts, from the store
// beside the scripts' DataStore.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellRecord.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/DataStore.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <server/Server.hpp>
#include <string>

TEST_SUITE_ID("server.cellrecords")
TEST_DEPENDS("engine.game.cellrecord")
TEST_DEPENDS("server.project")
TEST_TIER("fast")

namespace {
	namespace fs = std::filesystem;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;

	template <class T> void Set(Store &store, Entity instance, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(instance, Name(property), &value, sizeof(T)));
	}

	Entity Block(Store &store, std::string_view name, const Vector3 &at) {
		const Entity part = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), name);
		REQUIRE(store.SetParent(part, engine::scene::WorkspaceOf(store)));
		Set(store, part, "Position", at);
		Set(store, part, "Anchored", true);
		return part;
	}

	Entity Find(const Store &store, std::string_view name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	}
}

TEST_CASE("a streamed world's cells are as they were after a restart", "[server][streaming]") {
	const fs::path root = fs::temp_directory_path() / "atomic-server-cell-records";
	std::error_code ignored;
	fs::remove_all(root, ignored);
	fs::create_directories(root);
	{
		engine::world::Universe universe;
		const engine::world::WorldId world = universe.Create({.Name = Name("Town"), .TickRate = 30.0});
		universe.Enter(world, [](Store &store) {
			engine::game::RegisterGameClasses();
			engine::scene::InstallServices(store);
			const Entity service = engine::scene::WorldStreamingServiceOf(store);
			Set(store, service, "CellSize", Vector3{16.0f, 16.0f, 16.0f});
			Set(store, service, "Simulation", Name("PersistAndUnload"));
			Set(store, service, "Enabled", true);
			(void)Block(store, "Gate", {40.0f, 2.0f, 8.0f});
			(void)Block(store, "Well", {8.0f, 2.0f, 8.0f});
			(void)engine::scene::DeclareCells(store);
		});
		std::string error;
		REQUIRE(engine::game::SaveUniverse(universe, Name("Town"), {}, root / "town.auniverse", {}, error));
	}
	server::Options options;
	options.GamePath = (root / "town.auniverse").string();
	options.MaximumTicks = 1;
	options.Unpaced = true;
	options.DataStoreRoot = root / "store";
	{
		server::Server host;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Enter([](Store &store) {
			Set(store, Find(store, "Gate"), "Position", Vector3{41.0f, 2.0f, 8.0f});
			store.DestroyInstance(Find(store, "Well"));
			(void)Block(store, "Cart", {44.0f, 2.0f, 8.0f});
		}));
		host.Shutdown();
	}
	CHECK(
		fs::is_regular_file(
			engine::world::DataStoreFilePath(
				root / "store", engine::world::SharedStoreEnvironment::Live, Name(server::CELL_RECORDS_STORE)
			)
		)
	);
	{
		server::Server host;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Enter([](Store &store) {
			REQUIRE(Find(store, "Gate") != engine::ecs::NULL_ENTITY);
			CHECK(store.Get<engine::scene::Transform>(Find(store, "Gate"))->Frame.Position.X == 41.0f);
			CHECK(Find(store, "Well") == engine::ecs::NULL_ENTITY);
			CHECK(Find(store, "Cart") != engine::ecs::NULL_ENTITY);
		}));
		// The scripts' own store holds none of it.
		CHECK(host.Worlds().SharedStoreEntries(engine::world::BusKind::DataStore).empty());
		host.Shutdown();
	}
	// Without a store to keep them in, a server starts from the world file.
	options.DataStoreRoot.clear();
	server::Server fresh;
	REQUIRE(fresh.Initialise(options));
	REQUIRE(fresh.Enter([](Store &store) { CHECK(Find(store, "Well") != engine::ecs::NULL_ENTITY); }));
	fresh.Shutdown();
	fs::remove_all(root, ignored);
}
