// How long a viewer waits for the cells around it, by where their bundles are.
//
// The town is 32 by 32 cells of 32 m with a house of sixteen parts in each, baked
// and published signed, the way Studio does it. A viewer in the middle of it wants
// everything within 128 m. Four rows:
//
// - `cold`: nothing on this machine. Every bundle comes from the signed store, is
//   checked, and is written to the disk cache.
// - `disk`: a new program with that cache.
// - `let go`: the same program after it went away for longer than the grace time,
//   so the cells were destroyed and come from the disk cache again.
// - `in grace`: back before the grace time was over. The cells are still built, and
//   that is the only decoded copy kept: nothing holds a parsed cell that is not live.
//
// The store is a directory, so no row holds a network, and the kernel has the
// files of all of them in memory.

#include <engine/assets/Signature.hpp>
#include <engine/core/Name.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <cdn/Publisher.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("unified.bench.cellcache")

namespace cell_cache_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using Clock = std::chrono::steady_clock;
	namespace fs = std::filesystem;

	constexpr int SIDE = 32;
	constexpr float CELL = 32.0f;
	constexpr float MIDDLE = static_cast<float>(SIDE) * CELL * 0.5f;
	constexpr float RANGE = 128.0f;
	constexpr float GRACE = 0.5f;
	constexpr int TRIALS = 11;

	void Require(bool accepted, const std::string &why) {
		if (!accepted) throw std::runtime_error("cell cache bench: " + why);
	}

	template <class T> void Set(ecs::Store &store, Entity at, std::string_view property, const T &value) {
		Require(store.SetProperty(at, Name(property), &value, sizeof(T)), std::string(property));
	}

	Entity Make(ecs::Store &store, std::string_view klass, std::string_view name, Entity parent) {
		const Entity made = store.CreateInstance(ecs::Classes::Find(Name(klass)), name);
		Require(store.SetParent(made, parent), "no instance");
		return made;
	}

	void Fill(ecs::Store &store) {
		const Entity workspace = scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", Vector3{CELL, CELL, CELL});
		Set(store, service, "NearRange", 32.0f);
		Set(store, service, "StreamingRange", RANGE);
		Set(store, service, "LeaveRange", RANGE + CELL);
		Set(store, service, "GraceSeconds", GRACE);
		Set(store, service, "Enabled", true);
		for (int cell = 0; cell < SIDE * SIDE; cell++) {
			const Entity house = Make(store, "Model", "House", workspace);
			for (int part = 0; part < 16; part++) {
				const Entity wall = Make(store, "Part", "Wall", house);
				store.GetMutable<scene::Transform>(wall)->Frame.Position = {
					(static_cast<float>(cell % SIDE) + 0.5f) * CELL + static_cast<float>(part % 4) * 2.0f,
					4.0f + static_cast<float>(part / 4) * 2.0f,
					(static_cast<float>(cell / SIDE) + 0.5f) * CELL
				};
				for (const char *off : {"CanCollide", "CanQuery", "CanTouch"})
					Set(store, wall, off, false);
				Set(store, wall, "Anchored", true);
			}
		}
	}

	// The town baked and published, and the document a viewer opens.
	struct Town {
		fs::path Root =
			fs::temp_directory_path() / ("bench-cell-cache-" + std::to_string(parallel::CurrentProcessId()));
		std::string Document;
		delivery::DeliverySettings Settings;

		Town() {
			game::RegisterGameClasses();
			fs::create_directories(Root);
			world::Universe universe;
			const auto id = universe.Create({.Name = Name("Town")});
			game::CellBakeReport baked;
			std::string error;
			universe.Enter(id, [&](ecs::Store &store) {
				Fill(store);
				scene::DeclareCells(store);
				scene::StreamingIndex index;
				scene::BuildStreamingIndex(store, index);
				for (const Entity row : index.Rows)
					Set(store, row, "Policy", Name("PresentationOnly"));
				Require(game::BakeCells(store, "Town", nullptr, baked, error), error);
			});
			Document = game::WriteWorldDocument(
				universe, id, error, nullptr, std::numeric_limits<size_t>::max(), true
			);
			Require(!Document.empty(), error);
			Require(game::WriteBakedCells(Root / "content", "Town", baked, error), error);

			const auto key = assets::SigningKey::FromSeed(std::array<std::byte, 32>{});
			Require(key.has_value(), "no key");
			const auto published = cdn::Publish(Root / "content", Root / "store", *key);
			Require(published && published->Refused == 0, "the town was not published");
			Settings.Publisher = key->Public();
			Settings.CachePath = Root / "cache";
			Settings.Sources.push_back(
				{.Name = "store",
				 .Kind = delivery::SourceKind::Directory,
				 .Location = (Root / "store").string()}
			);
			std::cout << "detail\tcell-cache\tcells=" << baked.Cells.size()
					  << "\tbundle_bytes=" << baked.Bytes << "\tpublished_bytes=" << published->StoredBytes
					  << "\tbundles=" << published->Bundles << '\n';
		}
		~Town() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
	};

	// What one wait cost.
	struct Wait {
		double Milliseconds = 0.0;
		double LongestTick = 0.0;
		uint64_t Ticks = 0;
		uint64_t Hits = 0;
		uint64_t Misses = 0;
		uint64_t Bytes = 0;
		uint64_t Prepared = 0;
		uint32_t Cells = 0;
	};

	// A client that has the always-loaded part and nothing else.
	struct Viewer {
		world::Universe Universe;
		world::WorldId Id;
		std::unique_ptr<delivery::AssetClient> Content;
		game::CellStreamer Streamer;

		explicit Viewer(const Town &town) : Content(delivery::MakeAssetClient(town.Settings)) {
			Require(Content != nullptr, "no delivery client");
			std::string error;
			Id = game::ReadWorldDocument(Universe, town.Document, {}, error);
			Require(Id.IsValid(), error);
			Universe.Enter(Id, [&](ecs::Store &store) {
				store.RemoveResource<game::CellPartition>();
				const Entity service = scene::WorldStreamingServiceOf(store);
				auto settings = *store.Get<scene::StreamingSettings>(service);
				settings.SceneryFromBundles = true;
				store.Set(service, settings);
				store.SetAdoptOnly(true);
			});
		}

		uint32_t Live() const {
			return Streamer.State().Cells[static_cast<size_t>(world::CellState::Active)];
		}

		void Look(float x) {
			(void)Content->Pump();
			Universe.Enter(Id, [&](ecs::Store &store) {
				store.AdvanceTick(1.0f / 60.0f);
				world::InterestSource eye;
				eye.Name = Name("camera");
				eye.Position = {x, 4.0f, MIDDLE};
				eye.NearRange = 32.0f;
				eye.EnterRange = RANGE;
				eye.LeaveRange = RANGE + CELL;
				const game::CellSource source = game::CellSourceOf(*Content);
				Streamer.Tick(store, &source, {&eye, 1});
			});
		}

		// Looks at the middle of the town until every wanted cell is there.
		Wait Arrive() {
			Wait wait;
			const auto before = Content->Counters();
			const uint64_t prepared = Streamer.Counters().Prepared;
			const auto began = Clock::now();
			auto last = began;
			do {
				Look(MIDDLE);
				const auto now = Clock::now();
				wait.LongestTick =
					std::max(wait.LongestTick, std::chrono::duration<double, std::milli>(now - last).count());
				last = now;
				Require(++wait.Ticks < 100'000, "the cells never came");
				Require(Streamer.State().Refused == 0, "a budget kept a cell out");
			} while (Streamer.State().Wanted == 0 || Live() < Streamer.State().Wanted);
			wait.Milliseconds = std::chrono::duration<double, std::milli>(last - began).count();
			wait.Hits = Content->Counters().CacheHits - before.CacheHits;
			wait.Misses = Content->Counters().CacheMisses - before.CacheMisses;
			wait.Bytes = Content->Counters().TransferredBytes - before.TransferredBytes;
			wait.Prepared = Streamer.Counters().Prepared - prepared;
			wait.Cells = Live();
			return wait;
		}

		// Goes far from the town for a while.
		void Leave(float seconds) {
			for (int tick = 0; tick < static_cast<int>(seconds * 60.0f); tick++)
				Look(-4'096.0f);
		}
	};

	void Say(const char *row, std::vector<Wait> &waits) {
		std::ranges::sort(waits, {}, &Wait::Milliseconds);
		const Wait &middle = waits[waits.size() / 2];
		std::cout << "detail\tcell-cache\trow=" << row << "\tcells=" << middle.Cells
				  << "\tmilliseconds=" << middle.Milliseconds << "\tworst=" << waits.back().Milliseconds
				  << "\tticks=" << middle.Ticks << "\tlongest_tick=" << middle.LongestTick
				  << "\tfrom_cache=" << middle.Hits << "\tfrom_store=" << middle.Misses
				  << "\tbytes=" << middle.Bytes << "\tparsed=" << middle.Prepared << '\n';
	}

	void Run() {
		const Town town;
		parallel::Jobs::Start(0);
		std::array<std::vector<Wait>, 4> waits;
		for (int trial = 0; trial < TRIALS; trial++) {
			std::error_code ignored;
			fs::remove_all(town.Settings.CachePath, ignored);
			waits[0].push_back(Viewer(town).Arrive());
			Viewer viewer(town);
			waits[1].push_back(viewer.Arrive());
			viewer.Leave(GRACE * 4.0f);
			Require(viewer.Live() == 0, "the cells were not let go");
			waits[2].push_back(viewer.Arrive());
			viewer.Leave(GRACE * 0.5f);
			waits[3].push_back(viewer.Arrive());
			Require(
				waits[0].back().Misses != 0 && waits[1].back().Misses == 0 && waits[2].back().Misses == 0 &&
					waits[3].back().Prepared == 0,
				"a row did not come from where its name says"
			);
		}
		parallel::Jobs::Stop();
		Say("cold", waits[0]);
		Say("disk", waits[1]);
		Say("let go", waits[2]);
		Say("in grace", waits[3]);
	}
}

BENCH("The cells around a viewer, cold, from disk, let go and in grace", 1) {
	cell_cache_bench::Run();
}
