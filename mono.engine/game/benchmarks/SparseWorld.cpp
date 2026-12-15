// What a world of a million instances costs while one player walks a small part
// of it.
//
// Cells of 64 m with one house of fifteen walls and its model in each, sixteen
// instances a cell, over 3,969, 15,625 and 62,500 cells: 63 thousand, 250
// thousand and a million instances. The last is just under the 65,536 cells one
// world may declare. What is near the player is the same in all three, so a row
// that grows with the world is paying for what is far away.
//
// The walk is 4 m a look, so a cell comes and goes every sixteen looks.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Bench.hpp>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.bench.sparseworld")

namespace sparseworld_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using testing::Consume;

	constexpr float CELL = 64.0f;
	constexpr float TICK = 1.0f / 60.0f;
	constexpr int WALLS = 15;
	constexpr int LOOKS = 16;

	[[noreturn]] void Refuse(const std::string &why) {
		std::cerr << "sparse world bench: " << why << '\n';
		std::abort();
	}

	template <class T> void Set(ecs::Store &store, Entity at, std::string_view property, const T &value) {
		if (!store.SetProperty(at, Name(property), &value, sizeof(T))) Refuse("no property");
	}

	double SecondsSince(std::chrono::steady_clock::time_point from) {
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
	}

	// `Side` by `Side` cells, as a server holds them. With `Leaves` those nobody is
	// near leave the world.
	template <int Side, bool Leaves = false> struct Plain {
		ecs::Store Store{"Plain"};
		ecs::Scheduler Systems;
		game::CellStreamer Streamer;
		uint64_t Steps = 0;

		Plain() {
			game::RegisterGameClasses();
			const uint64_t before = parallel::ResidentBytes();
			auto started = std::chrono::steady_clock::now();
			const Entity workspace = scene::InstallServices(Store);
			const Entity service = scene::WorldStreamingServiceOf(Store);
			Set(Store, service, "CellSize", Vector3{CELL, CELL, CELL});
			Set(Store, service, "NearRange", 32.0f);
			Set(Store, service, "SimulationRange", 64.0f);
			Set(Store, service, "StreamingRange", 128.0f);
			Set(Store, service, "LeaveRange", 192.0f);
			Set(Store, service, "GraceSeconds", 0.5f);
			Set(Store, service, "MaxActiveCells", int32_t{65'536});
			Set(Store, service, "Simulation", Name(Leaves ? "UnloadWhenEmpty" : "SuspendWhenEmpty"));
			Set(Store, service, "Enabled", true);
			const ecs::ClassId model = ecs::Classes::Find(Name("Model"));
			const ecs::ClassId part = ecs::Classes::Find(Name("Part"));
			for (int x = 0; x < Side; x++)
				for (int z = 0; z < Side; z++) {
					const Entity house = Store.CreateInstance(model, "House");
					if (!Store.SetParent(house, workspace)) Refuse("no house");
					for (int index = 0; index < WALLS; index++) {
						const Entity wall = Store.CreateInstance(part, "Wall");
						if (!Store.SetParent(wall, house)) Refuse("no wall");
						Store.GetMutable<scene::Transform>(wall)->Frame.Position = {
							(static_cast<float>(x) + 0.5f) * CELL + static_cast<float>(index % 4) * 2.0f,
							4.0f + static_cast<float>(index / 4) * 2.0f,
							(static_cast<float>(z) + 0.5f) * CELL
						};
					}
				}
			const double built = SecondsSince(started);
			started = std::chrono::steady_clock::now();
			const scene::CellAssignment assigned = scene::DeclareCells(Store);
			const double declared = SecondsSince(started);
			if (assigned.Declared != static_cast<size_t>(Side) * Side) Refuse("the wrong number of cells");
			scene::RegisterCellSimulationSystem(Systems, {});
			started = std::chrono::steady_clock::now();
			for (int tick = 0; tick < 64; tick++)
				Systems.Tick(Store, TICK);
			const double settled = SecondsSince(started);
			const size_t instances = static_cast<size_t>(Side) * Side * (WALLS + 1);
			std::cout << "detail\tsparse-world\tcells=" << Side * Side << "\tinstances=" << instances
					  << "\tbuild_seconds=" << built << "\tdeclare_seconds=" << declared
					  << "\tfirst_64_ticks_seconds=" << settled
					  << "\tresident_megabytes=" << (parallel::ResidentBytes() - before) / 1'048'576 << '\n';
		}

		Vector3 Along(float step) {
			constexpr float LENGTH = 32.0f * CELL;
			const float along = std::fmod(static_cast<float>(Steps++) * step, 2.0f * LENGTH);
			const float middle = static_cast<float>(Side) * CELL * 0.5f;
			return {middle + (along < LENGTH ? along : 2.0f * LENGTH - along) - LENGTH * 0.5f, 4.0f, middle};
		}

		// One look of the resting step, with the player `step` metres on.
		void Rest(float step) {
			scene::StreamingLease lease;
			lease.Centre = Along(step);
			lease.HalfExtent = {2.0f, 2.0f, 2.0f};
			if (scene::TakeStreamingLease(Store, lease, 0.1f) == 0) Refuse("no lease");
			for (uint64_t tick = 0; tick < scene::CELL_SIMULATION_INTERVAL; tick++)
				Systems.Tick(Store, TICK);
		}

		// One tick of choosing and tracking cells.
		void Stream(float step) {
			Store.AdvanceTick(TICK);
			world::InterestSource eye;
			eye.Name = Name("camera");
			eye.Position = Along(step);
			eye.NearRange = 32.0f;
			eye.EnterRange = 128.0f;
			eye.LeaveRange = 192.0f;
			Streamer.Tick(Store, nullptr, {&eye, 1});
		}
	};

	template <int Side, bool Leaves = false> Plain<Side, Leaves> &PlainOf() {
		static std::unique_ptr<Plain<Side, Leaves>> kept;
		if (kept == nullptr) {
			kept = std::make_unique<Plain<Side, Leaves>>();
			if (std::atexit([] { kept.reset(); }) != 0) Refuse("no exit handler");
		}
		return *kept;
	}

	template <int Side, bool Leaves = false> void Rests() {
		for (int look = 0; look < LOOKS; look++)
			PlainOf<Side, Leaves>().Rest(4.0f);
	}
	// The same while a game makes a part and drops the last one each look.
	template <int Side> void Spawns() {
		static Entity last;
		Plain<Side> &plain = PlainOf<Side>();
		for (int look = 0; look < LOOKS; look++) {
			if (plain.Store.Alive(last)) plain.Store.Destroy(last);
			last = plain.Store.CreateInstance(ecs::Classes::Find(Name("Part")), "Shot");
			if (!plain.Store.SetParent(last, scene::WorkspaceOf(plain.Store))) Refuse("no shot");
			plain.Rest(4.0f);
		}
	}
	template <int Side> void Streams() {
		for (int look = 0; look < LOOKS; look++)
			PlainOf<Side>().Stream(4.0f);
	}
	template <int Side> void Subtrees() {
		std::vector<scene::StreamedSubtree> subtrees;
		scene::CollectStreamedSubtrees(PlainOf<Side>().Store, subtrees);
		Consume(subtrees.size());
	}
}

using namespace sparseworld_bench;

BENCH("StepCellSimulation and its four ticks · 63 thousand instances", LOOKS) {
	Rests<63>();
}
BENCH("StepCellSimulation and its four ticks · 250 thousand instances", LOOKS) {
	Rests<125>();
}
BENCH("StepCellSimulation and its four ticks · a million instances", LOOKS) {
	Rests<250>();
}

BENCH("The same, a part made and one dropped each look · 63 thousand instances", LOOKS) {
	Spawns<63>();
}
BENCH("The same, a part made and one dropped each look · 250 thousand instances", LOOKS) {
	Spawns<125>();
}
BENCH("The same, a part made and one dropped each look · a million instances", LOOKS) {
	Spawns<250>();
}

BENCH("CellStreamer::Tick · 63 thousand instances", LOOKS) {
	Streams<63>();
}
BENCH("CellStreamer::Tick · 250 thousand instances", LOOKS) {
	Streams<125>();
}
BENCH("CellStreamer::Tick · a million instances", LOOKS) {
	Streams<250>();
}

// Four cells leave the world for memory each look, while it empties.
BENCH("StepCellSimulation, cells leaving · 63 thousand instances", LOOKS) {
	Rests<63, true>();
}
BENCH("StepCellSimulation, cells leaving · 250 thousand instances", LOOKS) {
	Rests<125, true>();
}
BENCH("StepCellSimulation, cells leaving · a million instances", LOOKS) {
	Rests<250, true>();
}

// Reading the whole tree, which a server does once when it starts.
BENCH("CollectStreamedSubtrees · a million instances", 1) {
	Subtrees<250>();
}
