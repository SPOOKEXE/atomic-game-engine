// Boxes and balls that say when what is in them is loaded, and who is let in.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scene.streamingregions")
TEST_DEPENDS("engine.scene.cellsimulation")
TEST_DEPENDS("engine.world.cellspace")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::world::CellCoordinate;
using engine::world::GroupCell;
using namespace engine::scene;

namespace {
	constexpr float STEP = 1.0f / 60.0f;

	// A street in cells of ten metres at y 0 to 10, with room under it.
	struct Town {
		Store World{"Town"};
		engine::ecs::Scheduler Systems;
		Entity Workspace;
		Entity Service;
		StreamingEventCursor Heard;

		explicit Town(std::shared_ptr<engine::world::CellSpill> spill = nullptr) {
			RegisterSceneComponents();
			RegisterSceneClasses();
			Workspace = InstallServices(World);
			Service = WorldStreamingServiceOf(World);
			Set(Service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
			Set(Service, "SimulationRange", 15.0f);
			Set(Service, "StreamingRange", 30.0f);
			Set(Service, "LeaveRange", 40.0f);
			Set(Service, "GraceSeconds", 0.5f);
			Set(Service, "Simulation", Name("UnloadWhenEmpty"));
			Set(Service, "Enabled", true);
			RegisterCellSimulationSystem(Systems, {.Viewed = false, .Spill = std::move(spill)});
		}

		template <class T> void Set(Entity instance, std::string_view property, const T &value) {
			REQUIRE(World.SetProperty(instance, Name(property), &value, sizeof(T)));
		}
		Entity Part(std::string_view name, const Vector3 &at, bool loose = false) {
			const Entity part = World.CreateInstance(Classes::Find(Name("Part")), name);
			REQUIRE(World.SetParent(part, Workspace));
			Set(part, "Position", at);
			Set(part, "Anchored", !loose);
			return part;
		}
		Entity Region(std::string_view load, bool group, const Vector3 &at, const Vector3 &size) {
			const Entity region = World.CreateInstance(StreamingRegionClass(), "Region");
			REQUIRE(World.SetParent(region, Workspace));
			World.Set(region, Transform{CFrame(at)});
			Set(region, "Size", size);
			Set(region, "Load", Name(load));
			Set(region, "Group", group);
			return region;
		}
		// A player whose body is one part.
		Entity Join(std::string_view name, const Vector3 &at) {
			const Entity player = AddPlayer(World, name);
			const Entity rig = World.CreateInstance(Classes::Find(Name("Model")), name);
			const Entity body = Part("HumanoidRootPart", at, true);
			REQUIRE(World.SetParent(body, rig));
			REQUIRE(World.SetParent(rig, Workspace));
			Character character;
			character.Root = body;
			World.Set(rig, character);
			PlayerCharacters roster;
			roster.Active = rig;
			World.Set(player, roster);
			return player;
		}
		Entity BodyOf(Entity player) const {
			return World.Get<Character>(CharacterOf(World, player))->Root;
		}
		void Put(Entity player, const Vector3 &at) {
			World.Set(BodyOf(player), Transform{CFrame(at)});
		}
		// Walks a body one tick and steps the world.
		void Walk(Entity player, const Vector3 &by, int ticks) {
			const Entity body = BodyOf(player);
			for (int tick = 0; tick < ticks; tick++) {
				const CFrame before = World.Get<Transform>(body)->Frame;
				World.Set(body, PreviousTransform{before});
				World.Set(body, Transform{CFrame(before.Position + by)});
				Run(1);
			}
		}
		Vector3 At(Entity player) const {
			return World.Get<Transform>(BodyOf(player))->Frame.Position;
		}
		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				Systems.Tick(World, STEP);
		}
		bool Here(Entity instance) const {
			return World.ClassOf(instance).IsValid();
		}
		uint32_t NumberOf(Entity region) const {
			return World.Get<StreamingRegion>(region)->Number;
		}
		// The events about regions since the last look.
		std::vector<StreamingEvent> News() {
			std::vector<StreamingEvent> news = TakeStreamingNews(World, Heard).Events;
			std::erase_if(news, [](const StreamingEvent &event) {
				return event.Kind < StreamingEventKind::PlayerEnteredRegion;
			});
			return news;
		}
	};

	std::vector<std::byte> Saved(const Store &store) {
		ByteWriter writer;
		REQUIRE(store.Save(writer));
		const auto bytes = writer.Bytes();
		return {bytes.begin(), bytes.end()};
	}
}

