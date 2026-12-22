// What one tick of a distributed world costs before anything in it does: the
// driver and its hosts as separate processes, each with an empty shard, and every
// phase of the tick sent and answered. The plan allows two milliseconds.

#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/Universe.hpp>

#include <filesystem>
#include <server/Server.hpp>
#include <stdexcept>
#include <string>

TEST_SUITE_ID("server.bench.shardtick")

using engine::core::Name;
using namespace engine;

namespace {
	class Fleet {
	  public:
		explicit Fleet(int hosts) : Count(hosts) {
			scene::RegisterSceneClasses();
			const auto game = std::filesystem::temp_directory_path() /
							  ("bench-shard-tick-" + std::to_string(parallel::CurrentProcessId()) + ".agame");
			world::Universe authored;
			for (const char *name : {"lobby", "Town"})
				authored.Enter(authored.Create({.Name = Name(name)}), [](ecs::Store &store) {
					(void)scene::InstallServices(store);
					const bool streams = true;
					(void)store.SetProperty(
						scene::WorldStreamingServiceOf(store), Name("Enabled"), &streams, sizeof(streams)
					);
				});
			std::string error;
			if (!game::SaveGame(authored, Name("town"), game, error)) throw std::runtime_error(error);

			server::Options options;
			options.GamePath = game.string();
			options.HostProgram =
				core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
			options.SplitWorld = "Town=x:0";
			options.RemoteWorlds = {"Town"};
			for (int shard = 1; shard < hosts; shard++) {
				if (shard > 1) options.SplitWorld += "," + std::to_string(shard - 1);
				options.RemoteWorlds.push_back("Town~" + std::to_string(shard));
			}
			options.WorldsPerHost = 1;
			if (!Driver.Initialise(options)) throw std::runtime_error("the fleet did not start");
			// The hosts have read the game when they answer.
			const uint64_t deadline = core::Clock::Nanoseconds() + 60'000'000'000ull;
			for (int good = 0; good < 30; good = Tick() ? good + 1 : 0)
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

		const int Count;

	  private:
		server::Server Driver;
	};

	void Ticks(int hosts) {
		// Never destroyed: the last one would outlive what a server logs its end
		// with. Its hosts end when this process does.
		static Fleet *fleet = nullptr;
		if (fleet == nullptr || fleet->Count != hosts) {
			delete fleet;
			fleet = nullptr;
			fleet = new Fleet(hosts);
		}
		for (int tick = 0; tick < 20; tick++)
			if (!fleet->Tick()) throw std::runtime_error("a tick was not finished");
	}
}

BENCH("empty tick - 2 hosts", 20) {
	Ticks(2);
}
BENCH("empty tick - 4 hosts", 20) {
	Ticks(4);
}
BENCH("empty tick - 8 hosts", 20) {
	Ticks(8);
}
