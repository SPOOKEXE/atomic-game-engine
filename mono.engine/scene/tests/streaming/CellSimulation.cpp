// Which cells run, which stand still, and which are out of the world.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.scene.cellsimulation")
TEST_DEPENDS("engine.scene.worldstreaming")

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
using namespace engine::scene;

namespace {
	constexpr float STEP = 1.0f / 60.0f;

	// Cells of ten metres, run within fifteen metres of a lease and kept within
	// forty.
	struct RestingWorld {
		Store World{"Town"};
		engine::ecs::Scheduler Systems;
		Entity Workspace;
		Entity Service;

		explicit RestingWorld(
			std::string_view simulation, std::shared_ptr<engine::world::CellSpill> spill = nullptr
		) {
			RegisterSceneComponents();
			RegisterSceneClasses();
			Workspace = InstallServices(World);
			Service = WorldStreamingServiceOf(World);
			Set(Service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
			Set(Service, "SimulationRange", 15.0f);
			Set(Service, "StreamingRange", 30.0f);
			Set(Service, "LeaveRange", 40.0f);
			Set(Service, "GraceSeconds", 0.5f);
			Set(Service, "Simulation", Name(simulation));
			Set(Service, "Enabled", true);
			RegisterCellSimulationSystem(Systems, {.Viewed = true, .Spill = std::move(spill)});
		}

		template <class T> void Set(Entity instance, std::string_view property, const T &value) {
			REQUIRE(World.SetProperty(instance, Name(property), &value, sizeof(T)));
		}
		Entity Part(std::string_view name, const Vector3 &at, bool loose, Entity parent = NULL_ENTITY) {
			const Entity part = World.CreateInstance(Classes::Find(Name("Part")), name);
			REQUIRE(World.SetParent(part, parent == NULL_ENTITY ? Workspace : parent));
			Set(part, "Position", at);
			Set(part, "Anchored", !loose);
			return part;
		}
		// A source with the ranges of somebody playing, which a lease has none of.
		Entity Watch(const Vector3 &at) {
			const Entity camera = World.CreateInstance(Classes::Find(Name("Camera")), "eye");
			REQUIRE(World.SetParent(camera, Workspace));
			ActiveCamera active;
			active.Entity = camera;
			World.SetResource(active);
			Look(camera, at);
			return camera;
		}
		void Look(Entity camera, const Vector3 &at) {
			World.Set(camera, Transform{CFrame(at)});
		}
		uint32_t Lease(const Vector3 &at, float seconds) {
			StreamingLease lease;
			lease.Centre = at;
			lease.HalfExtent = {1.0f, 1.0f, 1.0f};
			return TakeStreamingLease(World, lease, seconds);
		}
		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				Systems.Tick(World, STEP);
		}
		bool Rests(Entity instance) const {
			return World.Has<Suspended>(instance);
		}
		const CellActivity *At(const CellCoordinate &cell) const {
			const auto *all = World.Resource<CellActivities>();
			return all == nullptr ? nullptr : all->Find(cell);
		}
	};

	std::vector<std::byte> Saved(const Store &store) {
		ByteWriter writer;
		REQUIRE(store.Save(writer));
		const auto bytes = writer.Bytes();
		return {bytes.begin(), bytes.end()};
	}
}