TEST_CASE("a region keeps its cells loaded until it is gone", "[scene][streaming][region]") {
	Town town;
	Store &store = town.World;
	const Entity kept = town.Part("kept", {205.0f, 5.0f, 5.0f}, true);
	const Entity beside = town.Part("beside", {225.0f, 5.0f, 5.0f});
	const Entity corner = town.Part("corner", {214.0f, 5.0f, 14.0f});
	const Entity still = town.Part("still", {305.0f, 5.0f, 5.0f}, true);
	(void)DeclareCells(store);
	// The ball touches the cell it is in. Its box touches the diagonal one too.
	const Entity ball = town.Region("Always", false, {205.0f, 5.0f, 5.0f}, {13.0f, 13.0f, 13.0f});
	town.Set(ball, "Shape", Name("Ball"));
	const Entity box = town.Region("Always", false, {305.0f, 5.0f, 5.0f}, {2.0f, 2.0f, 2.0f});
	town.Set(box, "Simulate", false);
	town.Run(60);
	CHECK(town.Here(kept));
	CHECK_FALSE(store.Has<Suspended>(kept));
	CHECK_FALSE(town.Here(beside));
	CHECK_FALSE(town.Here(corner));
	// The one told not to simulate is there and stands still.
	CHECK(town.Here(still));
	CHECK(store.Has<Suspended>(still));

	// It moves, and what it left goes.
	store.Set(ball, Transform{CFrame(Vector3{225.0f, 5.0f, 5.0f})});
	town.Run(4);
	CHECK(town.Here(beside));
	town.Run(60);
	CHECK_FALSE(town.Here(kept));
	town.Set(ball, "Enabled", false);
	town.Run(60);
	CHECK_FALSE(town.Here(beside));
	town.Set(ball, "Enabled", true);
	town.Run(4);
	CHECK(town.Here(beside));
	store.DestroyInstance(ball);
	store.DestroyInstance(box);
	town.Run(60);
	CHECK_FALSE(town.Here(beside));
	CHECK_FALSE(town.Here(still));

	// Properties refuse what no region can be.
	const Entity odd = town.Region("Always", false, {}, {1.0f, 1.0f, 1.0f});
	const Vector3 huge{1e9f, 1.0f, 1.0f};
	CHECK_FALSE(store.SetProperty(odd, Name("Size"), &huge, sizeof(huge)));
	const Name never("Never");
	CHECK_FALSE(store.SetProperty(odd, Name("Load"), &never, sizeof(never)));
	// And only so many count.
	for (uint32_t index = 0; index < engine::world::cell_limits::REGIONS + 4; index++)
		(void)town.Region("Always", false, {5.0f, 5.0f, 5.0f}, {1.0f, 1.0f, 1.0f});
	(void)NumberRegions(store);
	const StreamingRegions many = StreamingRegionsOf(store);
	CHECK(many.Rows.size() == engine::world::cell_limits::REGIONS);
	CHECK(many.Refused == 5);
}

