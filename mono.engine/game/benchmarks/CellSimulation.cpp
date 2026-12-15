// What resting cells and writing them down cost a server.
//
// The town is 32 by 32 cells of 32 m with one house in each: fifteen anchored
// walls and a loose crate, so 1,024 cells and 17,408 instances. Each step row
// is one look of `StepCellSimulation`, which runs every fourth tick. The record
// rows write one cell whose house moved, which is what a cell leaving the world
// costs before its rows go.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellRecord.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Bench.hpp>

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.bench.cellsimulation")

namespace cellsimulation_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using testing::Consume;

	constexpr int SIDE = 32;
	constexpr float CELL = 32.0f;
	constexpr size_t CELLS = static_cast<size_t>(SIDE) * SIDE;
	constexpr float TICK = 1.0f / 60.0f;
	// Looks of the step in one sample.
	constexpr int LOOKS = 16;

	[[noreturn]] void Refuse(const std::string &why) {
		std::cerr << "cell simulation bench: " << why << '\n';
		std::abort();
	}

	Entity Make(ecs::Store &store, std::string_view klass, std::string_view name, Entity parent) {
		const Entity made = store.CreateInstance(ecs::Classes::Find(Name(klass)), name);
		if (!store.SetParent(made, parent)) Refuse("no instance");
		return made;
	}

	template <class T> void Set(ecs::Store &store, Entity at, std::string_view property, const T &value) {
		if (!store.SetProperty(at, Name(property), &value, sizeof(T))) Refuse("no property");
	}

	// The town, simulating under one policy, with a lease that walks the street.
	struct Town {
		ecs::Store Store{"Town"};
		ecs::Scheduler Systems;
		std::vector<Entity> Houses;
		uint64_t Steps = 0;

		Town(std::string_view simulation, scene::CellRecorder record) {
			game::RegisterGameClasses();
			const Entity workspace = scene::InstallServices(Store);
			const Entity service = scene::WorldStreamingServiceOf(Store);
			Set(Store, service, "CellSize", Vector3{CELL, CELL, CELL});
			Set(Store, service, "SimulationRange", 48.0f);
			Set(Store, service, "StreamingRange", 96.0f);
			Set(Store, service, "LeaveRange", 128.0f);
			Set(Store, service, "GraceSeconds", 0.5f);
			Set(Store, service, "Simulation", Name(simulation));
			Set(Store, service, "Enabled", true);
			for (int x = 0; x < SIDE; x++)
				for (int z = 0; z < SIDE; z++) {
					const Entity house = Make(Store, "Model", "House", workspace);
					for (int part = 0; part < 16; part++) {
						const Entity wall = Make(Store, "Part", part == 15 ? "Crate" : "Wall", house);
						const Vector3 at{
							(static_cast<float>(x) + 0.5f) * CELL + static_cast<float>(part % 4) * 2.0f,
							4.0f + static_cast<float>(part / 4) * 2.0f,
							(static_cast<float>(z) + 0.5f) * CELL
						};
						Store.GetMutable<scene::Transform>(wall)->Frame.Position = at;
						Set(Store, wall, "Anchored", part != 15);
					}
					Houses.push_back(house);
				}
			(void)scene::DeclareCells(Store);
			game::CellRecordReport report;
			std::string error;
			if (record != nullptr && !game::OpenCellRecords(Store, "Town", {}, report, error)) Refuse(error);
			scene::RegisterCellSimulationSystem(Systems, {.Viewed = false, .Record = record});
			// Long enough for every cell nobody is near to rest, or to leave.
			for (int tick = 0; tick < 120; tick++)
				Systems.Tick(Store, TICK);
		}

		// One look of the step, with the lease `step` metres on. Up the street
		// and back.
		void Look(float step) {
			constexpr float LENGTH = static_cast<float>(SIDE) * CELL;
			const float along = std::fmod(static_cast<float>(Steps++) * step, 2.0f * LENGTH);
			if (step > 0.0f) {
				scene::StreamingLease lease;
				lease.Centre = {along < LENGTH ? along : 2.0f * LENGTH - along, 4.0f, LENGTH * 0.5f};
				lease.HalfExtent = {2.0f, 2.0f, 2.0f};
				if (scene::TakeStreamingLease(Store, lease, 0.1f) == 0) Refuse("no lease");
			}
			for (uint64_t tick = 0; tick < scene::CELL_SIMULATION_INTERVAL; tick++)
				Systems.Tick(Store, TICK);
			// Records the server would take each second go each look here, so
			// the ledger stays the size a running server keeps it.
			Consume(game::TakeCellRecords(Store).size());
		}
	};

	// One town for each row, kept until exit, so a row never measures another's
	// state.
	template <int Row> Town &TownFor(std::string_view simulation, scene::CellRecorder record = nullptr) {
		static std::unique_ptr<Town> kept;
		if (kept == nullptr) {
			kept = std::make_unique<Town>(simulation, record);
			if (std::atexit([] { kept.reset(); }) != 0) Refuse("no exit handler");
		}
		return *kept;
	}

	void Report(const char *row, Town &town) {
		size_t resting = 0;
		size_t stored = 0;
		if (const auto *cells = town.Store.Resource<scene::CellActivities>())
			for (const scene::CellActivity &cell : cells->Cells) {
				resting += cell.Ring == scene::CellRing::Resting ? 1 : 0;
				stored += cell.Ring == scene::CellRing::Stored ? 1 : 0;
			}
		std::cout << "detail\t" << row << "\tresting=" << resting << "\tstored=" << stored << '\n';
	}
}

using namespace cellsimulation_bench;

BENCH("StepCellSimulation · 1,024 cells · nobody near", LOOKS) {
	Town &town = TownFor<0>("SuspendWhenEmpty");
	static const bool said = (Report("nobody-near", town), true);
	Consume(said);
	for (int look = 0; look < LOOKS; look++)
		town.Look(0.0f);
}

BENCH("StepCellSimulation · 1,024 cells · a lease walking, cells resting", LOOKS) {
	Town &town = TownFor<1>("SuspendWhenEmpty");
	for (int look = 0; look < LOOKS; look++)
		town.Look(4.0f);
}

BENCH("StepCellSimulation · 1,024 cells · a lease walking, cells leaving in memory", LOOKS) {
	Town &town = TownFor<2>("PersistAndUnload");
	static const bool said = (Report("leaving", town), true);
	Consume(said);
	for (int look = 0; look < LOOKS; look++)
		town.Look(4.0f);
}

BENCH("StepCellSimulation · 1,024 cells · a lease walking, cells leaving with records", LOOKS) {
	Town &town = TownFor<3>("PersistAndUnload", game::RecordCell);
	for (int look = 0; look < LOOKS; look++)
		town.Look(4.0f);
}

BENCH_PER_ITEM("RecordCell · one cell, its house moved · 16 instances", 16) {
	Town &town = TownFor<4>("SuspendWhenEmpty", game::RecordCell);
	static size_t moves = 0;
	const Entity house = town.Houses[moves % town.Houses.size()];
	const Entity crate = town.Store.FindFirstChild(house, "Crate");
	auto &frame = town.Store.GetMutable<scene::Transform>(crate)->Frame;
	frame.Position.Y += (moves++ % 2 == 0) ? 0.5f : -0.5f;
	const auto *member = town.Store.Get<scene::CellMember>(house);
	if (member == nullptr) Refuse("a house with no cell");
	const Entity roots[]{house};
	if (!game::RecordCell(town.Store, member->Home, roots)) Refuse("a cell that may not leave");
	Consume(game::TakeCellRecords(town.Store).size());
}