TEST_CASE(
	"a cell rests while nobody is near and goes on when somebody is", "[scene][streaming][simulation]"
) {
	RestingWorld town("SuspendWhenEmpty");
	Store &store = town.World;
	const Entity near = town.Part("near", {5.0f, 5.0f, 5.0f}, true);
	const Entity far = town.Part("far", {105.0f, 5.0f, 5.0f}, true);
	const Entity house = town.Part("house", {108.0f, 5.0f, 5.0f}, false);
	const Entity car = store.CreateInstance(Classes::Find(Name("Model")), "car");
	REQUIRE(store.SetParent(car, town.Workspace));
	const Entity wheel = town.Part("wheel", {205.0f, 5.0f, 5.0f}, true, car);
	const Entity hull = town.Part("hull", {206.0f, 5.0f, 5.0f}, true, car);
	(void)DeclareCells(store);
	const Entity eye = town.Watch({5.0f, 5.0f, 5.0f});
	town.Run(5);
	CHECK_FALSE(town.Rests(near));
	CHECK(town.Rests(far));
	CHECK_FALSE(town.Rests(house));
	CHECK(town.Rests(wheel));
	CHECK(town.Rests(hull));
	// It stays in the world, and what rests is said to nobody as an event when
	// it never ran.
	CHECK(store.ParentOf(far) == town.Workspace);
	CHECK(town.At({10, 0, 0})->Ring == CellRing::Resting);

	StreamingEventCursor cursor;
	(void)TakeStreamingNews(store, cursor);

	// A cell is kept running a little further out than it starts.
	town.Look(eye, {77.0f, 5.0f, 5.0f});
	town.Run(8);
	CHECK(town.Rests(far));
	town.Look(eye, {86.0f, 5.0f, 5.0f});
	town.Run(8);
	CHECK_FALSE(town.Rests(far));
	CHECK(town.Rests(near));
	town.Look(eye, {83.0f, 5.0f, 5.0f});
	town.Run(8);
	CHECK_FALSE(town.Rests(far));
	bool woke = false;
	for (const StreamingEvent &event : TakeStreamingNews(store, cursor).Events)
		if (event.Kind == StreamingEventKind::Resumed && event.Coordinate == CellCoordinate{10, 0, 0}) {
			woke = true;
			// It is owed nothing.
			CHECK(SecondsAway(store, event) == 0.0);
		}
	CHECK(woke);

	// A weld makes two subtrees one, whichever cell each is in.
	const Entity weld = store.CreateInstance(Classes::Find(Name("WeldConstraint")), "weld");
	REQUIRE(store.SetParent(weld, hull));
	WeldConstraint held;
	held.Part0 = hull;
	held.Part1 = far;
	store.Set(weld, held);
	town.Run(8);
	CHECK_FALSE(town.Rests(wheel));
	store.DestroyInstance(weld);
	town.Run(8);
	CHECK(town.Rests(wheel));

	// Moved by hand into a running cell, it runs. A copy of something resting
	// does not start out resting.
	store.Set(wheel, Transform{CFrame(Vector3{84.0f, 5.0f, 5.0f})});
	town.Run(4);
	CHECK_FALSE(town.Rests(wheel));
	const Entity copy = store.CloneInstance(near);
	town.Run(4);
	CHECK_FALSE(town.Rests(copy));

	// The same world from a save rests and wakes the same.
	Store again("Town");
	const std::vector<std::byte> saved = Saved(store);
	ByteReader reader(saved);
	REQUIRE(again.Load(reader));
	engine::ecs::Scheduler systems;
	RegisterCellSimulationSystem(systems, {.Viewed = true});
	// Somebody walks out and back, and both say the same on the same ticks.
	using Said = std::tuple<uint64_t, CellCoordinate, StreamingEventKind>;
	const auto walk = [&](Store &world, const auto &tick) {
		std::vector<Said> said;
		StreamingEventCursor heard;
		(void)TakeStreamingNews(world, heard);
		for (int step = 0; step < 120; step++) {
			const float x = 5.0f + 100.0f * static_cast<float>(step < 60 ? step : 120 - step) / 60.0f;
			world.Set(eye, Transform{CFrame(Vector3{x, 5.0f, 5.0f})});
			tick();
			for (const StreamingEvent &event : TakeStreamingNews(world, heard).Events)
				said.emplace_back(world.Time().Tick, event.Coordinate, event.Kind);
		}
		return said;
	};
	const std::vector<Said> replayed = walk(again, [&] { systems.Tick(again, STEP); });
	const std::vector<Said> lived = walk(store, [&] { town.Run(1); });
	CHECK(replayed.size() >= 4);
	CHECK(replayed == lived);
	CHECK(Saved(again) == Saved(store));

	// Nothing may rest any more, so nothing does.
	town.Set(town.Service, "Simulation", Name("AlwaysSimulate"));
	town.Run(4);
	CHECK_FALSE(town.Rests(near));
	CHECK_FALSE(store.HasResource<CellActivities>());
}