TEST_CASE("only those who enter load a group", "[scene][streaming][region]") {
	namespace fs = std::filesystem;
	const fs::path root = fs::temp_directory_path() / "atomic-region-cells";
	std::error_code ignored;
	fs::remove_all(root, ignored);
	fs::create_directories(root);
	Town town(std::make_shared<engine::world::CellSpill>(engine::world::CellSpillSettings{.Root = root}));
	Store &store = town.World;
	// A street, and under it in the same cell a room with its floor at zero.
	const Entity street = town.Part("street", {105.0f, 9.0f, 5.0f});
	const Entity floor = town.Part("floor", {105.0f, 1.0f, 5.0f});
	const Entity rat = town.Part("rat", {106.0f, 2.0f, 5.0f}, true);
	Motion running;
	running.Linear = {0.0f, 0.0f, 3.0f};
	store.Set(rat, running);
	const Entity room = town.Region("Inside", true, {105.0f, 3.0f, 5.0f}, {10.0f, 6.0f, 10.0f});
	town.Set(room, "EntryMargin", 1.0f);
	(void)DeclareCells(store);
	const uint32_t number = town.NumberOf(room);
	REQUIRE(number != 0);
	CHECK(store.Get<CellMember>(floor)->Home == GroupCell(number));
	CHECK(store.Get<CellMember>(street)->Home == CellCoordinate{10, 0, 0});

	// Somebody on the street has the street and not the room.
	const Entity ada = town.Join("Ada", {105.0f, 9.5f, 5.0f});
	town.Run(60);
	CHECK(town.Here(street));
	CHECK_FALSE(town.Here(floor));
	CHECK_FALSE(town.Here(rat));
	// A lease over the same ground does not bring it either.
	StreamingLease lease;
	lease.Centre = {105.0f, 5.0f, 5.0f};
	lease.HalfExtent = {20.0f, 20.0f, 20.0f};
	REQUIRE(TakeStreamingLease(store, lease, 10.0f) != 0);
	town.Run(8);
	CHECK_FALSE(town.Here(floor));
	// One that names the room does.
	lease.Region = number;
	const uint32_t named = TakeStreamingLease(store, lease, 10.0f);
	town.Run(8);
	CHECK(town.Here(floor));
	REQUIRE(ReleaseStreamingLease(store, named, NULL_ENTITY));
	town.Run(60);
	CHECK_FALSE(town.Here(floor));
	(void)town.News();

	// They go down beside it. Not one step is taken in there before its floor is.
	town.Put(ada, {96.0f, 2.0f, 5.0f});
	town.Run(1);
	for (int tick = 0; tick < 60; tick++) {
		town.Walk(ada, {0.2f, 0.0f, 0.0f}, 1);
		if (town.At(ada).X >= 100.0f) CHECK(town.Here(floor));
	}
	CHECK(town.At(ada).X > 105.0f);
	// Its things come back as they were, under the same handles.
	CHECK(store.InstanceNameOf(rat) == Name("rat"));
	CHECK(store.Get<Motion>(rat)->Linear == running.Linear);
	CHECK_FALSE(store.Has<Suspended>(rat));
	std::vector<StreamingEvent> news = town.News();
	REQUIRE(news.size() == 2);
	CHECK(news[0].Kind == StreamingEventKind::RegionReady);
	CHECK(news[1].Kind == StreamingEventKind::PlayerEnteredRegion);
	CHECK((news[1].Player == ada && news[1].Region == room));
	CHECK(news[1].Coordinate == GroupCell(number));

	// A save goes on the same, and does not say again who is in there.
	const std::vector<std::byte> saved = Saved(store);
	Store again("Town");
	ByteReader reader(saved);
	REQUIRE(again.Load(reader));
	engine::ecs::Scheduler systems;
	RegisterCellSimulationSystem(systems, {});
	StreamingEventCursor late;
	(void)TakeStreamingNews(again, late);
	for (int tick = 0; tick < 8; tick++)
		systems.Tick(again, STEP);
	CHECK(TakeStreamingNews(again, late).Events.empty());
	CHECK(again.ClassOf(floor).IsValid());

	// They leave, and after the grace time so does the room.
	town.Put(ada, {60.0f, 2.0f, 5.0f});
	town.Run(8);
	news = town.News();
	REQUIRE(news.size() == 2);
	CHECK(news[0].Kind == StreamingEventKind::PlayerLeftRegion);
	CHECK(news[1].Kind == StreamingEventKind::RegionLeaving);
	CHECK(town.Here(floor));
	town.Run(60);
	CHECK_FALSE(town.Here(floor));
	CHECK(store.Resource<CellActivities>()->Find(GroupCell(number))->Spilled != nullptr);

	// A loose thing that falls in has it back first, whoever is there.
	const Entity stone = town.Part("stone", {103.0f, 9.0f, 5.0f}, true);
	Motion falling;
	falling.Linear = {0.0f, -60.0f, 0.0f};
	store.Set(stone, falling);
	town.Run(4);
	CHECK(town.Here(floor));
	store.DestroyInstance(stone);
	town.Run(80);
	REQUIRE_FALSE(town.Here(floor));

	// Without the region its contents are the grid's again, where they were.
	store.DestroyInstance(room);
	town.Put(ada, {105.0f, 9.5f, 5.0f});
	town.Run(8);
	CHECK(town.Here(floor));
	CHECK(store.Get<CellMember>(floor)->Home == CellCoordinate{10, 0, 0});
	CHECK(store.Resource<CellActivities>()->Find(GroupCell(number)) == nullptr);
	fs::remove_all(root, ignored);
}

