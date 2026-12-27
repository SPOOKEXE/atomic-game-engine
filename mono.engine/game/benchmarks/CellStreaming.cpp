// What cutting a town into cells costs to bake, to open and to walk through.
//
// The town is 32 by 32 cells with one house of sixteen parts in each: 1,024
// cells, 17,408 placed instances. The `whole` rows are the same world without
// cells, which is what streaming has to be compared with.
//
// The `PrepareCell` rows are the ladder for checking bundles on workers. Where
// the two lines cross is the least number of arrivals `CellStreamer` hands to
// the pool.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/Universe.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.bench.cellstreaming")

namespace cellstreaming_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using game::CellFetch;
	using testing::Consume;

	constexpr int SIDE = 32;
	constexpr float CELL = 32.0f;
	constexpr size_t CELLS = static_cast<size_t>(SIDE) * SIDE;
	constexpr size_t INSTANCES = CELLS * 17;

	struct CellPool {
		CellPool() {
			parallel::Jobs::Stop();
		}
		~CellPool() {
			parallel::Jobs::Stop();
		}
	};
	const CellPool Workers;

	[[noreturn]] void Refuse(const std::string &why) {
		std::cerr << "cell streaming bench: " << why << '\n';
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

	void Fill(ecs::Store &store) {
		const Entity workspace = scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", Vector3{CELL, CELL, CELL});
		Set(store, service, "NearRange", 32.0f);
		Set(store, service, "StreamingRange", 128.0f);
		Set(store, service, "LeaveRange", 160.0f);
		Set(store, service, "GraceSeconds", 0.5f);
		Set(store, service, "Enabled", true);
		for (int x = 0; x < SIDE; x++)
			for (int z = 0; z < SIDE; z++) {
				const Entity house = Make(store, "Model", "House", workspace);
				for (int part = 0; part < 16; part++) {
					const Entity wall = Make(store, "Part", "Wall", house);
					const Vector3 at{
						(static_cast<float>(x) + 0.5f) * CELL + static_cast<float>(part % 4) * 2.0f,
						4.0f + static_cast<float>(part / 4) * 2.0f,
						(static_cast<float>(z) + 0.5f) * CELL
					};
					store.GetMutable<scene::Transform>(wall)->Frame.Position = at;
					for (const char *off : {"CanCollide", "CanQuery", "CanTouch"})
						Set(store, wall, off, false);
					Set(store, wall, "Anchored", true);
				}
			}
	}

	// Bakes every proxy, changed or not.
	void BakeProxies(ecs::Store &store, game::CellProxyReport &report) {
		game::CellProxyBaker baker(store, "Town", {}, {.All = true});
		while (baker.Done() < baker.Total())
			baker.Advance(64);
		std::string error;
		if (!baker.Finish(store, {}, error)) Refuse(error);
		report = baker.Report();
	}

	// The town baked, its documents, and its bundles on a shelf that answers at
	// once, so what is timed is the engine's work and not a disk.
	struct Town {
		world::Universe Universe;
		world::WorldId Id;
		game::CellBakeReport Report;
		std::string Whole;
		std::string Partitioned;
		// The partitioned document with a baked proxy for every cell and block.
		std::string StandIns;
		game::CellProxyReport Proxies;
		std::map<std::string, const game::BakedCell *, std::less<>> Shelf;
		std::map<uint64_t, const game::BakedCell *> Open;
		uint64_t Next = 1;
		game::CellSource Source;
		world::CellGrid Grid;
		std::vector<scene::StreamingCellDeclaration> Declared;

		Town() {
			game::RegisterGameClasses();
			parallel::Jobs::Start(0);
			Id = Universe.Create({.Name = Name("Town")});
			std::string error;
			Universe.Enter(Id, [&](ecs::Store &store) {
				Fill(store);
				scene::DeclareCells(store);
				scene::StreamingIndex index;
				scene::BuildStreamingIndex(store, index);
				for (const Entity row : index.Rows)
					Set(store, row, "Policy", Name("PresentationOnly"));
				if (!game::BakeCells(store, "Town", nullptr, Report, error)) Refuse(error);
				Grid = index.Grid;
				for (const game::BakedCell &cell : Report.Cells)
					Declared.push_back(*store.Get<scene::StreamingCellDeclaration>(cell.Row));
			});
			if (Report.Cells.size() != CELLS) Refuse("the wrong number of cells");
			for (const game::BakedCell &cell : Report.Cells)
				Shelf.emplace(cell.Content, &cell);
			const size_t most = std::numeric_limits<size_t>::max();
			Partitioned = game::WriteWorldDocument(Universe, Id, error, nullptr, most, true);
			Whole = game::WriteWorldDocument(Universe, Id, error, nullptr, most, false);
			Universe.Enter(Id, [&](ecs::Store &store) { BakeProxies(store, Proxies); });
			StandIns = game::WriteWorldDocument(Universe, Id, error, nullptr, most, true);
			Source = {
				[this](std::string_view name) { return Shelf.contains(name); },
				[this](std::string_view name) {
					Open.emplace(Next, Shelf.find(name)->second);
					return Next++;
				},
				[](uint64_t) { return CellFetch::Ready; },
				[this](uint64_t id) -> std::optional<std::vector<std::byte>> {
					const auto open = Open.find(id);
					if (open == Open.end()) return std::nullopt;
					auto bytes = open->second->Bytes;
					Open.erase(open);
					return bytes;
				},
				[this](uint64_t id) { Open.erase(id); },
			};
			std::cout << "detail\tcell-streaming\tcells=" << Report.Cells.size()
					  << "\tinstances=" << Report.Instances << "\twhole_bytes=" << Whole.size()
					  << "\tpartitioned_bytes=" << Partitioned.size() << "\tbundle_bytes=" << Report.Bytes
					  << "\tproxies=" << Proxies.Baked.size() << "\tproxy_bytes=" << Proxies.Bytes << '\n';
		}
	};

	template <class Kept> Kept &KeptUntilExit() {
		static std::unique_ptr<Kept> kept;
		if (kept == nullptr) {
			kept = std::make_unique<Kept>();
			if (std::atexit([] { kept.reset(); }) != 0) Refuse("no exit handler");
		}
		return *kept;
	}

	Town &TownOf() {
		return KeptUntilExit<Town>();
	}

	world::WorldId Read(world::Universe &universe, const std::string &document) {
		std::string error;
		const world::WorldId id = game::ReadWorldDocument(universe, document, {}, error);
		if (!id.IsValid()) Refuse(error);
		return id;
	}

	// A client holding the always-loaded part, with an eye to move about.
	template <bool STAND_INS> struct Walker {
		Town &Home = TownOf();
		world::Universe Universe;
		world::WorldId Id;
		game::CellStreamer Streamer;
		uint64_t Steps = 0;

		Walker() {
			Id = Read(Universe, STAND_INS ? Home.StandIns : Home.Partitioned);
			Universe.Enter(Id, [&](ecs::Store &store) {
				store.RemoveResource<game::CellPartition>();
				const Entity service = scene::WorldStreamingServiceOf(store);
				auto settings = *store.Get<scene::StreamingSettings>(service);
				settings.SceneryFromBundles = true;
				settings.FarPlaceholderRange = 384.0f;
				store.Set(service, settings);
				store.SetAdoptOnly(true);
			});
			for (int settle = 0; settle < 64; settle++)
				Look(0.0f);
			const game::CellStreamerState &state = Streamer.State();
			if (state.Wanted == 0) Refuse("nobody looks at anything");
			std::cout << "detail\tcell-walker\twanted=" << state.Wanted
					  << "\tactive_bytes=" << state.ActiveBytes << '\n';
		}

		// One tick, `step` metres on. Up the street and back.
		void Look(float step) {
			constexpr float LENGTH = static_cast<float>(SIDE) * CELL;
			const float along = std::fmod(static_cast<float>(Steps++) * step, 2.0f * LENGTH);
			Universe.Enter(Id, [&](ecs::Store &store) {
				store.AdvanceTick(1.0f / 60.0f);
				world::InterestSource eye;
				eye.Name = Name("camera");
				eye.Position = {along < LENGTH ? along : 2.0f * LENGTH - along, 4.0f, LENGTH * 0.5f};
				eye.NearRange = 32.0f;
				eye.EnterRange = 128.0f;
				eye.LeaveRange = 160.0f;
				Streamer.Tick(store, &Home.Source, {&eye, 1});
			});
		}
	};

	void PrepareMany(size_t cells, bool lanes) {
		Town &town = TownOf();
		std::vector<game::PreparedCell> prepared(cells);
		const auto prepare = [&](size_t begin, size_t end) {
			std::string error;
			for (size_t at = begin; at < end; at++)
				if (game::PrepareCell(
						town.Report.Cells[at].Bytes, town.Declared[at], town.Grid, true, prepared[at], error
					) != world::CellFailure::None)
					Refuse(error);
		};
		if (lanes)
			parallel::Jobs::For(cells, 1, prepare, 2);
		else
			prepare(0, cells);
		Consume(prepared.back().Bytes);
	}
}

