// What a loaded world keeps and gives up when it becomes one shard.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.worldshard")
TEST_DEPENDS("engine.scene.cellsimulation")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::world::CellTable;
using namespace engine;

namespace {
	// Cells of ten metres, one body on each side of X zero, and one kept loaded.
	struct Town {
		Store World{"Town"};
		ecs::Scheduler Systems;
		Entity Workspace, Service, West, East, Kept, MainScript, EastScript;

		Town() {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			(void)script::ScriptClass();
			Workspace = scene::InstallServices(World);
			Service = scene::WorldStreamingServiceOf(World);
			Set(Service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
			Set(Service, "Enabled", true);
			West = Part("west", -5.0f);
			East = Part("east", 5.0f);
			Kept = Part("kept", 25.0f);
			Set(Kept, "StreamingMode", Name("AlwaysLoaded"));
			MainScript = Make("Script", "main", Workspace);
			EastScript = Make("Script", "door", East);
			(void)scene::AssignCells(World);
			scene::RegisterCellSimulationSystem(Systems, {});
		}

		template <class T> void Set(Entity row, std::string_view property, const T &value) {
			REQUIRE(World.SetProperty(row, Name(property), &value, sizeof(T)));
		}
		Entity Make(std::string_view kind, std::string_view name, Entity parent) {
			const Entity made = World.CreateInstance(Classes::Find(Name(kind)), name);
			REQUIRE(World.SetParent(made, parent));
			return made;
		}
		Entity Part(std::string_view name, float x) {
			const Entity part = Make("Part", name, Workspace);
			Set(part, "Position", Vector3{x, 5.0f, 5.0f});
			Set(part, "Anchored", false);
			return part;
		}
		bool Rests(Entity row) const {
			return World.Has<scene::Suspended>(row);
		}
		void Move(Entity row, float x) {
			World.Set(row, scene::Transform{CFrame(Vector3{x, 5.0f, 5.0f})});
			// One step offers it, and the next finds it still here.
			for (int tick = 0; tick < 8; tick++)
				Systems.Tick(World, 1.0f / 60.0f);
		}
	};

