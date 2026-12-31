// What resting cells and taking them out of the world cost a server.
//
// The town is 32 by 32 cells of 32 m with one house in each: fifteen anchored
// walls and a loose crate, so 1,024 cells and 17,408 instances. Each step row
// is one look of `StepCellSimulation`, which runs every fourth tick.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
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
		uint64_t Steps = 0;

		// @param simulation What a cell without a word of its own does.
		// @param cellar     Whether a group nobody is in hangs under the town, away in memory.
		explicit Town(std::string_view simulation, bool cellar = false) {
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
				}
			if (cellar) {
				const Entity region = Make(Store, "StreamingRegion", "Cellar", workspace);
				Set(Store, region, "Size", Vector3{40.0f, 8.0f, 80.0f});
				Set(Store, region, "CFrame", core::CFrame{Vector3{100.0f, -20.0f, 100.0f}});
				Set(Store, region, "Group", true);
				Set(Store, region, "Load", Name("Inside"));
				const Entity chest = Make(Store, "Part", "Chest", workspace);
				Store.GetMutable<scene::Transform>(chest)->Frame.Position = {100.0f, -20.0f, 100.0f};
				Set(Store, chest, "Anchored", true);
			}
			(void)scene::DeclareCells(Store);
			scene::RegisterCellSimulationSystem(Systems, {});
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
		}
	};

	// One town for each row, kept until exit, so a row never measures another's
	// state.
	template <int Row> Town &TownFor(std::string_view simulation, bool cellar = false) {
		static std::unique_ptr<Town> kept;
		if (kept == nullptr) {
			kept = std::make_unique<Town>(simulation, cellar);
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
	Town &town = TownFor<2>("UnloadWhenEmpty");
	static const bool said = (Report("leaving", town), true);
	Consume(said);
	for (int look = 0; look < LOOKS; look++)
		town.Look(4.0f);
}

BENCH("StepCellSimulation · 1,024 cells that always run · a lease walking, a cellar in memory", LOOKS) {
	Town &town = TownFor<3>("AlwaysSimulate", true);
	static const bool said = (Report("cellar", town), true);
	Consume(said);
	for (int look = 0; look < LOOKS; look++)
		town.Look(4.0f);
}

// A server's lobby, or the seconds after a join: the cells round the pad stay for each of them.
BENCH("StepCellSimulation · 1,024 cells · 8 players without a character", LOOKS) {
	Town &town = TownFor<4>("SuspendWhenEmpty");
	static const bool joined = [&] {
		const Entity pad = Make(town.Store, "SpawnLocation", "Pad", scene::WorkspaceOf(town.Store));
		town.Store.GetMutable<scene::Transform>(pad)->Frame.Position = {500.0f, 1.0f, 500.0f};
		for (int player = 0; player < 8; player++)
			if (scene::AddPlayer(town.Store, "Player" + std::to_string(player)) == ecs::NULL_ENTITY)
				Refuse("no player");
		return true;
	}();
	Consume(joined);
	for (int look = 0; look < LOOKS; look++)
		town.Look(0.0f);
}