TEST_CASE(
	"a player is held at the edge of a group that is not there for them", "[scene][streaming][region]"
) {
	Town town;
	Store &store = town.World;
	const Entity floor = town.Part("floor", {105.0f, 1.0f, 5.0f});
	const Entity vault = town.Region("Manual", true, {105.0f, 5.0f, 5.0f}, {10.0f, 10.0f, 10.0f});
	(void)DeclareCells(store);
	const Entity ada = town.Join("Ada", {95.0f, 5.0f, 5.0f});
	const Entity bob = town.Join("Bob", {95.0f, 5.0f, 8.0f});
	town.Run(60);
	CHECK_FALSE(town.Here(floor));
	// Nobody opens it by standing at the door.
	town.Walk(ada, {0.3f, 0.0f, 0.0f}, 30);
	CHECK(town.At(ada).X < 100.0f);
	CHECK(town.At(ada).X > 99.5f);
	CHECK_FALSE(town.Here(floor));
	CHECK_FALSE(IsRegionLoaded(store, {105.0f, 5.0f, 5.0f}, 1.0f, ada));

	// Opened for one, it is open to that one.
	REQUIRE(SetRegionLoaded(store, vault, bob, true));
	town.Run(8);
	CHECK(town.Here(floor));
	town.Walk(ada, {0.3f, 0.0f, 0.0f}, 10);
	CHECK(town.At(ada).X < 100.0f);
	town.Walk(bob, {0.3f, 0.0f, 0.0f}, 30);
	CHECK(town.At(bob).X > 103.0f);
	CHECK(IsRegionLoaded(store, {105.0f, 5.0f, 5.0f}, 1.0f, bob));
	// Put in the middle of it, the other stands still there.
	town.Put(ada, {105.0f, 5.0f, 2.0f});
	town.Walk(ada, {0.3f, 0.0f, 0.0f}, 10);
	CHECK(town.At(ada).X == 105.0f);
	REQUIRE(SetRegionLoaded(store, vault, NULL_ENTITY, true));
	town.Walk(ada, {0.3f, 0.0f, 0.0f}, 5);
	CHECK(town.At(ada).X > 106.0f);

	// A player on another machine waits for that machine too.
	store.Set(bob, RegionPasses{});
	const float before = town.At(bob).X;
	town.Walk(bob, {0.3f, 0.0f, 0.0f}, 5);
	CHECK(town.At(bob).X == before);
	RegionPasses passes;
	passes.Numbers[0] = town.NumberOf(vault);
	store.Set(bob, passes);
	town.Walk(bob, {0.3f, 0.0f, 0.0f}, 5);
	CHECK(town.At(bob).X > before);

	// One player has only so many, and only a `Manual` one is loaded so.
	const Entity other = town.Region("Inside", true, {505.0f, 5.0f, 5.0f}, {10.0f, 10.0f, 10.0f});
	CHECK_FALSE(SetRegionLoaded(store, other, bob, true));
	for (size_t index = 1; index < MAXIMUM_REGION_GRANTS; index++)
		REQUIRE(SetRegionLoaded(
			store, town.Region("Manual", true, {505.0f, 5.0f, 5.0f}, {1.0f, 1.0f, 1.0f}), bob, true
		));
	const Entity past = town.Region("Manual", true, {505.0f, 5.0f, 5.0f}, {1.0f, 1.0f, 1.0f});
	CHECK_FALSE(SetRegionLoaded(store, past, bob, true));
	REQUIRE(SetRegionLoaded(store, vault, bob, false));
	CHECK(SetRegionLoaded(store, past, bob, true));
}

TEST_CASE("a region keeps its number, and a copy gets its own", "[scene][streaming][region]") {
	Town town;
	Store &store = town.World;
	const Entity first = town.Region("Inside", true, {105.0f, 5.0f, 5.0f}, {10.0f, 10.0f, 10.0f});
	// What somebody made inside a thing that streams itself does nothing.
	const Entity car = store.CreateInstance(Classes::Find(Name("Model")), "car");
	REQUIRE(store.SetParent(car, town.Workspace));
	const Entity lost = town.Region("Always", true, {5.0f, 5.0f, 5.0f}, {4.0f, 4.0f, 4.0f});
	REQUIRE(store.SetParent(lost, car));
	REQUIRE(NumberRegions(store));
	CHECK_FALSE(NumberRegions(store));
	CHECK(town.NumberOf(first) == 1);
	const Entity copy = store.CloneInstance(first);
	REQUIRE(store.SetParent(copy, town.Workspace));
	REQUIRE(NumberRegions(store));
	CHECK(town.NumberOf(first) == 1);
	CHECK(town.NumberOf(copy) == 3);
	const StreamingRegions regions = StreamingRegionsOf(store);
	CHECK(regions.Rows.size() == 2);
	CHECK(regions.Refused == 1);
	// Each group has its declaration, empty as it is, and it goes with the region.
	REQUIRE(DeclareRegionGroups(store, regions));
	std::vector<CellCoordinate> declared;
	const auto read = [&] {
		declared.clear();
		store.EachChild(town.Service, [&](Entity row) {
			declared.push_back(store.Get<StreamingCellDeclaration>(row)->Coordinate);
		});
		std::sort(declared.begin(), declared.end());
	};
	read();
	CHECK(declared == std::vector<CellCoordinate>{GroupCell(1), GroupCell(3)});
	store.DestroyInstance(copy);
	REQUIRE(DeclareRegionGroups(store, StreamingRegionsOf(store)));
	read();
	CHECK(declared == std::vector<CellCoordinate>{GroupCell(1)});
}
