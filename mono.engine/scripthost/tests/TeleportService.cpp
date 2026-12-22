// `TeleportService` against a real router: parties, private servers, spawns,
// the steps each player hears about, and what the client keeps.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/Teleport.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scripthost.teleportservice")
TEST_DEPENDS("engine.scripthost.teleportrequest")

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using engine::script::Language;
	namespace scene = engine::scene;
	namespace script = engine::script;

	constexpr float TICK = 1.0f / 60.0f;

	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(2);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	};

	// Two furnished worlds with a script runtime each.
	struct Places {
		Pool Jobs;
		engine::world::Universe Universe;
		engine::world::WorldId Lobby;
		engine::world::WorldId Arena;
		std::unique_ptr<script::Runtime> LobbyScripts;
		std::unique_ptr<script::Runtime> ArenaScripts;

		Places() {
			scene::EnsureClassTree();
			scene::RegisterSceneComponents();
			engine::gui::RegisterGuiClasses();
			script::RegisterScriptComponents();
			(void)script::ScriptClass();
			Lobby = Furnish("Lobby", LobbyScripts);
			Arena = Furnish("Arena", ArenaScripts);
		}

		~Places() {
			LobbyScripts.reset();
			ArenaScripts.reset();
		}

		engine::world::WorldId Furnish(const char *name, std::unique_ptr<script::Runtime> &scripts) {
			engine::world::WorldSettings settings;
			settings.Name = Name(name);
			const engine::world::WorldId world = Universe.Create(settings);
			Universe.Enter(world, [&](Store &store, engine::ecs::Scheduler &systems) {
				scene::InstallServices(store);
				script::RegisterTeleportAdmission(systems);
				scripts = script::MakeRuntime(store, Language::Luau);
			});
			return world;
		}

		std::vector<Entity> Join(std::initializer_list<const char *> names) {
			std::vector<Entity> players;
			Universe.Enter(Lobby, [&](Store &store) {
				for (const char *name : names)
					players.push_back(scene::AddPlayer(store, name));
			});
			return players;
		}

		// A chunk's globals are its own, so what a handler heard is kept in the
		// world for the next chunk to read. On an instance of the script's own,
		// because a client may not write to the server's.
		static constexpr const char *MARK = R"(
			local notes = workspace:FindFirstChild('Notes') or Instance.new('Folder')
			notes.Name = 'Notes'
			notes.Parent = workspace
			local function mark(list, text)
				local before = notes:GetAttribute(list)
				notes:SetAttribute(list, if before then before .. ',' .. text else text)
			end
		)";

		void Run(engine::world::WorldId world, script::Runtime &scripts, const std::string &source) {
			Universe.Enter(world, [&](Store &) {
				const bool ran = scripts.Run(MARK + source);
				INFO(scripts.LastError());
				REQUIRE(ran);
			});
		}

		void Beat(engine::world::WorldId world, script::Runtime &scripts) {
			Universe.Enter(world, [&](Store &) {
				const bool ran = scripts.Heartbeat(TICK);
				INFO(scripts.LastError());
				REQUIRE(ran);
			});
		}

		size_t Population(engine::world::WorldId world) {
			size_t count = 0;
			Universe.Enter(world, [&](Store &store) { count = scene::PlayerCount(store); });
			return count;
		}
	};
}