using namespace cellstreaming_bench;

BENCH_PER_ITEM("AssignCells · 1,024 houses", CELLS) {
	Town &town = TownOf();
	town.Universe.Enter(town.Id, [](ecs::Store &store) { Consume(scene::AssignCells(store).Members); });
}

BENCH_PER_ITEM("BakeCells · 1,024 cells", CELLS) {
	Town &town = TownOf();
	town.Universe.Enter(town.Id, [](ecs::Store &store) {
		game::CellBakeReport report;
		std::string error;
		if (!game::BakeCells(store, "Town", nullptr, report, error)) Refuse(error);
		Consume(report.Bytes);
	});
}

BENCH_PER_ITEM("CellProxyBaker · 1,024 cells", CELLS) {
	Town &town = TownOf();
	town.Universe.Enter(town.Id, [](ecs::Store &store) {
		game::CellProxyBaker baker(store, "Town", {}, {.All = true});
		while (baker.Done() < baker.Total())
			baker.Advance(64);
		Consume(baker.Report().Bytes);
	});
}

BENCH_PER_ITEM("CellProxyBaker · 1,024 cells · nothing changed", CELLS) {
	Town &town = TownOf();
	town.Universe.Enter(town.Id, [&town](ecs::Store &store) {
		game::CellProxyBaker baker(store, "Town", {});
		// One with nothing large enough to see leaves no part behind, so it is always looked at again.
		const size_t unseen = static_cast<size_t>(
			std::ranges::count_if(town.Proxies.Baked, [](const game::BakedProxy &proxy) {
				return proxy.MeshContent.empty();
			})
		);
		if (baker.Total() != unseen)
			Refuse(std::to_string(baker.Total()) + " proxies out of date and not " + std::to_string(unseen));
		Consume(baker.Report().Unchanged);
	});
}

