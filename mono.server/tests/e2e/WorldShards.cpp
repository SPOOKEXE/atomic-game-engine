// One town run as two halves.
//
// First as two worlds on two threads of one server, then as two host processes,
// which have to come to the same town. Then the host of one half is stopped as it
// stands, its half goes on elsewhere, and it wakes up to nothing.

#include <engine/core/Paths.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <server/Server.hpp>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#endif

TEST_SUITE_ID("server.e2e.worldshards")
TEST_TIER("e2e")
TEST_DEPENDS("engine.world.shardexchange")
TEST_DEPENDS("engine.game.worldshard")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine;

namespace {
	constexpr int TICKS = 600;
	const std::string KEY(64, 'c');

	// What every crate runs. Its count is part of the world, so a copy has it. Every
	// shard has the same `game.JobId`, so a script tells the halves apart by the block
	// that stands at the far end of its own, too far away for the other to have a copy.
	constexpr const char *CRATE = R"(
local MessagingService = game:GetService("MessagingService")
local crate = script.Parent
local where = if workspace:FindFirstChild("west_end") then "home" else "other"
if crate:GetAttribute("Count") == nil then
	crate:SetAttribute("Count", 0)
	crate:SetLinearVelocity(Vector3.new(crate:GetAttribute("Push"), 0, 0))
end
game:GetService("RunService").Heartbeat:Connect(function()
	local count = crate:GetAttribute("Count") + 1
	crate:SetAttribute("Count", count)
	if count % 30 == 0 then
		MessagingService:PublishAsync("town", {
			Who = crate.Name, Where = where, Count = count, X = crate.Position.X, Y = crate.Position.Y,
		})
	end
end)
)";

	// What runs the town, once.
	constexpr const char *MAIN = R"(
local count = 0
local where = if workspace:FindFirstChild("west_end") then "home" else "other"
game:GetService("RunService").Heartbeat:Connect(function()
	count += 1
	if count % 30 == 0 then
		game:GetService("MessagingService"):PublishAsync("town", {
			Who = "main", Where = where, Count = count, X = 0, Y = 0,
		})
	end
end)
)";

	// Writes down who said what from where.
	constexpr const char *LOBBY = R"(
