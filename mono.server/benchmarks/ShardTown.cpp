// Whether two hosts carry more of one busy town than one host does.
//
// The town is a row of yards with crates that are thrown up again and again, all awake.
// It is run whole on one host and cut in the middle over two, the driver and its hosts
// each a process. The plan stops here if two hosts do not take one and a half times the
// crates in the time one host needs, so that is the third row.

#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/Universe.hpp>

#include <filesystem>
#include <memory>
#include <server/Server.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

TEST_SUITE_ID("server.bench.shardtown")

namespace shardtown_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;

	// Half of them on each side of the cut.
	constexpr int YARDS = 16;
	constexpr float YARD = 32.0f;

	constexpr const char *THROW = R"(
local yard = script.Parent
local tick = 0
game:GetService("RunService").Heartbeat:Connect(function()
	tick += 1
	for at, crate in yard:GetChildren() do
		if crate:IsA("Part") and not crate.Anchored and (tick + at) % 90 == 0 then
			crate.AssemblyLinearVelocity = Vector3.new(0, 9, 0)
		end
	end
end)
)";

	template <class T> void Put(ecs::Store &store, Entity row, std::string_view property, const T &value) {
		if (!store.SetProperty(row, Name(property), &value, sizeof(T)))
			throw std::runtime_error("no property " + std::string(property));
	}
	Entity Make(ecs::Store &store, std::string_view kind, std::string_view name, Entity parent) {
		const Entity made = store.CreateInstance(ecs::Classes::Find(Name(kind)), name);
		(void)store.SetParent(made, parent);
		return made;
	}
	Entity Block(ecs::Store &store, Entity parent, Vector3 at, Vector3 size, bool anchored) {
		const Entity part = Make(store, "Part", anchored ? "floor" : "crate", parent);
		Put(store, part, "Size", size);
		Put(store, part, "Position", at);
		Put(store, part, "Anchored", anchored);
		return part;
	}

	void Build(ecs::Store &store, int crates) {
		const Entity workspace = scene::InstallServices(store);
		const Entity streaming = scene::WorldStreamingServiceOf(store);
		Put(store, streaming, "CellSize", Vector3{YARD, YARD, YARD});
		Put(store, streaming, "StreamingRange", 16.0f);
		Put(store, streaming, "LeaveRange", 16.0f);
		Put(store, streaming, "Enabled", true);
		// Everything runs, with nobody there.
		const Entity all = store.CreateInstance(scene::StreamingRegionClass(), "all");
		store.Set(all, scene::Transform{core::CFrame(Vector3{0.0f, 0.0f, 0.0f})});
		store.Set(all, scene::Bounds{Vector3{YARD * YARDS, YARD * 2.0f, YARD * 2.0f}});
		store.Set(all, scene::StreamingRegion{});
		(void)store.SetParent(all, workspace);
		const Name source("throw.luau");
		script::SourceCache cache;
		cache.Set(source, THROW);
		store.SetResource(cache);
		for (int at = 0; at < YARDS; at++) {
			const Vector3 middle{(static_cast<float>(at - YARDS / 2) + 0.5f) * YARD, 0.5f, YARD * 0.5f};
			const Entity floor = Block(store, workspace, middle, {YARD - 2.0f, 1.0f, YARD - 2.0f}, true);
			for (int crate = 0; crate < crates / YARDS; crate++)
				(void)Block(
					store,
					floor,
					middle +
						Vector3{
							static_cast<float>(crate % 12) * 2.0f - 11.0f,
							1.5f + static_cast<float>(crate / 144) * 1.5f,
							static_cast<float>(crate / 12 % 12) * 2.0f - 11.0f
						},
					{1.0f, 1.0f, 1.0f},
					false
				);
			Put(store, Make(store, "Script", "throw", floor), "Source", source);
		}
		(void)scene::NumberRegions(store);
	}

	struct Fleet {
		Fleet(int hosts, int crates) : Hosts(hosts), Crates(crates) {
			scene::RegisterSceneClasses();
			(void)script::ScriptClass();
			const auto game = std::filesystem::temp_directory_path() /
							  ("bench-shard-town-" + std::to_string(parallel::CurrentProcessId()) + ".agame");
			world::Universe authored;
			authored.Enter(authored.Create({.Name = Name("Town")}), [&](ecs::Store &store) {
				Build(store, crates);
			});
			std::string error;
			if (!game::SaveGame(authored, Name("town"), game, error)) throw std::runtime_error(error);
			server::Options options;
			options.GamePath = game.string();
			options.HostProgram =
				core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
			options.RemoteWorlds = {"Town"};
			if (hosts > 1) {
				options.SplitWorld = "Town=x:0";
				options.RemoteWorlds.push_back("Town~1");
			}
			options.WorldsPerHost = 1;
			if (!Driver.Initialise(options)) throw std::runtime_error("the fleet did not start");
			const uint64_t deadline = core::Clock::Nanoseconds() + 60'000'000'000ull;
			for (int good = 0; good < 120; good = Tick() ? good + 1 : 0)
				if (core::Clock::Nanoseconds() > deadline) throw std::runtime_error("the fleet is not ready");
			std::error_code ignored;
			std::filesystem::remove(game, ignored);
		}
		~Fleet() {
			Driver.Shutdown();
		}
		bool Tick() {
			world::Driver &driver = *Driver.Hosts();
			driver.Tick(1.0f / 60.0f, static_cast<double>(core::Clock::Nanoseconds()) / 1e9);
			return !driver.Statistics().TickExchangeFailed;
		}

		const int Hosts;
		const int Crates;
		server::Server Driver;
	};

	void Ticks(int hosts, int crates) {
		// Never destroyed, as in ShardTick.cpp.
		static Fleet *fleet = nullptr;
		if (fleet == nullptr || fleet->Hosts != hosts || fleet->Crates != crates) {
			delete fleet;
			fleet = nullptr;
			fleet = new Fleet(hosts, crates);
		}
		for (int tick = 0; tick < 20; tick++)
			if (!fleet->Tick()) throw std::runtime_error("a tick was not finished");
	}
}

BENCH("busy town - 3,200 crates on 1 host", 20) {
	shardtown_bench::Ticks(1, 3'200);
}
BENCH("busy town - 3,200 crates on 2 hosts", 20) {
	shardtown_bench::Ticks(2, 3'200);
}
BENCH("busy town - 4,800 crates on 2 hosts", 20) {
	shardtown_bench::Ticks(2, 4'800);
}