TEST_CASE(
	"a cell that was away has its tags and its collision group by name", "[scene][streaming][simulation]"
) {
	RestingWorld town("UnloadWhenEmpty");
	Store &store = town.World;
	const Entity crate = town.Part("crate", {105.0f, 5.0f, 5.0f}, true);
	const Entity ghost = town.Part("ghost", {106.0f, 5.0f, 8.0f}, true);
	const Entity stays = town.Part("stays", {5.0f, 5.0f, 5.0f}, true);
	(void)DeclareCells(store);
	for (const char *group : {"First", "Second"})
		REQUIRE(RegisterCollisionGroup(store, group) == CollisionGroupStatus::Ok);
	town.Set(crate, "CollisionGroup", Name("First"));
	town.Set(ghost, "CollisionGroup", Name("Second"));
	REQUIRE(AddTag(store, crate, Name("Kept")));
	REQUIRE(AddTag(store, stays, Name("Stays")));
	(void)town.Watch({5.0f, 5.0f, 5.0f});
	town.Run(56);
	REQUIRE(town.At({10, 0, 0})->Ring == CellRing::Stored);

	// Nothing in the world has the tag now, so its bit goes to another name, and the
	// groups are not what they were.
	for (int at = 0; at < 63; at++) {
		REQUIRE(AddTag(store, stays, Name("Other" + std::to_string(at))));
		if (at > 60) REQUIRE(RemoveTag(store, stays, Name("Other" + std::to_string(at))));
	}
	REQUIRE_FALSE(HasTag(store, stays, Name("Kept")));
	REQUIRE(RemoveCollisionGroup(store, "First") == CollisionGroupStatus::Ok);
	REQUIRE(SetCollisionGroupsCollidable(store, "Second", "Default", false) == CollisionGroupStatus::Ok);
	WakeEveryCell(store);
	REQUIRE(store.ClassOf(crate).IsValid());
	CHECK(TagsOf(store).Describe(store.Get<Tags>(crate)->Mask) == std::vector<Name>{Name("Kept")});
	const auto &groups = CollisionGroupsOf(store);
	CHECK(CollisionGroupOf(store, *store.Get<Collider>(crate)) == Name("Default"));
	CHECK(store.Get<Collider>(crate)->Mask == groups.MaskFor(0));
	CHECK(CollisionGroupOf(store, *store.Get<Collider>(ghost)) == Name("Second"));
	CHECK(store.Get<Collider>(ghost)->Mask == groups.MaskFor(groups.IndexOf(Name("Second"))));
	CHECK_FALSE(groups.Collidable(Name("Second"), Name("Default")));
}