game:GetService("MessagingService"):SubscribeAsync("town", function(message: any)
	local said = message.Who .. "_" .. message.Where
	workspace:SetAttribute(said, message.Count)
	if message.Count == 600 then
		workspace:SetAttribute(message.Who .. "_X", message.X)
		workspace:SetAttribute(message.Who .. "_Y", message.Y)
	end
end)
)";

	std::filesystem::path ServerProgram() {
		return core::Paths::Base().parent_path() / "server" / core::Paths::Program("server");
	}

	template <class T> void Put(Store &store, Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	Entity Make(Store &store, std::string_view kind, std::string_view name, Entity parent) {
		const Entity made = store.CreateInstance(ecs::Classes::Find(Name(kind)), name);
		REQUIRE(store.SetParent(made, parent));
		return made;
	}

	void Script(Store &store, Entity parent, const char *path, const char *source) {
		const Name at(path);
		Put(store, Make(store, "Script", "run", parent), "Source", at);
		script::SourceCache cache;
		if (const auto *held = store.Resource<script::SourceCache>()) cache = *held;
		cache.Set(at, source);
		store.SetResource(cache);
	}

	// The crate in cell `cell`, over a floor of its own.
	std::string CrateName(int cell) {
		return cell < 0 ? "west" + std::to_string(-cell) : "east" + std::to_string(cell);
	}

	// A box that is a cell of its own, over the cut, with a crate on each side of it.
	struct House {
		std::string Name;
		// Which half its centre is in.
		const char *Where;
		float Middle;
		float Row;

		std::string Crate(bool east) const {
			return Name + (east ? "_east" : "_west");
		}
	};
	const std::vector<House> HOUSES{{"barn", "_home", -2.0f, 50.0f}, {"vault", "_other", 2.0f, 90.0f}};

	const char *OtherThan(const std::string &where) {
		return where == "_home" ? "_other" : "_home";
	}

	// A lobby, and a town of eight cells in a row with a crate in each. The last
	// crate before the border flies over it into the other half. The houses stand beside them.
	std::filesystem::path SaveTown(const char *file, bool joined = false) {
		scene::RegisterSceneClasses();
		(void)script::ScriptClass();
		world::Universe authored;
		authored.Enter(authored.Create({.Name = Name("lobby")}), [](Store &store) {
			Script(store, scene::InstallServices(store), "lobby.luau", LOBBY);
		});
		authored.Enter(authored.Create({.Name = Name("Town")}), [&](Store &store) {
			const Entity workspace = scene::InstallServices(store);
			const Entity streaming = scene::WorldStreamingServiceOf(store);
			Put(store, streaming, "CellSize", Vector3{20.0f, 20.0f, 20.0f});
			Put(store, streaming, "Enabled", true);
			Script(store, workspace, "main.luau", MAIN);
			std::vector<Entity> crates;
			const auto crate = [&](const std::string &name, float x, float z, float wide, double speed) {
				const Entity floor = Make(store, "Part", "floor", workspace);
				Put(store, floor, "Size", Vector3{wide, 1.0f, 18.0f});
				Put(store, floor, "Position", Vector3{x, 2.0f, z});
				Put(store, floor, "Anchored", true);
				crates.push_back(Make(store, "Part", name, workspace));
				Put(store, crates.back(), "Size", Vector3{2.0f, 2.0f, 2.0f});
				// The one that crosses keeps clear of the crate that is there. Two shards may
				// be some ticks apart, so who hits whom would differ from run to run.
				Put(store, crates.back(), "Position", Vector3{x, 12.0f, speed > 10.0 ? z + 5.0f : z});
				Put(store, crates.back(), "Anchored", false);
				ecs::AttributeValue push;
				push.Type = ecs::PropertyType::Double;
				push.Double = speed;
				REQUIRE(ecs::SetAttribute(store, crates.back(), Name("Push"), push));
				Script(store, crates.back(), "crate.luau", CRATE);
			};
			for (const bool east : {false, true}) {
				const Entity end = Make(store, "Part", east ? "east_end" : "west_end", workspace);
				Put(store, end, "Position", Vector3{east ? 3'010.0f : -3'010.0f, 10.0f, 10.0f});
				Put(store, end, "Anchored", true);
			}
			for (int cell = -4; cell < 4; cell++)
				crate(
					CrateName(cell),
					static_cast<float>(cell) * 20.0f + 10.0f,
					10.0f,
					18.0f,
					cell == -1 ? 15.0 : 1.0 + cell * 0.25
				);
			for (const House &house : HOUSES) {
				const Entity box = Make(store, "StreamingRegion", house.Name, workspace);
				Put(store, box, "Position", Vector3{house.Middle, 10.0f, house.Row});
				Put(store, box, "Size", Vector3{30.0f, 20.0f, 20.0f});
				Put(store, box, "Group", true);
				crate(house.Crate(false), -7.0f, house.Row, 10.0f, 0.5);
				crate(house.Crate(true), 7.0f, house.Row, 10.0f, -0.5);
			}
			if (joined) {
				const Entity rope = Make(store, "WeldConstraint", "rope", workspace);
				Put(store, rope, "Part0", crates[3]);
				Put(store, rope, "Part1", crates[4]);
			}
		});
		const auto path = std::filesystem::temp_directory_path() / file;
		std::string error;
		REQUIRE(game::SaveGame(authored, Name("town"), path, error));
		return path;
	}

	struct Town {
		server::Server Driver;

		bool Until(const std::function<bool()> &so, int seconds = 60) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
			while (!so()) {
				if (std::chrono::steady_clock::now() >= deadline) return false;
				Driver.Run();
			}
			return true;
		}

		// What the lobby heard, or zero.
		double Heard(const std::string &what) {
			ecs::AttributeValue value;
			(void)Driver.Worlds().Enter(Driver.Worlds().Find(Name("lobby")), [&](Store &store) {
				(void)ecs::GetAttribute(store, scene::WorkspaceOf(store), Name(what), value);
			});
			return value.Double;
		}

		bool AllReached(double ticks) {
			for (int cell = -4; cell < 4; cell++)
				if (cell != -1 && Heard(CrateName(cell) + (cell < 0 ? "_home" : "_other")) < ticks)
					return false;
			for (const House &house : HOUSES)
				for (const bool east : {false, true})
					if (Heard(house.Crate(east) + house.Where) < ticks) return false;
			return Heard("main_home") >= ticks;
		}

		// Every crate runs in the half it is in, and in no other.
		void CheckOneOfEach() {
			for (int cell = -4; cell < 4; cell++) {
				if (cell == -1) continue;
				INFO(CrateName(cell));
				CHECK(Heard(CrateName(cell) + (cell < 0 ? "_other" : "_home")) == 0.0);
			}
			for (const House &house : HOUSES)
				for (const bool east : {false, true}) {
					INFO(house.Crate(east));
					CHECK(Heard(house.Crate(east) + OtherThan(house.Where)) == 0.0);
				}
			CHECK(Heard("main_other") == 0.0);
			// It flew over the border, and its script went on over there.
			CHECK(Heard("west1_home") > 0.0);
			CHECK(Heard("west1_home") < 120.0);
			CHECK(Heard("west1_other") > Heard("west1_home"));
		}

		// Where every crate was on tick six hundred.
		std::map<std::string, std::pair<double, double>> Places() {
			std::map<std::string, std::pair<double, double>> places;
			for (int cell = -4; cell < 4; cell++)
				places[CrateName(cell)] = {Heard(CrateName(cell) + "_X"), Heard(CrateName(cell) + "_Y")};
			for (const House &house : HOUSES)
				for (const bool east : {false, true})
					places[house.Crate(east)] = {
						Heard(house.Crate(east) + "_X"), Heard(house.Crate(east) + "_Y")
					};
			return places;
		}
	};

	server::Options SplitOptions(const std::filesystem::path &game) {
		server::Options options;
		options.GamePath = game.string();
		options.SplitWorld = "Town=x:0";
		options.TickRate = 60.0;
		options.Seconds = 0.1;
		return options;
	}

	std::map<std::string, std::pair<double, double>> OnThreads(const std::filesystem::path &game) {
		Town town;
		server::Options options = SplitOptions(game);
		options.Unpaced = true;
		REQUIRE(town.Driver.Initialise(options));
		REQUIRE(town.Until([&] { return town.AllReached(TICKS); }));
		town.CheckOneOfEach();
		const auto shards = town.Driver.Hosts()->Shards();
		REQUIRE(shards.size() == 2);
		CHECK_FALSE(shards[1].Host.IsValid());

		(void)town.Driver.Worlds().Enter(town.Driver.Worlds().Find(Name("Town~1")), [](Store &store) {
			const Entity crate = store.FindFirstChild(scene::WorkspaceOf(store), "west1");
			REQUIRE(crate != ecs::NULL_ENTITY);
			CHECK_FALSE(store.Has<scene::Suspended>(crate));
			CHECK(store.Get<scene::Transform>(crate)->Frame.Position.X > 1.0f);
		});

		// Every handle that was authored in a cell is in exactly one store. Every
		// other one is in both and names the same thing. At home it is real, and in the
		// other a copy, but for the services and the terrain, which each has.
		std::map<uint64_t, std::string> inCells[2], outside[2];
		for (int half = 0; half < 2; half++)
			REQUIRE(
				town.Driver.Worlds().Enter(town.Driver.Worlds().Find(shards[half].World), [&](Store &store) {
					store.EachEntity([&](Entity row) {
						const auto *copy = store.Get<scene::ShardGhost>(row);
						if (Store::HandleBlockOf(row) != 0 || !store.ClassOf(row).IsValid() ||
							(copy != nullptr && copy->Common == 0))
							return;
						const bool each = store.Has<scene::ServiceComponent>(row) ||
										  store.ParentOf(row) == ecs::NULL_ENTITY ||
										  store.ClassOf(row) == ecs::Classes::Find(Name("Terrain"));
						INFO("half " << half << " has " << store.InstanceNameOf(row).Text() << " " << row.Id);
						if (scene::CellRootOf(store, row) == ecs::NULL_ENTITY)
							CHECK((copy != nullptr) == (half == 1 && !each));
						auto &list =
							scene::CellRootOf(store, row) != ecs::NULL_ENTITY ? inCells[half] : outside[half];
						list.emplace(row.Id, std::string(store.InstanceNameOf(row).Text()));
					});
				}) == world::WorldStatus::Ok
			);
		// A floor, a crate and a script in each of four cells, two of each in the
		// house that is whole on this side, and the block at the end. The crate that
		// crossed and its script are on the other side.
		CHECK(inCells[0].size() == 17);
		CHECK(inCells[1].size() == 21);
		for (const House &house : HOUSES)
			for (const bool east : {false, true}) {
				INFO(house.Crate(east));
				const int half = house.Where == std::string("_home") ? 0 : 1;
				const auto named = [&](const auto &row) { return row.second == house.Crate(east); };
				CHECK(std::ranges::count_if(inCells[half], named) == 1);
				CHECK(std::ranges::count_if(inCells[1 - half], named) == 0);
			}
		for (const auto &[handle, name] : inCells[0]) {
			CHECK_FALSE(inCells[1].contains(handle));
			CHECK_FALSE(outside[1].contains(handle));
		}
		for (int half = 0; half < 2; half++)
			for (const auto &[handle, name] : outside[half]) {
				INFO("half " << half << " has " << name << " " << handle);
				const auto same = outside[1 - half].find(handle);
				REQUIRE(same != outside[1 - half].end());
				CHECK(same->second == name);
			}
		CHECK(outside[0].size() > 10);
		return town.Places();
	}
}