TEST_CASE("a party arrives together, with its data, its members and its spawn", "[scripting][teleport]") {
	Places places;
	places.Join({"Ada", "Bea", "Cy"});
	places.Universe.Enter(places.Arena, [](Store &store) {
		scene::PartDesc pad;
		pad.Size = {4.0f, 2.0f, 4.0f};
		pad.Frame = engine::core::CFrame(engine::core::Vector3{40.0f, 10.0f, 0.0f});
		pad.Simulated = false;
		const Entity gate = store.CreateInstance(engine::ecs::Classes::Find(Name("SpawnLocation")), "Gate");
		store.Set(gate, scene::Transform{pad.Frame});
		store.SetParent(gate, scene::WorkspaceOf(store));
	});
	places.Run(places.Lobby, *places.LobbyScripts, R"(
		local Players = game:GetService('Players')
		for _, player in Players:GetPlayers() do
			player.OnTeleport:Connect(function(state, place, spawn)
				assert(place == 'Arena' and spawn == '')
				mark('Heard', player.Name .. ':' .. state.Name)
			end)
		end
		local options = Instance.new('TeleportOptions')
		options:SetTeleportData({ Round = 3 })
		assert(options:GetTeleportData().Round == 3)
		local party = { Players.Ada, Players.Bea }
		local result = TeleportService:TeleportAsync('Arena', party, options)
		assert(result.PrivateServerId == '' and result.ReservedServerAccessCode == '')
		local sent, why = pcall(function() TeleportService:TeleportAsync('Arena', { Players.Cy, Players.Ada }) end)
		assert(not sent and string.find(why, 'already being teleported'), why)
	)");
	places.Beat(places.Lobby, *places.LobbyScripts);
	places.Run(
		places.Lobby,
		*places.LobbyScripts,
		"assert(notes:GetAttribute('Heard') == 'Ada:Started,Bea:Started', "
		"notes:GetAttribute('Heard'))"
	);
	places.Universe.Tick(TICK);
	places.Universe.Tick(TICK);
	// Admitted there, and here for one more tick to hear that it is in progress.
	CHECK(places.Population(places.Lobby) == 3);
	CHECK(places.Population(places.Arena) == 2);
	places.Beat(places.Lobby, *places.LobbyScripts);
	places.Run(places.Lobby, *places.LobbyScripts, R"(
		local heard = notes:GetAttribute('Heard')
		assert(heard == 'Ada:Started,Bea:Started,Ada:InProgress,Bea:InProgress', heard)
	)");
	places.Universe.Tick(TICK);

	// The refused group moved nobody, Cy included.
	CHECK(places.Population(places.Lobby) == 1);
	CHECK(places.Population(places.Arena) == 2);
	places.Run(places.Arena, *places.ArenaScripts, R"(
		assert(game.PlaceId == 'Arena' and game.PrivateServerId == '' and game.JobId == 'Arena')
		local Players = game:GetService('Players')
		for _, player in Players:GetPlayers() do
			local join = player:GetJoinData()
			assert(join.SourcePlaceId == 'Lobby' and join.SourceJobId == 'Lobby')
			assert(join.TeleportData.Round == 3)
			assert(#join.Members == 2)
			assert(Players:GetPlayerByUserId(join.Members[1]).Name == 'Ada')
		end
	)");

	places.Run(places.Lobby, *places.LobbyScripts, R"(
		local cy = game:GetService('Players').Cy
		assert(next(cy:GetJoinData()) == nil)
		TeleportService:TeleportToSpawnByName('Arena', 'Gate', cy)
	)");
	places.Universe.Tick(TICK);
	places.Universe.Tick(TICK);
	places.Universe.Enter(places.Arena, [](Store &store) {
		const Entity cy = store.FindFirstChild(scene::PlayersOf(store), "Cy");
		REQUIRE(cy != engine::ecs::NULL_ENTITY);
		const auto *body = store.Get<scene::Transform>(
			store.FindFirstChild(scene::CharacterOf(store, cy), "HumanoidRootPart")
		);
		REQUIRE(body != nullptr);
		CHECK(body->Frame.Position.X > 30.0f);
	});
}

TEST_CASE("a teleport that cannot happen leaves everybody where they were", "[scripting][teleport]") {
	Places places;
	const std::vector<Entity> players = places.Join({"Ada", "Bea"});

	SECTION("the place does not exist") {
		places.Run(places.Lobby, *places.LobbyScripts, R"(
			local options = Instance.new('TeleportOptions')
			TeleportService.TeleportInitFailed:Connect(function(player, result, message, place, given)
				assert(result == Enum.TeleportResult.GameNotFound, result.Name)
				assert(place == 'Aerna' and given == options and message ~= '')
				mark('Failed', player.Name)
			end)
			TeleportService:TeleportAsync('Aerna', game:GetService('Players'):GetPlayers(), options)
		)");
		places.Universe.Tick(TICK);
		places.Universe.Tick(TICK);
		places.Beat(places.Lobby, *places.LobbyScripts);
		places.Run(places.Lobby, *places.LobbyScripts, "assert(notes:GetAttribute('Failed') == 'Ada,Bea')");
		CHECK(places.Population(places.Lobby) == 2);
		// And they may try again.
		places.Run(
			places.Lobby,
			*places.LobbyScripts,
			"TeleportService:TeleportPartyAsync('Arena', game:GetService('Players'):GetPlayers())"
		);
		places.Universe.Tick(TICK);
		places.Universe.Tick(TICK);
		CHECK(places.Population(places.Arena) == 2);
	}

	SECTION("the place has no room for the whole party") {
		places.Universe.Enter(places.Arena, [](Store &store) {
			store.GetMutable<scene::PlayersServiceComponent>(scene::PlayersOf(store))->MaxPlayers = 1;
		});
		places.Run(places.Lobby, *places.LobbyScripts, R"(
			TeleportService.TeleportInitFailed:Connect(function(player, result, message)
				assert(result == Enum.TeleportResult.GameFull, result.Name)
				mark('Failed', player.Name .. ': ' .. message)
			end)
			TeleportService:TeleportPartyAsync('Arena', game:GetService('Players'):GetPlayers())
		)");
		for (int tick = 0; tick < 4; tick++)
			places.Universe.Tick(TICK);
		places.Beat(places.Lobby, *places.LobbyScripts);
		places.Run(places.Lobby, *places.LobbyScripts, R"(
			local why = ': the destination has no room for the whole party'
			assert(notes:GetAttribute('Failed') == 'Ada' .. why .. ',Bea' .. why, notes:GetAttribute('Failed'))
		)");
		CHECK(places.Population(places.Lobby) == 2);
		CHECK(places.Population(places.Arena) == 0);
	}

	SECTION("the place never answers") {
		REQUIRE(
			places.Universe.SetState(places.Arena, engine::world::WorldState::Suspended) ==
			engine::world::WorldStatus::Ok
		);
		places.Run(places.Lobby, *places.LobbyScripts, R"(
			local ada = game:GetService('Players').Ada
			ada.OnTeleport:Connect(function(state) mark('Steps', state.Name) end)
			TeleportService:Teleport('Arena', ada)
		)");
		for (int tick = 0; tick < 11 * 60; tick++)
			places.Universe.Tick(TICK);
		places.Beat(places.Lobby, *places.LobbyScripts);
		places.Run(
			places.Lobby,
			*places.LobbyScripts,
			"assert(notes:GetAttribute('Steps') == 'Started,WaitingForServer,Failed', "
			"notes:GetAttribute('Steps'))"
		);
		CHECK(places.Population(places.Lobby) == 2);
	}

	SECTION("the arguments are refused before anything is sent") {
		places.Run(places.Lobby, *places.LobbyScripts, R"(
			local Players = game:GetService('Players')
			local function refuses(text, call)
				local ok, why = pcall(call)
				assert(not ok and string.find(why, text, 1, true), tostring(why))
			end
			refuses('1 to 50', function() TeleportService:TeleportAsync('Arena', {}) end)
			refuses('twice', function() TeleportService:TeleportAsync('Arena', { Players.Ada, Players.Ada }) end)
			refuses('must be a Player', function() TeleportService:TeleportAsync('Arena', { workspace }) end)
			refuses('already here', function() TeleportService:Teleport('Lobby', Players.Ada) end)
			refuses('which player', function() TeleportService:Teleport('Arena') end)
			refuses('--reserved-servers', function() TeleportService:ReserveServerAsync('Arena') end)
			refuses('is not running', function()
				TeleportService:TeleportToPlaceInstance('Arena', 'Lobby', Players.Ada)
			end)
			refuses('needs its access code', function()
				TeleportService:TeleportToPlaceInstance('Arena', 'Arena@' .. string.rep('a', 32), Players.Ada)
			end)
			refuses('only a client', function() TeleportService:SetTeleportGui(Instance.new('ScreenGui')) end)
		)");
		places.Universe.Enter(places.Lobby, [&](Store &store) {
			for (const Entity player : players)
				CHECK_FALSE(script::IsTeleporting(store, player));
		});
	}
}

TEST_CASE("a listening host gets a token per player and can reserve servers", "[scripting][teleport]") {
	Places places;
	const std::vector<Entity> players = places.Join({"Ada", "Bea"});
	places.Universe.Enter(places.Lobby, [&](Store &store) {
		script::TeleportHandoffs handoffs;
		handoffs.Places = {"Arena"};
		handoffs.Reservable = {"Arena"};
		handoffs.Clients[players[0].Id] = std::string(64, 'a');
		store.SetResource(std::move(handoffs));
	});
	places.Universe.Enter(places.Arena, [](Store &store) {
		store.SetResource(script::TeleportHandoffs{});
		store.GetMutable<scene::PlayersServiceComponent>(scene::PlayersOf(store))->MaxPlayers = 1;
	});
	places.Run(places.Lobby, *places.LobbyScripts, R"(
		local Players = game:GetService('Players')
		local ok, why = pcall(function() TeleportService:Teleport('Nowhere', Players.Ada) end)
		assert(not ok and string.find(why, "no server here holds a place called 'Nowhere'", 1, true), why)
		ok, why = pcall(function() TeleportService:Teleport('Arena@' .. string.rep('a', 32), Players.Ada) end)
		assert(not ok and string.find(why, 'needs its access code', 1, true), why)
		local code, id = TeleportService:ReserveServerAsync('Arena')
		assert(#code == 64 and #id == 32)
		local options = Instance.new('TeleportOptions')
		options.ReservedServerAccessCode = code
		local result = TeleportService:TeleportAsync('Arena', { Players.Ada }, options)
		assert(result.PrivateServerId == id and result.ReservedServerAccessCode == code)
		assert(TeleportService:TeleportPartyAsync('Arena', { Players.Bea }) == 'Arena')
	)");
	// JavaScript has no multiple returns, so the pair is an array there.
	places.Universe.Enter(places.Lobby, [](Store &store) {
		const auto javascript = script::MakeRuntime(store, Language::JavaScript);
		REQUIRE(javascript != nullptr);
		CHECK(javascript->Run(
			"const [code, id] = TeleportService.ReserveServerAsync('Arena');"
			"if (code.length !== 64 || id.length !== 32) throw new Error('pair');"
		));
	});
	places.Universe.Enter(places.Lobby, [&](Store &store) {
		const auto &departures = store.Resource<script::TeleportHandoffs>()->Departures;
		REQUIRE(departures.size() == 2);
		CHECK(script::SplitInstanceName(departures[0].Instance).Place == "Arena");
		CHECK(script::SplitInstanceName(departures[0].Instance).PrivateServer.size() == 32);
		CHECK(departures[1].Instance == "Arena");
		CHECK(departures[0].Token.size() == 64);
		CHECK(departures[0].Token != departures[1].Token);
		// The host ends these two. The rest of the case sends them again as one
		// party, which the one free slot cannot take.
		CHECK(script::FailTeleport(store, players[0], script::TeleportOutcome::Failure, "no answer"));
		CHECK_FALSE(script::FailTeleport(store, players[0], script::TeleportOutcome::Failure, "late"));
		CHECK(script::FailTeleport(store, players[1], script::TeleportOutcome::Failure, "no answer"));
		store.ResourceMutable<script::TeleportHandoffs>()->Departures.clear();
	});
	places.Universe.Tick(TICK);
	places.Universe.Tick(TICK);
	places.Universe.Enter(places.Arena, [](Store &store) {
		auto &arrivals = store.ResourceMutable<script::TeleportHandoffs>()->Arrivals;
		REQUIRE(arrivals.size() == 1);
		store.DestroyInstance(arrivals[0].Player);
		arrivals.clear();
	});

	// A client that never claims and comes again takes its own place, even in a
	// server it has filled.
	Entity unclaimed;
	for (int visit = 0; visit < 2; visit++) {
		places.Run(
			places.Lobby,
			*places.LobbyScripts,
			"TeleportService:Teleport('Arena', game:GetService('Players').Ada)"
		);
		places.Universe.Tick(TICK);
		places.Universe.Tick(TICK);
		CHECK(places.Population(places.Arena) == 1);
		places.Universe.Enter(places.Arena, [&](Store &store) {
			auto &arrivals = store.ResourceMutable<script::TeleportHandoffs>()->Arrivals;
			REQUIRE(arrivals.size() == 1);
			CHECK(arrivals[0].Outcome == script::TeleportOutcome::Success);
			CHECK_FALSE(store.Alive(unclaimed));
			unclaimed = arrivals[0].Player;
			arrivals.clear();
		});
		places.Universe.Enter(places.Lobby, [&](Store &store) {
			REQUIRE(script::FailTeleport(store, players[0], script::TeleportOutcome::Failure, "never left"));
		});
	}
	places.Universe.Enter(places.Arena, [&](Store &store) { store.DestroyInstance(unclaimed); });

	places.Run(
		places.Lobby,
		*places.LobbyScripts,
		"TeleportService:TeleportPartyAsync('Arena', game:GetService('Players'):GetPlayers())"
	);
	places.Universe.Tick(TICK);
	places.Universe.Tick(TICK);
	CHECK(places.Population(places.Arena) == 0);
	CHECK(places.Population(places.Lobby) == 2);
	places.Universe.Enter(places.Arena, [&](Store &store) {
		const auto &arrivals = store.Resource<script::TeleportHandoffs>()->Arrivals;
		REQUIRE(arrivals.size() == 2);
		for (const script::TeleportArrival &arrival : arrivals) {
			CHECK(arrival.Player == engine::ecs::NULL_ENTITY);
			CHECK(arrival.Outcome == script::TeleportOutcome::GameFull);
			CHECK(arrival.From == Name("Lobby"));
		}
	});
}

TEST_CASE("a client keeps its gui and settings and hears that it arrived", "[scripting][teleport]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		DYNAMIC_SECTION((language == Language::Luau ? "luau" : "javascript")) {
			Places places;
			places.Join({"Ada"});
			places.Run(
				places.Lobby,
				*places.LobbyScripts,
				"TeleportService:Teleport('Arena', game:GetService('Players').Ada, 'hello')"
			);
			places.Universe.Tick(TICK);
			places.Universe.Tick(TICK);
			places.Universe.Enter(places.Arena, [&](Store &store) {
				store.SetResource(scene::LocalPlayer{store.FindFirstChild(scene::PlayersOf(store), "Ada")});
				script::RuntimeLimits limits;
				limits.Role = script::HostRole::OfClient();
				const auto client = script::MakeRuntime(store, language, limits);
				REQUIRE(client != nullptr);
				const char *arrive = language == Language::Luau ? R"(
					local gui = Instance.new('ScreenGui')
					TeleportService:SetTeleportGui(gui)
					TeleportService:SetTeleportSetting('Volume', 0.5)
					assert(TeleportService:GetTeleportSetting('Volume') == 0.5)
					assert(TeleportService:GetArrivingTeleportGui() == nil)
					TeleportService.LocalPlayerArrivedFromTeleport:Connect(function(loading, data)
						assert(loading == nil and data == 'hello')
						mark('Arrivals', 'once')
					end)
				)"
																: R"(
					const gui = Instance.new('ScreenGui');
					TeleportService.SetTeleportGui(gui);
					TeleportService.SetTeleportSetting('Volume', 0.5);
					if (TeleportService.GetTeleportSetting('Volume') !== 0.5) throw new Error('setting');
					if (TeleportService.GetArrivingTeleportGui() !== null) throw new Error('gui');
					globalThis.arrivals = 0;
					TeleportService.LocalPlayerArrivedFromTeleport.Connect((loading, data) => {
						if (loading !== null || data !== 'hello') throw new Error('arrival');
						globalThis.arrivals++;
					});
				)";
				// A beat before anybody listens must not use the event up.
				CHECK(client->Heartbeat(TICK));
				const std::string notes = language == Language::Luau ? Places::MARK : "";
				const bool ran = client->Run(notes + arrive);
				INFO(client->LastError());
				REQUIRE(ran);
				CHECK(store.Alive(store.Resource<script::TeleportBaggage>()->LeavingGui));
				CHECK(client->Heartbeat(TICK));
				CHECK(client->Heartbeat(TICK));
				INFO(client->LastError());
				const std::string counted = language == Language::Luau
												? "assert(notes:GetAttribute('Arrivals') == 'once')"
												: "if (globalThis.arrivals !== 1) throw new Error('count');";
				CHECK(client->Run(notes + counted));
			});
		}
	}
}