TEST_CASE("a cell nobody is in range of leaves the world and comes back", "[scene][streaming][simulation]") {
	RestingWorld town("UnloadWhenEmpty");
	Store &store = town.World;
	const Entity near = town.Part("near", {5.0f, 5.0f, 5.0f}, true);
	const Entity crate = town.Part("crate", {105.0f, 5.0f, 5.0f}, true);
	const Entity floor = town.Part("floor", {105.0f, 1.0f, 5.0f}, false);
	const Entity kept = town.Part("kept", {205.0f, 1.0f, 5.0f}, false);
	(void)DeclareCells(store);
	for (const Entity row : [&] {
			 std::vector<Entity> rows;
			 store.EachChild(town.Service, [&](Entity child) { rows.push_back(child); });
			 return rows;
		 }())
		if (store.Get<StreamingCellDeclaration>(row)->Coordinate == CellCoordinate{20, 0, 0})
			town.Set(row, "Simulation", Name("SuspendWhenEmpty"));
	const Entity eye = town.Watch({5.0f, 5.0f, 5.0f});
	town.Run(16);
	CHECK(store.ClassOf(crate).IsValid());
	town.Run(40);
	CHECK(town.At({10, 0, 0})->Ring == CellRing::Stored);
	CHECK(town.At({10, 0, 0})->Instances == 2);
	for (const Entity gone : {crate, floor}) {
		CHECK(store.Alive(gone));
		CHECK_FALSE(store.ClassOf(gone).IsValid());
	}
	CHECK(store.ClassOf(kept).IsValid());
	CHECK_FALSE(IsRegionLoaded(store, {105.0f, 5.0f, 5.0f}, 1.0f));
	CHECK(IsRegionLoaded(store, {205.0f, 5.0f, 5.0f}, 1.0f));

	// The save holds it, and a world loaded from that gives it back.
	const std::vector<std::byte> saved = Saved(store);
	Store again("Town");
	ByteReader reader(saved);
	REQUIRE(again.Load(reader));
	WakeEveryCell(again);
	CHECK(again.InstanceNameOf(crate) == Name("crate"));
	CHECK_FALSE(again.Has<Suspended>(crate));

	// Something flying at it finds it there, still resting.
	store.Set(near, Transform{CFrame(Vector3{90.0f, 5.0f, 5.0f})});
	Motion flying;
	flying.Linear = {120.0f, 0.0f, 0.0f};
	store.Set(near, flying);
	town.Look(eye, {75.0f, 5.0f, 5.0f});
	town.Run(4);
	CHECK(store.ParentOf(crate) == town.Workspace);
	CHECK(store.Get<Transform>(crate)->Frame.Position == Vector3{105.0f, 5.0f, 5.0f});
	CHECK(town.Rests(crate));
	CHECK(store.Has<CellMember>(floor));

	// Somebody coming close has it running.
	town.Look(eye, {100.0f, 5.0f, 5.0f});
	town.Run(4);
	CHECK_FALSE(town.Rests(crate));
	CHECK(town.At({10, 0, 0})->Ring == CellRing::Running);

	// A lease is enough to bring a cell back.
	town.Look(eye, {5.0f, 5.0f, 5.0f});
	store.Set(near, Transform{CFrame(Vector3{5.0f, 5.0f, 5.0f})});
	store.Set(near, Motion{});
	town.Run(60);
	REQUIRE(town.At({10, 0, 0})->Ring == CellRing::Stored);
	REQUIRE(town.Lease({105.0f, 5.0f, 5.0f}, 1.0f) != 0);
	town.Run(4);
	CHECK_FALSE(town.Rests(crate));
	// And is gone with the lease.
	town.Run(100);
	CHECK(town.At({10, 0, 0})->Ring == CellRing::Stored);
	CHECK(store.Resource<StreamingLeases>()->Leases.empty());

	// A body arriving through a portal lands on the ground there, and none of
	// the cell rows it had where it left come with it.
	REQUIRE(store.Has<CellMember>(near));
	PortalBodyCopy copy;
	std::string failure;
	store.Set(near, Transform{CFrame(Vector3{105.0f, 8.0f, 5.0f})});
	REQUIRE(CapturePortalObject(store, near, copy, failure));
	store.Set(near, Transform{CFrame(Vector3{5.0f, 5.0f, 5.0f})});
	PortalBodyArrival arrival;
	REQUIRE(AdmitPortalBody(store, copy, arrival, failure));
	CHECK(town.At({10, 0, 0})->Ring == CellRing::Resting);
	CHECK(store.ParentOf(floor) == town.Workspace);
	CHECK(IsRegionLoaded(store, {105.0f, 5.0f, 5.0f}, 1.0f));
	CHECK_FALSE(store.Has<CellMember>(arrival.Root));
	CHECK(store.Get<Transform>(arrival.Root)->Frame.Position == Vector3{105.0f, 8.0f, 5.0f});
	store.DestroyInstance(arrival.Root);

	// Switching streaming off puts everything back.
	town.Set(town.Service, "Enabled", false);
	town.Run(4);
	CHECK(store.ParentOf(crate) == town.Workspace);
	CHECK_FALSE(town.Rests(crate));
}