TEST_CASE("half a town on each of two threads or hosts is the same town", "[server][hosts][shards]") {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown("server-e2e-world-shards.agame");
	const auto threads = OnThreads(game);
	CHECK(threads == OnThreads(game));
	// Fell on its floor.
	CHECK(threads.at("east0").second > 2.0);
	CHECK(threads.at("east0").second < 5.0);
	// Each on its own side of the cut, whoever has the house.
	for (const House &house : HOUSES) {
		CHECK(threads.at(house.Crate(false)).first < 0.0);
		CHECK(threads.at(house.Crate(true)).first > 0.0);
		CHECK(threads.at(house.Crate(true)).second < 5.0);
	}

	Town town;
	server::Options options = SplitOptions(game);
	options.RemoteWorlds = {"Town", "Town~1"};
	options.AcceptHostsPort = 0;
	options.GatherHosts = 2;
	options.HostKey = KEY;
	options.CheckpointSeconds = 0.25;
	// The hosts run ticks as the driver asks for them, so nothing here is paced.
	options.Unpaced = true;
	REQUIRE(town.Driver.Initialise(options));

	const auto join = [&](parallel::Process &host, const char *name, const char *split) {
		REQUIRE(host.Start(
			ServerProgram(),
			{"--join",
			 "127.0.0.1:" + std::to_string(town.Driver.AcceptingHostsOn()),
			 "--host",
			 name,
			 "--host-key",
			 KEY,
			 "--game",
			 game.string(),
			 "--split-world",
			 split,
			 "--worlds-per-host",
			 "1"}
		));
	};
	parallel::Process stranger, first, second, third;
	// Cuts the town somewhere else, so it is not let in.
	join(stranger, "stranger", "Town=x:1");
	join(first, "first", "Town=x:0");
	join(second, "second", "Town=x:0");
	REQUIRE(town.Until([&] { return town.AllReached(TICKS); }));
	town.CheckOneOfEach();
	for (const auto &[crate, place] : town.Places()) {
		INFO(crate);
		CHECK(place.first == threads.at(crate).first);
		CHECK(place.second == threads.at(crate).second);
	}

	const auto other = [&] { return town.Driver.Hosts()->Shards()[1]; };
	const auto home = town.Driver.Hosts()->Shards()[0];
	const auto before = other();
	REQUIRE(before.Host.IsValid());
	REQUIRE(home.Host != before.Host);
	REQUIRE(before.Host != Name("stranger"));
#if !defined(_WIN32)
	// Stopped, not dead: the link stays open and everything it had to say is
	// still in it.
	parallel::Process &paused = before.Host == Name("first") ? first : second;
	REQUIRE(::kill(static_cast<pid_t>(paused.Id()), SIGSTOP) == 0);
	REQUIRE(town.Until([&] {
		const auto placed = town.Driver.Hosts()->Placements();
		return std::ranges::none_of(placed, [&](const auto &world) { return world.Host == before.Host; });
	}));
	// The other half goes on without it.
	const double west = town.Heard("west4_home");
	REQUIRE(town.Until([&] { return town.Heard("west4_home") >= west + 60; }));
	const double east = town.Heard("east3_other");

	join(third, "third", "Town=x:0");
	REQUIRE(town.Until([&] { return other().Host == Name("third"); }));
	const uint64_t run = other().Run;
	CHECK(run > before.Run);
	REQUIRE(::kill(static_cast<pid_t>(paused.Id()), SIGCONT) == 0);
	REQUIRE(town.Until([&] { return town.Heard("east3_other") >= east + 120; }));
	CHECK(other().Host == Name("third"));
	CHECK(other().Run == run);
	CHECK(town.Driver.Hosts()->Shards()[0].Host == home.Host);
	CHECK(town.Driver.Hosts()->Shards()[0].Run == home.Run);
	town.CheckOneOfEach();

	// It finds its driver gone from it and ends.
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (paused.Poll().Alive() && std::chrono::steady_clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	CHECK_FALSE(paused.Poll().Alive());
#endif
	town.Driver.Shutdown();
	for (auto *host : {&stranger, &first, &second, &third}) {
		host->Kill();
		host->Wait();
	}
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}

TEST_CASE("a town that cannot be split is not hosted", "[server][shards]") {
	const auto game = SaveTown("server-e2e-world-unsplit.agame");
	const auto tied = SaveTown("server-e2e-world-tied.agame", true);
	const auto refused = [](const server::Options &options) {
		server::Server driver;
		const bool started = driver.Initialise(options);
		driver.Shutdown();
		return !started;
	};
	server::Options options = SplitOptions(game);
	CHECK_FALSE(refused(options));
	for (const char *bad : {"Town", "Town=", "=x:0", "Town=x:b", "Village=x:0", "lobby=x:0"}) {
		INFO(bad);
		options.SplitWorld = bad;
		CHECK(refused(options));
	}
	options = SplitOptions(game);
	options.RecordPath = "never-written.agerec";
	CHECK(refused(options));
	// Said at once, also when every half is for somebody else to run.
	options = SplitOptions(tied);
	CHECK(refused(options));
	options.RemoteWorlds = {"Town", "Town~1"};
	options.AcceptHostsPort = 0;
	options.HostKey = KEY;
	CHECK(refused(options));
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
	std::filesystem::remove(tied, ignored);
}
