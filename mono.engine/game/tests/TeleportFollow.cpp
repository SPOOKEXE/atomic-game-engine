// The two ends of a teleport that every host shares: the server's answer to a
// client's request, and the client's way to the next server and back.

#include <engine/core/Name.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/TeleportFollow.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/TeleportRequest.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.teleportfollow")
TEST_DEPENDS("engine.game.play")

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using engine::game::PlayRoute;
	using engine::game::TeleportFollow;
	namespace game = engine::game;
	namespace scene = engine::scene;
	namespace script = engine::script;

	game::TeleportHandoff ToArena() {
		game::TeleportHandoff handoff;
		handoff.Place = "Arena";
		handoff.Token = std::string(64, 'a');
		handoff.Port = 7777;
		handoff.Identity.Value.fill(23);
		return handoff;
	}

	const PlayRoute ARENA{"10.0.0.7:7777", "arena-key"};
	const PlayRoute LOBBY{"10.0.0.7:7000", "lobby-key"};

	// A follow that has dialled the destination at time 1.
	TeleportFollow Dialled() {
		TeleportFollow follow;
		follow.Offer(ToArena(), ARENA, LOBBY, 0.0);
		const auto route = follow.Next(1.0);
		REQUIRE(route);
		REQUIRE(route->Address == ARENA.Address);
		REQUIRE(route->ServerKey == ARENA.ServerKey);
		return follow;
	}

	bool IsFresh(const std::vector<std::byte> &admission) {
		game::PortalSessionMessage message;
		return game::DecodePortalSession(admission, message) &&
			   message.Kind == game::PortalSessionKind::Fresh;
	}
}

TEST_CASE("a client claims its player at the destination, or goes back", "[game][teleport]") {
	SECTION("the destination takes the player") {
		TeleportFollow follow;
		CHECK(IsFresh(follow.Admission()));
		follow.Offer(ToArena(), ARENA, LOBBY, 0.0);
		// The old world runs on for a moment, so its scripts hear about it.
		CHECK_FALSE(follow.Next(TeleportFollow::LEAVING_SECONDS / 2));
		follow.Admitted();
		// A second handoff cannot redirect the first.
		follow.Offer(ToArena(), LOBBY, ARENA, 0.0);
		const auto route = follow.Next(1.0);
		REQUIRE(route);
		CHECK(route->Address == ARENA.Address);
		CHECK_FALSE(follow.Next(1.0));
		game::TeleportClaim claim;
		REQUIRE(game::DecodeTeleportClaim(follow.Admission(), claim));
		CHECK(claim.Token == std::string(64, 'a'));
		follow.Admitted();
		CHECK_FALSE(follow.Active());
		CHECK_FALSE(follow.TakeFailure());
		CHECK(IsFresh(follow.Admission()));
		CHECK_FALSE(follow.Next(1000.0));
	}

	SECTION("the destination refuses, so the client rejoins and then reports it") {
		TeleportFollow follow = Dialled();
		follow.Fail("the claim was refused");
		follow.Fail("the connection was lost");
		const auto back = follow.Next(2.0);
		REQUIRE(back);
		CHECK(back->Address == LOBBY.Address);
		CHECK(back->ServerKey == LOBBY.ServerKey);
		CHECK(IsFresh(follow.Admission()));
		CHECK_FALSE(follow.TakeFailure());
		follow.Admitted();
		const auto failure = follow.TakeFailure();
		REQUIRE(failure);
		CHECK(failure->State == script::TeleportState::Failed);
		CHECK(failure->Outcome == script::TeleportOutcome::Failure);
		CHECK(failure->Place == "Arena");
		CHECK(failure->Message == "the claim was refused");
		CHECK_FALSE(follow.TakeFailure());
	}

	SECTION("the destination never answers") {
		TeleportFollow follow = Dialled();
		CHECK_FALSE(follow.Next(1.0 + TeleportFollow::CLAIM_SECONDS / 2));
		REQUIRE(follow.Next(1.0 + TeleportFollow::CLAIM_SECONDS));
		CHECK(follow.Active());
		// The way back is gone too. The host's own redial takes over, and the
		// failure is still there to report wherever that lands.
		follow.Fail("the connection was lost");
		CHECK_FALSE(follow.Active());
		CHECK(follow.TakeFailure()->Message == "the destination did not answer");
	}

	SECTION("the person leaves by hand") {
		TeleportFollow follow = Dialled();
		follow.Cancel();
		CHECK_FALSE(follow.Active());
		CHECK_FALSE(follow.Next(1000.0));
		CHECK_FALSE(follow.TakeFailure());
	}
}