TEST_CASE(
	"cells go to the disk of their run and none is lost when it fills", "[scene][streaming][simulation]"
) {
	namespace fs = std::filesystem;
	const fs::path root = fs::temp_directory_path() / "atomic-resting-cells";
	std::error_code ignored;
	fs::remove_all(root, ignored);
	fs::create_directories(root);
	const auto filesIn = [&] {
		size_t files = 0;
		for (const fs::directory_entry &entry : fs::recursive_directory_iterator(root))
			files += entry.path().extension() == ".cell" ? 1 : 0;
		return files;
	};
	const auto fill = [](RestingWorld &town) {
		std::vector<Entity> crates;
		for (int cell = 10; cell < 14; cell++) {
			crates.push_back(town.Part("crate", {static_cast<float>(cell) * 10.0f + 5.0f, 5.0f, 5.0f}, true));
			Motion moving;
			moving.Linear = {0.0f, static_cast<float>(cell), 0.0f};
			town.World.Set(crates.back(), moving);
		}
		(void)DeclareCells(town.World);
		return crates;
	};
	const auto out = [](const Store &store, Entity crate) { return !store.ClassOf(crate).IsValid(); };
	{
		const auto spill =
			std::make_shared<engine::world::CellSpill>(engine::world::CellSpillSettings{.Root = root});
		RestingWorld town("UnloadWhenEmpty", spill);
		const std::vector<Entity> crates = fill(town);
		const Entity eye = town.Watch({5.0f, 5.0f, 5.0f});
		town.Run(60);
		for (const Entity crate : crates)
			CHECK(out(town.World, crate));
		CHECK(filesIn() == 4);
		CHECK(town.At({10, 0, 0})->Contents.empty());
		REQUIRE(town.At({10, 0, 0})->Spilled != nullptr);

		// A save holds what is on the disk, and a world loaded from it puts it on
		// its own.
		const std::vector<std::byte> saved = Saved(town.World);
		Store again("Town");
		ByteReader reader(saved);
		REQUIRE(again.Load(reader));
		CHECK_FALSE(again.Resource<CellActivities>()->Find({10, 0, 0})->Contents.empty());
		engine::ecs::Scheduler systems;
		RegisterCellSimulationSystem(systems, {.Viewed = true, .Spill = spill});
		// The disk is written on another thread, which a busy machine keeps waiting.
		const auto givenUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		const auto written = [&] {
			return again.Resource<CellActivities>()->Find({10, 0, 0})->Contents.empty() && filesIn() == 8;
		};
		for (int tick = 0; tick < 8 || (!written() && std::chrono::steady_clock::now() < givenUp); tick++) {
			systems.Tick(again, STEP);
			if (tick >= 8) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(again.Resource<CellActivities>()->Find({10, 0, 0})->Contents.empty());
		CHECK(filesIn() == 8);
		WakeEveryCell(again);
		for (const Entity crate : crates)
			CHECK(again.InstanceNameOf(crate) == Name("crate"));

		// Back with the same handle, and as fast as it was.
		town.Look(eye, {95.0f, 5.0f, 5.0f});
		town.Run(4);
		REQUIRE_FALSE(out(town.World, crates[0]));
		CHECK(town.World.Get<Motion>(crates[0])->Linear == Vector3{0.0f, 10.0f, 0.0f});
		town.Run(4);
		// A file goes when the thread that wrote it lets go of it too, which may be later on a busy machine.
		for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			 filesIn() >= 4 && std::chrono::steady_clock::now() < end;)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		CHECK(filesIn() < 4);
	}
	// The run is over, and so is everything it put away.
	CHECK(fs::is_empty(root));
	{
		// Room for two of the four.
		const auto spill = std::make_shared<engine::world::CellSpill>(
			engine::world::CellSpillSettings{.Root = root, .MaximumBytes = 2'000}
		);
		RestingWorld town("UnloadWhenEmpty", spill);
		const std::vector<Entity> crates = fill(town);
		(void)town.Watch({5.0f, 5.0f, 5.0f});
		town.Run(200);
		size_t gone = 0;
		for (const Entity crate : crates)
			gone += out(town.World, crate) ? 1 : 0;
		INFO(spill->Statistics().Bytes);
		CHECK(gone > 0);
		CHECK(gone < crates.size());
		CHECK(spill->Statistics().Bytes <= 2'000);
	}
	{
		const auto spill =
			std::make_shared<engine::world::CellSpill>(engine::world::CellSpillSettings{.Root = root});
		RestingWorld town("UnloadWhenEmpty", spill);
		const std::vector<Entity> crates = fill(town);
		(void)town.Watch({5.0f, 5.0f, 5.0f});
		// One cell is out, so the run has a directory, and then it has not.
		std::vector<std::byte> first(8);
		const auto held = spill->Put(first);
		REQUIRE(held != nullptr);
		fs::remove_all(spill->Directory(), ignored);
		town.Run(200);
		for (const Entity crate : crates) {
			CHECK_FALSE(out(town.World, crate));
			CHECK(town.Rests(crate));
		}
		CHECK(spill->Statistics().Failures > 0);
	}
	fs::remove_all(root, ignored);
}
