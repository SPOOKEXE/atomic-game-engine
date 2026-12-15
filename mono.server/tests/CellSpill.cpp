// The streaming cells a server puts on its disk are there while it runs, and a
// server that starts again has the authored world.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <server/Server.hpp>
#include <string>

TEST_SUITE_ID("server.cellspill")
TEST_DEPENDS("engine.world.cellspill")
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

	size_t CellsIn(const fs::path &root) {
		size_t cells = 0;
		for (const fs::directory_entry &entry : fs::recursive_directory_iterator(root))
			cells += entry.path().extension() == ".cell" ? 1 : 0;
		return cells;
	}
}

TEST_CASE("a server's cells are on its disk while it runs and no longer", "[server][streaming]") {
	const fs::path root = fs::temp_directory_path() / "atomic-server-cell-spill";
	std::error_code ignored;
	fs::remove_all(root, ignored);
	fs::create_directories(root / "spill");
	{
		engine::world::Universe universe;
		const engine::world::WorldId world = universe.Create({.Name = Name("Town"), .TickRate = 30.0});
		universe.Enter(world, [](Store &store) {
			engine::game::RegisterGameClasses();
			engine::scene::InstallServices(store);
			const Entity service = engine::scene::WorldStreamingServiceOf(store);
			Set(store, service, "CellSize", Vector3{16.0f, 16.0f, 16.0f});
			Set(store, service, "GraceSeconds", 0.0f);
			Set(store, service, "Simulation", Name("UnloadWhenEmpty"));
			Set(store, service, "Enabled", true);
			(void)Block(store, "Gate", {40.0f, 2.0f, 8.0f});
			(void)Block(store, "Well", {8.0f, 2.0f, 8.0f});
			(void)engine::scene::DeclareCells(store);
		});
		std::string error;
		REQUIRE(engine::game::SaveUniverse(universe, Name("Town"), {}, root / "town.auniverse", {}, error));
	}
	// What a run that crashed left there.
	const fs::path crashed = root / "spill" / "atomic-cell-spill-1-1";
	fs::create_directories(crashed);
	std::ofstream(crashed / "atomic-cell-spill.lock") << "";
	std::ofstream(crashed / "0.cell") << "old";

	server::Options options;
	options.GamePath = (root / "town.auniverse").string();
	options.MaximumTicks = 60;
	options.Unpaced = true;
	options.DataStoreRoot = root / "store";
	options.CellSpill.Root = root / "spill";
	{
		server::Server host;
		REQUIRE(host.Initialise(options));
		CHECK_FALSE(fs::exists(crashed));
		Entity gate;
		REQUIRE(host.Enter([&](Store &store) {
			gate = Find(store, "Gate");
			Set(store, gate, "Position", Vector3{41.0f, 2.0f, 8.0f});
			store.DestroyInstance(Find(store, "Well"));
			(void)Block(store, "Cart", {44.0f, 2.0f, 8.0f});
		}));
		(void)host.Run();
		REQUIRE(host.Enter([&](Store &store) {
			CHECK_FALSE(store.ClassOf(gate).IsValid());
			CHECK(store.Alive(gate));
		}));
		CHECK(CellsIn(root / "spill") == 1);
		REQUIRE(host.Enter([&](Store &store) {
			REQUIRE(engine::scene::ReadyCellAt(store, {41.0f, 2.0f, 8.0f}));
			CHECK(store.Get<engine::scene::Transform>(gate)->Frame.Position.X == 41.0f);
		}));
		host.Shutdown();
	}
	CHECK(fs::is_empty(root / "spill"));
	{
		server::Server host;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Enter([](Store &store) {
			REQUIRE(Find(store, "Gate") != engine::ecs::NULL_ENTITY);
			CHECK(store.Get<engine::scene::Transform>(Find(store, "Gate"))->Frame.Position.X == 40.0f);
			CHECK(Find(store, "Well") != engine::ecs::NULL_ENTITY);
			CHECK(Find(store, "Cart") == engine::ecs::NULL_ENTITY);
		}));
		host.Shutdown();
	}
	fs::remove_all(root, ignored);
}