BENCH_PER_ITEM("Save · 17k instances · whole", INSTANCES) {
	Town &town = TownOf();
	std::string error;
	Consume(game::WriteWorldDocument(town.Universe, town.Id, error).size());
}

BENCH_PER_ITEM("Load · 17k instances · whole", INSTANCES) {
	world::Universe universe;
	Consume(Read(universe, TownOf().Whole).Index);
}

BENCH_PER_ITEM("Load · 17k instances · from 1,024 bundles", INSTANCES) {
	Town &town = TownOf();
	world::Universe universe;
	const world::WorldId id = Read(universe, town.Partitioned);
	universe.Enter(id, [&](ecs::Store &store) {
		game::CellOpenReport report;
		std::string error;
		if (!game::OpenStreamedWorld(store, "Town", &town.Source, [] { return true; }, false, report, error))
			Refuse(error);
		Consume(report.Loaded);
	});
}

BENCH_PER_ITEM("Load · always-loaded part alone", INSTANCES) {
	world::Universe universe;
	Consume(Read(universe, TownOf().Partitioned).Index);
}

BENCH_PER_ITEM("PrepareCell · 1 cell · serial", 1) {
	PrepareMany(1, false);
}
BENCH_PER_ITEM("PrepareCell · 2 cells · serial", 2) {
	PrepareMany(2, false);
}
BENCH_PER_ITEM("PrepareCell · 2 cells · lanes", 2) {
	PrepareMany(2, true);
}
BENCH_PER_ITEM("PrepareCell · 4 cells · serial", 4) {
	PrepareMany(4, false);
}
BENCH_PER_ITEM("PrepareCell · 4 cells · lanes", 4) {
	PrepareMany(4, true);
}
BENCH_PER_ITEM("PrepareCell · 64 cells · serial", 64) {
	PrepareMany(64, false);
}
BENCH_PER_ITEM("PrepareCell · 64 cells · lanes", 64) {
	PrepareMany(64, true);
}

BENCH("CellStreamer::Tick · standing · 1,024 cells declared", 64) {
	Walker<false> &walker = KeptUntilExit<Walker<false>>();
	for (int tick = 0; tick < 64; tick++)
		walker.Look(0.0f);
}

BENCH("CellStreamer::Tick · walking a metre a tick", 64) {
	Walker<false> &walker = KeptUntilExit<Walker<false>>();
	for (int tick = 0; tick < 64; tick++)
		walker.Look(1.0f);
}

BENCH("CellStreamer::Tick · standing · 1,024 cells with proxies", 64) {
	Walker<true> &walker = KeptUntilExit<Walker<true>>();
	for (int tick = 0; tick < 64; tick++)
		walker.Look(0.0f);
}

BENCH("CellStreamer::Tick · walking a metre a tick with proxies", 64) {
	Walker<true> &walker = KeptUntilExit<Walker<true>>();
	for (int tick = 0; tick < 64; tick++)
		walker.Look(1.0f);
}