TEST_CASE("the game's policy decides a client's request", "[game][teleport]") {
	game::RegisterGameClasses();
	script::RegisterScriptComponents();
	engine::world::RegisterMailboxTypes();

	// The server's world and the client's copy of it.
	Store server("Lobby");
	Store client("Lobby (client)");
	for (Store *store : {&server, &client}) {
		store->SetResource(engine::world::Outbox{});
		store->SetResource(engine::world::Inbox{});
	}
	scene::InstallServices(server);
	scene::InstallServices(client);
	const Entity player = scene::AddPlayer(server, "Ada");
	const Entity local = scene::AddPlayer(client, "Ada");
	client.SetResource(scene::LocalPlayer{local});
	client.SetResource(engine::world::Replica{.Active = true, .Of = Name("Lobby"), .View = {}});

	const auto serverScripts = script::MakeRuntime(server, script::Language::Luau);
	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfClient();
	const auto clientScripts = script::MakeRuntime(client, script::Language::Luau, limits);
	const auto run = [](script::Runtime &scripts, const std::string &source) {
		// A chunk's globals are its own, so the world keeps what was heard.
		const bool ran = scripts.Run(R"(
			local notes = workspace:FindFirstChild('Notes') or Instance.new('Folder')
			notes.Name = 'Notes'
			notes.Parent = workspace
			local function mark(list, text)
				local count = (notes:GetAttribute(list .. 's') or 0) + 1
				notes:SetAttribute(list .. 's', count)
				notes:SetAttribute(list .. count, text)
			end
			local function heard(list, index) return notes:GetAttribute(list .. index) end
		)" + source);
		INFO(scripts.LastError());
		REQUIRE(ran);
	};
	run(*clientScripts, R"(
		assert(game.JobId == 'Lobby' and game.PlaceId == 'Lobby')
		TeleportService.TeleportResult:Connect(function(_, decision, message)
			mark('Answer', decision.Name .. ':' .. message)
		end)
		game:GetService('Players').LocalPlayer.OnTeleport:Connect(function(state, place)
			mark('Step', state.Name .. ':' .. place)
		end)
	)");

	// Sends what the client asked for and returns the answers to it.
	const auto exchange = [&](Entity owner) {
		std::vector<std::vector<std::byte>> sent;
		game::SubmitTeleportRequests(client, [&](std::span<const std::byte> bytes) {
			sent.emplace_back(bytes.begin(), bytes.end());
			return true;
		});
		for (const auto &bytes : sent) {
			const auto reply = game::AnswerTeleportRequest(serverScripts.get(), server, owner, bytes);
			REQUIRE(reply);
			CHECK(game::AcceptTeleportMessage(clientScripts.get(), client, *reply));
			// The same answer again calls no script.
			CHECK(game::AcceptTeleportMessage(clientScripts.get(), client, *reply));
		}
		CHECK(clientScripts->Heartbeat(1.0f / 60.0f));
		return sent.size();
	};

	run(*clientScripts, "TeleportService:Teleport('Arena')");
	bool accepted = false;
	game::SubmitTeleportRequests(client, [&](std::span<const std::byte>) {
		accepted = true;
		return false;
	});
	// A transport that would not take it leaves it queued.
	CHECK(accepted);
	CHECK(exchange(player) == 1);

	run(*serverScripts, R"(
		TeleportService.TeleportRequested = function(request)
			if request.Place ~= 'Arena' then
				return { Decision = Enum.TeleportRequestDecision.Denied, Message = 'not there' }
			end
			assert(request.Player.Name == 'Ada' and request.Data.Gold == 7)
			assert(request.SpawnName == 'North Gate')
			return { Decision = Enum.TeleportRequestDecision.Processed }
		end
	)");
	run(*clientScripts, "TeleportService:Teleport('Vault')");
	CHECK(exchange(player) == 1);
	CHECK_FALSE(script::IsTeleporting(server, player));
	// A connection with no player moves nobody, whatever the policy says.
	run(*clientScripts, "TeleportService:TeleportToSpawnByName('Arena', 'North Gate', nil, { Gold = 7 })");
	CHECK(exchange(engine::ecs::NULL_ENTITY) == 1);
	run(*clientScripts, "TeleportService:TeleportToSpawnByName('Arena', 'North Gate', nil, { Gold = 7 })");
	CHECK(exchange(player) == 1);
	CHECK(script::IsTeleporting(server, player));
	// The policy agreed, and the player is already on the way.
	run(*clientScripts, "TeleportService:TeleportToSpawnByName('Arena', 'North Gate', nil, { Gold = 7 })");
	CHECK(exchange(player) == 1);

	run(*clientScripts, R"(
		assert(heard('Answer', 's') == 5, heard('Answer', 's'))
		assert(string.find(heard('Answer', 1), 'NotProcessed:', 1, true), heard('Answer', 1))
		assert(heard('Answer', 2) == 'Denied:not there', heard('Answer', 2))
		assert(heard('Answer', 3) == 'Denied:teleport request arrived without an assigned player', heard('Answer', 3))
		assert(heard('Answer', 4) == 'Processed:', heard('Answer', 4))
		assert(string.find(heard('Answer', 5), 'Denied:', 1, true) and string.find(heard('Answer', 5), 'already', 1, true), heard('Answer', 5))
	)");

	uint64_t cursor = 1;
	for (const auto &[about, bytes] : game::TeleportNoticeMessages(server, cursor)) {
		CHECK(about == player);
		CHECK(game::AcceptTeleportMessage(clientScripts.get(), client, bytes));
	}
	CHECK(game::TeleportNoticeMessages(server, cursor).empty());
	CHECK(clientScripts->Heartbeat(1.0f / 60.0f));
	run(*clientScripts, "assert(heard('Step', heard('Step', 's')) == 'Started:Arena', heard('Step', 1))");

	const std::vector<std::byte> foreign{std::byte{0xff}};
	CHECK_FALSE(game::AnswerTeleportRequest(serverScripts.get(), server, player, foreign));
	CHECK_FALSE(game::AcceptTeleportMessage(clientScripts.get(), client, foreign));
}