	CellTable HalvesOf(std::string_view name, std::string_view split = "x:0") {
		return *CellTable::Create(Name(name), *world::ParseCellSplit(split));
	}
}

TEST_CASE("a loaded world becomes one shard and stops what no other one takes", "[game][shards]") {
	const CellTable table = HalvesOf("Town");
	Town home, other;
	std::string error;
	const auto first = game::OpenWorldShard(home.World, table, 0, 1, error);
	const auto second = game::OpenWorldShard(other.World, table, 1, 2, error);
	INFO(error);
	REQUIRE(first.has_value());
	REQUIRE(second.has_value());
	CHECK(*first == *second);

	// Each cell is in one store, under the handle it was loaded with.
	CHECK(home.World.Alive(home.West));
	CHECK_FALSE(home.World.Alive(home.East));
	CHECK_FALSE(other.World.Alive(other.West));
	CHECK(other.World.Alive(other.East));
	CHECK(other.World.Alive(other.EastScript));
	CHECK(home.World.Create() != other.World.Create());

	// What is always loaded is in both and goes on in one, and so does the
	// script that runs the world.
	CHECK_FALSE(home.Rests(home.Kept));
	CHECK(other.Rests(other.Kept));
	CHECK_FALSE(home.World.Has<script::Disabled>(home.MainScript));
	CHECK(other.World.Has<script::Disabled>(other.MainScript));
	CHECK_FALSE(other.World.Has<script::Disabled>(other.EastScript));

	// A body stops where it got out, and goes on when it is put back.
	home.Move(home.West, 2.0f);
	CHECK(home.Rests(home.West));
	home.Move(home.West, -2.0f);
	CHECK_FALSE(home.Rests(home.West));
	CHECK_FALSE(other.Rests(other.East));
	// Nobody told it what ground there is, so it stops on the first centimetre.
	other.Move(other.East, -0.5f);
	CHECK(other.Rests(other.East));
	other.Move(other.East, 2.0f);
	CHECK_FALSE(other.Rests(other.East));
	other.Move(other.East, -2.0f);
	CHECK(other.Rests(other.East));
	CHECK(other.Rests(other.Kept));

	// A checkpoint is open already: nothing is dropped again and the digest is
	// the one it was opened with.
	core::ByteWriter saved;
	REQUIRE(other.World.Save(saved));
	Store back("Town");
	core::ByteReader reader(saved.Bytes());
	REQUIRE(back.Load(reader));
	CHECK(game::OpenWorldShard(back, table, 1, 3, error) == second);
	CHECK(back.Alive(other.East));
	CHECK(back.Has<scene::Suspended>(other.East));
	CHECK_FALSE(game::OpenWorldShard(back, table, 0, 1, error).has_value());
	CHECK_FALSE(game::OpenWorldShard(back, HalvesOf("Town", "x:0,9"), 1, 2, error).has_value());
}

TEST_CASE("a world that cannot be split says why and is left as it was", "[game][shards]") {
	const CellTable table = HalvesOf("Town");
	std::string error;
	const auto refused = [&](Town &town, std::string_view reason) {
		CHECK_FALSE(game::OpenWorldShard(town.World, table, 1, 2, error).has_value());
		INFO(error);
		CHECK(error.find(reason) != std::string::npos);
		CHECK(town.World.Alive(town.West));
		CHECK_FALSE(town.World.HasResource<scene::WorldShard>());
		CHECK_FALSE(town.World.HandlesSplit());
	};
	Town still;
	still.Set(still.Service, "Enabled", false);
	refused(still, "Enabled");

	Town moving;
	moving.Set(moving.Service, "OriginDistance", 5000.0f);
	refused(moving, "OriginDistance");

	Town joined;
	const Entity weld = joined.Make("WeldConstraint", "hinge", joined.Workspace);
	joined.Set(weld, "Part0", joined.West);
	joined.Set(weld, "Part1", joined.East);
	refused(joined, "hinge");

	// The same weld inside one shard, or between two parts that never move, is
	// nothing to refuse.
	joined.Set(joined.West, "Anchored", true);
	joined.Set(joined.East, "Anchored", true);
	CHECK(game::OpenWorldShard(joined.World, table, 1, 2, error).has_value());
	Town whole;
	CHECK_FALSE(game::OpenWorldShard(whole.World, table, 2, 3, error).has_value());
}

TEST_CASE("a box over the cut is in the shard its centre is in, with all that is in it", "[game][shards]") {
	// The box takes both bodies, and the weld between them crosses nothing.
	const auto build = [](Town &town) {
		const Entity box = town.Make("StreamingRegion", "house", town.Workspace);
		town.Set(box, "Position", Vector3{1.0f, 5.0f, 5.0f});
		town.Set(box, "Size", Vector3{18.0f, 10.0f, 10.0f});
		town.Set(box, "Group", true);
		const Entity weld = town.Make("WeldConstraint", "hinge", town.Workspace);
		town.Set(weld, "Part0", town.West);
		town.Set(weld, "Part1", town.East);
		(void)scene::AssignCells(town.World);
	};
	Town home, other;
	build(home);
	build(other);
	CellTable table = HalvesOf("Town");
	REQUIRE(table.PlaceGroups(scene::StreamingSpaceOf(home.World)));
	std::string error;
	const auto first = game::OpenWorldShard(home.World, table, 0, 1, error);
	const auto second = game::OpenWorldShard(other.World, table, 1, 2, error);
	INFO(error);
	REQUIRE(first.has_value());
	REQUIRE(second.has_value());
	CHECK(*first == *second);
	CHECK_FALSE(home.World.Alive(home.West));
	CHECK_FALSE(home.World.Alive(home.East));
	REQUIRE(other.World.Alive(other.West));
	REQUIRE(other.World.Alive(other.East));
	for (int tick = 0; tick < 4; tick++)
		other.Systems.Tick(other.World, 1.0f / 60.0f);
	CHECK_FALSE(other.Rests(other.West));
	CHECK_FALSE(other.Rests(other.East));

	// A box a script makes is owned by where its centre is.
	Town late;
	REQUIRE(game::OpenWorldShard(late.World, HalvesOf("Town"), 0, 1, error).has_value());
	for (const float middle : {1.0f, -1.0f}) {
		const Entity box = late.Make("StreamingRegion", "tent", late.Workspace);
		late.Set(box, "Position", Vector3{middle, 5.0f, 5.0f});
		late.Set(box, "Size", Vector3{18.0f, 10.0f, 10.0f});
		late.Set(box, "Group", true);
		for (int tick = 0; tick < 8; tick++)
			late.Systems.Tick(late.World, 1.0f / 60.0f);
		CHECK(late.Rests(late.West) == (middle > 0.0f));
		late.World.DestroyInstance(box);
	}
}