TEST_CASE("a loading gui and settings survive the change of world", "[game][teleport]") {
	game::RegisterGameClasses();
	script::RegisterScriptComponents();
	Store leaving("Lobby (client)");
	scene::InstallServices(leaving);
	const auto make = [&](const char *type, const char *name) {
		const Entity made = leaving.CreatePredictedInstance(engine::ecs::Classes::Find(Name(type)), name);
		leaving.Set(made, engine::ecs::ClientLocal{});
		return made;
	};
	const Entity gui = make("ScreenGui", "Loading");
	const Entity label = make("TextLabel", "Caption");
	REQUIRE(leaving.SetParent(label, gui));
	const engine::core::UDim2 size{{1.0f, 0.0f}, {0.5f, 12.0f}};
	REQUIRE(leaving.SetProperty(label, Name("Size"), &size, sizeof(size)));
	script::TeleportBaggage baggage;
	baggage.LeavingGui = gui;
	script::ScriptValue volume{script::ValueTag::Number};
	volume.Number = 0.5;
	baggage.Settings["Volume"] = volume;
	leaving.SetResource(std::move(baggage));
	// A game file still never holds a viewer's own instances.
	CHECK(game::WriteInstanceDocument(leaving, gui).find("Caption") == std::string::npos);

	const game::TeleportLuggage luggage = game::PackTeleportLuggage(leaving);
	Store arriving("Arena (client)");
	scene::InstallServices(arriving);
	// A client unpacks into a replica, which refuses ordinary writes.
	arriving.SetAdoptOnly(true);
	game::UnpackTeleportLuggage(arriving, luggage);
	const auto *arrived = arriving.Resource<script::TeleportBaggage>();
	REQUIRE(arrived != nullptr);
	CHECK(arrived->LeavingGui == engine::ecs::NULL_ENTITY);
	CHECK(arrived->Settings.at("Volume").Number == 0.5);
	REQUIRE(arriving.Alive(arrived->ArrivedGui));
	CHECK(arriving.InstanceNameOf(arrived->ArrivedGui) == Name("Loading"));
	CHECK(arriving.ParentOf(arrived->ArrivedGui) == engine::ecs::NULL_ENTITY);
	const Entity caption = arriving.FindFirstChild(arrived->ArrivedGui, "Caption");
	REQUIRE(caption != engine::ecs::NULL_ENTITY);
	engine::core::UDim2 carried;
	REQUIRE(arriving.GetProperty(caption, Name("Size"), &carried, sizeof(carried)));
	CHECK(carried == size);
	CHECK(engine::ecs::IsClientLocalInstance(arriving, arrived->ArrivedGui));
}
