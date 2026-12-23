// One game script and one script in a cell, with two players, in a whole town and in one
// that is split: what they see and what the clients hear is the same.

#include "ShardHalves.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/scene/Chat.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardCommons.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/ShardCopies.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <set>

TEST_SUITE_ID("engine.game.shardscripts")
TEST_DEPENDS("engine.game.shardghosts")
TEST_DEPENDS("engine.scripthost.remoteevent")

using namespace shard_halves;

namespace {
	constexpr std::string_view GAME = R"(
local Players = game:GetService("Players")
local Shared = game:GetService("ReplicatedStorage")
local board = Shared.Board
local joined, left = 0, 0
local function add(player)
	joined += 1
	board:SetAttribute("joined", joined)
	board:SetAttribute("listed", #Players:GetPlayers())
	local score = Instance.new("IntValue")
	score.Name = player.Name
	score.Parent = board
end
for _, player in Players:GetPlayers() do add(player) end
Players.PlayerAdded:Connect(add)
Players.PlayerRemoving:Connect(function(player)
	left += 1
	board:SetAttribute("left", left)
	board:SetAttribute("gone", player.Name)
end)
Shared.Score.OnServerEvent:Connect(function(player, value)
	local score = board:FindFirstChild(player.Name)
	if value ~= score.Value + 1 then board:SetAttribute("fault", player.Name .. value) end
	score.Value = value
	Shared.Score:FireClient(player, "score " .. value)
end)
Shared.Ask.OnServerInvoke = function(player, what)
	return what .. " for " .. player.Name
end
)";
	constexpr std::string_view BELL = R"(
local Shared = game:GetService("ReplicatedStorage")
local bell = script.Parent
local rung = 0
Shared.Ring.OnServerEvent:Connect(function(player)
	rung += 1
	bell:SetAttribute("rung", rung)
	Shared.Ring:FireAllClients("rung by " .. player.Name)
end)
local last = {}
Shared.Score.OnServerEvent:Connect(function(player, value)
	if value ~= (last[player.Name] or 0) + 1 then bell:SetAttribute("fault", player.Name .. value) end
	last[player.Name] = value
end)
Shared.Board:GetAttributeChangedSignal("joined"):Connect(function()
	bell:SetAttribute("joined", Shared.Board:GetAttribute("joined"))
end)
)";

	// In a cell of each shard: tells every player a number in each tick.
	constexpr std::string_view TELLS = R"(
local side, number = script.Parent.Name, 0
game:GetService("RunService").Heartbeat:Connect(function()
	number += 1
	game:GetService("ReplicatedStorage").Ring:FireAllClients(side .. " " .. number)
end)
)";

	// In a cell of each side.
	constexpr std::string_view BIRTHS = R"(
local Players = game:GetService("Players")
local births = 0
local function watch(player)
	player.CharacterAdded:Connect(function(character)
		if not character:FindFirstChild("Humanoid") then script.Parent:SetAttribute("fault", true) end
		births += 1
		script.Parent:SetAttribute("births", births)
		character.Humanoid.Died:Connect(function()
			script.Parent:SetAttribute("deaths", (script.Parent:GetAttribute("deaths") or 0) + 1)
		end)
	end)
end
for _, player in Players:GetPlayers() do watch(player) end
Players.PlayerAdded:Connect(watch)
)";

	// Outside cells: what a game does to every new character before its first wait.
	constexpr std::string_view DRESS = R"(
local Players = game:GetService("Players")
local board = game:GetService("ReplicatedStorage").Board
local function count(what)
	board:SetAttribute(what, (board:GetAttribute(what) or 0) + 1)
end
local function watch(player)
	player.CharacterRemoving:Connect(function(character)
		if character ~= player.Character then count("fault") end
		count("removed")
	end)
	player.CharacterAdded:Connect(function(character)
		character.Humanoid.Died:Connect(function()
			if character.Humanoid.Health > 0 or character.Parent == nil then count("fault") end
			count("died")
		end)
		local life = (player:GetAttribute("Life") or 0) + 1
		player:SetAttribute("Life", life)
		character:SetAttribute("Life", life)
		character.Humanoid.MaxHealth = 100 + life
		character.Humanoid.Health = 100 + life
		local sword = Instance.new("Tool")
		sword.Name = "Sword " .. life
		sword.Parent = player.Backpack
		if player:GetAttribute("Tied") then
			local weld = Instance.new("WeldConstraint")
			weld.Part0 = character.HumanoidRootPart
			weld.Part1 = game.ReplicatedStorage.Post
			weld.Parent = character
		end
	end)
end
for _, player in Players:GetPlayers() do watch(player) end
Players.PlayerAdded:Connect(watch)
)";
	// In StarterCharacterScripts.
	constexpr std::string_view SELF = R"(
local body = script.Parent
body:SetAttribute("Starts", (body:GetAttribute("Starts") or 0) + 1)
)";

	Entity Service(Store &store, std::string_view name) {
		return store.FindFirstRoot(name);
	}

	Entity Child(Store &store, Entity parent, std::string_view kind, std::string_view name) {
		const Entity made = store.CreateInstance(Classes::Find(Name(kind)), name);
		REQUIRE(store.SetParent(made, parent));
		return made;
	}

	double Number(const Store &store, Entity row, std::string_view name) {
		ecs::AttributeValue value;
		return store.Alive(row) && ecs::GetAttribute(store, row, Name(name), value) ? value.Double : -1.0;
	}

	struct Game {
		Halves Town;
		size_t Shards;
		std::vector<std::unique_ptr<script::Runtime>> Runtimes;
		std::map<std::string, std::vector<std::string>> Heard;
		std::map<std::string, Entity> Players;
		// Those whose connection has no room.
		std::set<std::string> Full;

		// @param tells Whether a script in each shard tells all players a number in each tick.
		explicit Game(uint32_t shards, bool tells = false)
			: Town(
				  [tells](Store &store) {
					  (void)script::ScriptClass();
					  (void)Block(store, "west floor", {-60.0f, 0.0f, 10.0f}, {130.0f, 1.0f, 40.0f}, true);
					  (void)Block(store, "east floor", {60.0f, 0.0f, 10.0f}, {130.0f, 1.0f, 40.0f}, true);
					  const Entity shared = Service(store, "ReplicatedStorage");
					  (void)Child(store, shared, "Folder", "Board");
					  (void)Child(store, shared, "Part", "Post");
					  (void)Child(store, shared, "RemoteEvent", "Score");
					  (void)Child(store, shared, "RemoteEvent", "Ring");
					  (void)Child(store, shared, "RemoteFunction", "Ask");
					  store.SetResource(script::SourceCache{});
					  auto &sources = *store.ResourceMutable<script::SourceCache>();
					  sources.Set(Name("game.luau"), GAME);
					  sources.Set(Name("bell.luau"), BELL);
					  const Entity game = script::MakeScript(store, "game.luau", "Game", false);
					  REQUIRE(store.SetParent(game, Service(store, "ServerScriptService")));
					  sources.Set(Name("dress.luau"), DRESS);
					  REQUIRE(store.SetParent(
						  script::MakeScript(store, "dress.luau", "Dress", false),
						  Service(store, "ServerScriptService")
					  ));
					  sources.Set(Name("self.luau"), SELF);
					  const Entity starter =
						  store.FindFirstChild(Service(store, "StarterPlayer"), "StarterCharacterScripts");
					  REQUIRE(
						  store.SetParent(script::MakeScript(store, "self.luau", "Self", false), starter)
					  );
					  const Entity bell = Block(store, "bell", {50.0f, 5.0f, 5.0f}, {1.0f, 1.0f, 1.0f}, true);
					  const Entity rings = script::MakeScript(store, "bell.luau", "Rings", false);
					  REQUIRE(store.SetParent(rings, bell));
					  sources.Set(Name("tells.luau"), TELLS);
					  for (const float at : {-50.0f, 20.0f, 65.0f, 90.0f}) {
						  if (!tells) break;
						  const Entity teller = Block(
							  store,
							  "teller" + std::to_string(static_cast<int>(at)),
							  {at, 9.0f, 5.0f},
							  {1.0f, 1.0f, 1.0f},
							  true
						  );
						  REQUIRE(
							  store.SetParent(script::MakeScript(store, "tells.luau", "Tells", false), teller)
						  );
					  }
					  // Each side of the town is where one team spawns.
					  sources.Set(Name("births.luau"), BIRTHS);
					  for (const bool east : {false, true}) {
						  const std::string side = east ? "east" : "west";
						  const core::Color3 colour{east ? 0.0f : 1.0f, 0.0f, east ? 1.0f : 0.0f};
						  const Entity team = Child(store, Service(store, "Teams"), "Team", side);
						  Set(store, team, "TeamColor", colour);
						  const Entity pad = Make(store, "SpawnLocation", side + " pad");
						  Set(store, pad, "Size", Vector3{4.0f, 1.0f, 4.0f});
						  Set(store, pad, "Position", Vector3{east ? 100.0f : -100.0f, 1.0f, 10.0f});
						  Set(store, pad, "Anchored", true);
						  Set(store, pad, "Neutral", false);
						  Set(store, pad, "TeamColor", colour);
						  const Entity births = script::MakeScript(store, "births.luau", "Births", false);
						  REQUIRE(store.SetParent(births, pad));
					  }
				  },
				  shards
			  ),
			  Shards(shards) {
			for (size_t shard = 0; shard < Shards; shard++)
				(void)Town.Machine.Worlds().Enter(
					Town.Ids[shard], [&](Store &store, ecs::Scheduler &systems) {
						script::RuntimeLimits limits;
						limits.Role = script::HostRole::OfServer();
						Runtimes.push_back(script::MakeRuntime(store, script::Language::Luau, limits));
						script::Runtime *runtime = Runtimes.back().get();
						REQUIRE(runtime->UpdateScripts() > 0);
						INFO(runtime->LastError());
						REQUIRE(runtime->LastError().empty());
						systems.Add("test.scripts", ecs::Phase::Simulation, [runtime](Store &live) {
							std::vector<Entity> spawned;
							(void)scene::UpdateRespawns(live, spawned);
							// What the controller's step says of who has no health.
							scene::BeginCharacterStateTick(live);
							std::vector<Entity> dead;
							live.Each<const scene::Humanoid>([&](Entity row, const scene::Humanoid &human) {
								if (human.Health <= 0.0f && !scene::IsGhost(live, row)) dead.push_back(row);
							});
							for (const Entity row : dead)
								scene::CommitCharacterState(
									live, row, Name(scene::DEAD_STATE), 0.0f, 0, 0.0f
								);
							(void)runtime->UpdateScripts();
							if (!runtime->Heartbeat(live.Time().Delta))
								WARN(live.Name() << ": " << runtime->LastError());
						});
					}
				);
		}

		~Game() {
			// A runtime goes before the store it hooked.
			for (size_t shard = 0; shard < Shards; shard++)
				(void)Town.Machine.Worlds().Enter(Town.Ids[shard], [&](Store &) { Runtimes[shard].reset(); });
		}

		// The shard that has a player, or nothing between two.
		size_t Of(const std::string &name) {
			for (size_t shard = 0; shard < Shards; shard++)
				if (Town.In(shard, [&](Store &store) { return scene::IsHere(store, Players.at(name)); }))
					return shard;
			return Shards;
		}

		void Join(size_t shard, const std::string &name, float x) {
			Players[name] = Town.In(shard, [&](Store &store) {
				const Entity player = scene::AddPlayer(store, name);
				(void)scene::LoadCharacter(store, player, CFrame(Vector3{x, 5.0f, 10.0f}));
				return player;
			});
		}

		void
		Say(const std::string &name, std::string_view remote, script::ScriptValue value, bool asks = false) {
			const size_t shard = Of(name);
			REQUIRE(shard < Shards);
			const bool taken = Town.In(shard, [&](Store &store) {
				const Entity event = store.FindFirstChild(Service(store, "ReplicatedStorage"), remote);
				script::ScriptValue arguments(script::ValueTag::Array);
				arguments.Items.push_back(std::move(value));
				std::vector<std::byte> message;
				if (!script::EncodeRemoteEvent(event, true, arguments, message)) return false;
				if (asks) {
					// The kind and the number of the question, as a client writes them.
					message[7] = std::byte{static_cast<uint8_t>(script::RemoteCallKind::Ask)};
					message[16] = std::byte{1};
				}
				return script::AcceptRemoteEvent(store, message, Players.at(name));
			});
			REQUIRE(taken);
		}

		void Tick(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				Town.Tick();
				for (const auto &[name, player] : Players) {
					const size_t shard = Of(name);
					if (shard == Shards) continue;
					(void)Town.In(shard, [&](Store &store) {
						script::DeliverRemoteEvents(store, player, [&](std::span<const std::byte> message) {
							if (Full.contains(name)) return false;
							script::ScriptValue values;
							REQUIRE(
								script::Decode(message.subspan(24), values, true) == script::CodecStatus::Ok
							);
							REQUIRE_FALSE(values.Items.empty());
							Heard[name].push_back(values.Items.front().Text);
							return true;
						});
						return true;
					});
				}
			}
		}
	};

	script::ScriptValue Amount(double amount) {
		script::ScriptValue value(script::ValueTag::Number);
		value.Number = amount;
		return value;
	}
	script::ScriptValue Words(std::string_view text) {
		script::ScriptValue value(script::ValueTag::String);
		value.Text = text;
		return value;
	}
}

TEST_CASE("players in two shards hear each other once and in one order", "[game][shards][textchat]") {
	const uint32_t shards = GENERATE(1u, 2u);
	INFO(shards << " shards");
	Game game(shards);
	const size_t east = shards - 1;
	(void)game.Town.In(0, [](Store &store) {
		script::ReachTextChat(store).Fanout = true;
		script::ReachTextChat(store).MessagesPerWindow = 40;
		return true;
	});
	game.Tick(5);
	game.Join(0, "ann", -25.0f);
	game.Join(east, "bob", 60.0f);
	game.Tick(40);

	std::map<std::string, std::vector<std::string>> heard;
	const auto say =
		[&](const std::string &name, std::string_view text, std::string_view channel = "General") {
			(void)game.Town.In(game.Of(name), [&](Store &store) {
				(void)script::SubmitTextChat(store, game.Players[name], channel, text);
				return true;
			});
		};
	// @param who Whose connection has room.
	const auto tick = [&](int ticks, const std::vector<std::string> &who) {
		for (int at = 0; at < ticks; at++) {
			game.Tick();
			for (const std::string &name : who)
				(void)game.Town.In(game.Of(name), [&](Store &store) {
					script::DeliverTextChat(
						store, game.Players[name], [&](const script::TextChatMessage &message) {
							heard[name].push_back(
								message.SenderName + ": " + message.Text + " " +
								std::string(script::TextChatStatusName(message.Status))
							);
							return true;
						}
					);
					return true;
				});
		}
	};
	const std::vector<std::string> both{"ann", "bob"};
	for (int line = 0; line < 10; line++) {
		say("ann", "a" + std::to_string(line));
		say("bob", "b" + std::to_string(line));
		if (line == 4)
			(void)game.Town.In(east, [](Store &store) {
				CHECK(
					script::PostSystemMessage(store, "System", "the bridge is up") ==
					script::TextChatStatus::Success
				);
				return true;
			});
		tick(1, both);
	}
	tick(10, both);
	REQUIRE(heard["ann"].size() == 21);
	CHECK(heard["ann"] == heard["bob"]);
	std::vector<std::string> sorted = heard["ann"];
	std::ranges::sort(sorted);
	CHECK(std::ranges::adjacent_find(sorted) == sorted.end());
	CHECK(std::ranges::count(sorted, "System: the bridge is up Success") == 1);
	for (const char letter : {'a', 'b'}) {
		std::vector<std::string> said;
		for (const std::string &line : heard["bob"])
			if (line.starts_with(letter == 'a' ? "ann" : "bob")) said.push_back(line);
		std::vector<std::string> wanted;
		for (int line = 0; line < 10; line++)
			wanted.push_back(
				std::string(letter == 'a' ? "ann: a" : "bob: b") + std::to_string(line) + " Success"
			);
		CHECK(said == wanted);
	}

	// A refusal is for who it is about, whichever shard they are in, and a channel nobody
	// has is not kept as a name.
	heard.clear();
	say("bob", "hello", "a channel nobody has");
	say("bob", " ");
	say("bob", "spoof", "System");
	tick(10, both);
	CHECK(
		heard["bob"] ==
		std::vector<std::string>{"bob: hello UnknownChannel", "bob:   Empty", "bob: spoof NotMember"}
	);
	CHECK(heard["ann"].empty());
	CHECK_FALSE(Name::Exists("a channel nobody has"));
	(void)game.Town.In(0, [&](Store &store) {
		script::ReachTextChat(store).MessagesPerWindow = 11;
		scene::ChatMember *member = store.GetMutable<scene::ChatMember>(
			scene::FindChatMember(store, scene::FindChatChannel(store, "General"), game.Players["ann"])
		);
		REQUIRE(member != nullptr);
		member->Muted = true;
		return true;
	});
	heard.clear();
	say("ann", "muted");
	say("bob", "the last");
	say("bob", "too much");
	tick(10, both);
	CHECK(heard["ann"] == std::vector<std::string>{"ann: muted Muted", "bob: the last Success"});
	CHECK(heard["bob"] == std::vector<std::string>{"bob: the last Success", "bob: too much Throttled"});

	// What ann has not been sent yet follows her over the border.
	heard.clear();
	(void)game.Town.In(0, [&](Store &store) {
		script::ReachTextChat(store).MessagesPerWindow = 100;
		return true;
	});
	for (int line = 0; line < 3; line++)
		say("bob", "wait " + std::to_string(line));
	tick(6, {"bob"});
	(void)game.Town.In(0, [&](Store &store) {
		scene::ShardPassenger ready;
		ready.ReadyFor = 2;
		store.Set(game.Players["ann"], ready);
		const Entity root = store.Get<scene::Character>(scene::CharacterOf(store, game.Players["ann"]))->Root;
		store.Set(root, scene::Transform{CFrame(Vector3{25.0f, 5.0f, 10.0f})});
		return true;
	});
	for (int line = 3; line < 15; line++) {
		say("bob", "wait " + std::to_string(line));
		tick(1, {"bob"});
	}
	tick(10, {"bob"});
	REQUIRE(game.Of("ann") == east);
	CHECK(heard["ann"].empty());
	tick(10, both);
	REQUIRE(heard["bob"].size() == 15);
	CHECK(heard["ann"] == heard["bob"]);

	// Everybody who asks for the last messages reads the same.
	std::vector<std::vector<std::string>> logs(shards);
	for (size_t shard = 0; shard < shards; shard++)
		(void)game.Town.In(shard, [&](Store &store) {
			for (const script::TextChatMessage &message : script::TextChatLogOf(store))
				logs[shard].push_back(std::to_string(message.Id) + message.Text);
			return true;
		});
	CHECK(logs.front().size() == 37);
	CHECK(logs.front() == logs.back());

	if (shards == 1) return;
	// Bytes that are no text message of the home shard change nothing.
	(void)game.Town.In(1, [&](Store &store) {
		CHECK(
			script::ShardCopyRefusal(store, scene::FindChatChannel(store, "General"), "DisplaySystemMessage")
				.empty()
		);
		CHECK_FALSE(
			script::ShardCopyRefusal(store, scene::FindChatChannel(store, "General"), "SetAttribute").empty()
		);
		return true;
	});
}

TEST_CASE("nobody pushes out or speaks for a player of another shard", "[game][shards][scripting]") {
	Game game(2);
	(void)game.Town.In(0, [](Store &store) {
		script::ReachTextChat(store).Fanout = true;
		return true;
	});
	game.Tick(5);
	game.Join(0, "ann", -25.0f);
	game.Join(1, "bob", 60.0f);
	// With such names a refusal is larger than what it answers, so more waits every tick.
	std::vector<std::string> crowd;
	for (const char *name : {"c0", "c1", "c2", "c3"})
		crowd.push_back(name + std::string(120, 'c'));
	for (const std::string &name : crowd)
		game.Join(1, name, 70.0f);
	game.Tick(20);
	const auto chat = [&](size_t shard, const std::string &name, std::string_view text) {
		(void)game.Town.In(shard, [&](Store &store) {
			(void)script::SubmitTextChat(store, game.Players[name], "General", text);
			return true;
		});
	};
	std::vector<std::string> heard;
	const auto listen = [&] {
		(void)game.Town.In(1, [&](Store &store) {
			script::DeliverTextChat(store, game.Players["bob"], [&](const script::TextChatMessage &message) {
				heard.push_back(message.SenderName + ": " + message.Text);
				return true;
			});
			return true;
		});
	};

	// Four clients say what is refused, as fast as they can. What the home shard sends to
	// others there still comes, once and in order.
	for (int tick = 0; tick < 40; tick++) {
		for (const std::string &name : crowd)
			for (int line = 0; line < 256; line++)
				chat(1, name, "x");
		if (tick >= 25 && tick < 30) chat(0, "ann", "line " + std::to_string(tick));
		if (tick == 25) game.Say("ann", "Ring", {});
		game.Tick();
		listen();
	}
	for (int tick = 0; tick < 60; tick++) {
		game.Tick();
		listen();
	}
	std::erase_if(heard, [](const std::string &line) { return !line.starts_with("ann"); });
	CHECK(
		heard == std::vector<std::string>{
					 "ann: line 25", "ann: line 26", "ann: line 27", "ann: line 28", "ann: line 29"
				 }
	);
	CHECK(std::ranges::count(game.Heard["bob"], "rung by ann") == 1);

	// The host of shard 1 says it has ann, who never was there. What its own players say
	// after that is heard all the same.
	const auto forge = [&](std::string_view remote) {
		(void)game.Town.In(1, [&](Store &store) {
			script::ScriptValue arguments(script::ValueTag::Array);
			arguments.Items.push_back(Amount(1.0));
			std::vector<std::byte> message;
			const Entity event = store.FindFirstChild(Service(store, "ReplicatedStorage"), remote);
			REQUIRE(script::EncodeRemoteEvent(event, true, arguments, message));
			(void)script::AcceptRemoteEvent(store, message, game.Players["ann"]);
			return true;
		});
	};
	chat(1, "ann", "forged");
	forge("Score");
	game.Say("bob", "Score", Amount(1.0));
	game.Tick(20);
	(void)game.Town.In(0, [&](Store &store) {
		CHECK(std::ranges::none_of(script::TextChatLogOf(store), [](const script::TextChatMessage &message) {
			return message.Text == "forged";
		}));
		const Entity board = store.FindFirstChild(Service(store, "ReplicatedStorage"), "Board");
		for (const auto &[name, score] : std::map<std::string, int64_t>{{"ann", 0}, {"bob", 1}}) {
			INFO(name);
			int64_t value = -1;
			REQUIRE(
				store.GetProperty(store.FindFirstChild(board, name), Name("Value"), &value, sizeof(value))
			);
			CHECK(value == score);
		}
		return true;
	});
}

TEST_CASE("one game script does the same in a whole town and in a split one", "[game][shards][scripting]") {
	const uint32_t shards = GENERATE(1u, 2u);
	INFO(shards << " shards");
	Game game(shards);
	const size_t east = shards - 1;
	game.Tick(5);
	game.Join(0, "ann", -25.0f);
	game.Join(east, "bob", 60.0f);
	game.Tick(20);

	for (int value = 1; value <= 20; value++) {
		game.Say("ann", "Score", Amount(value));
		game.Say("bob", "Score", Amount(value));
		if (value == 5) game.Say("bob", "Ring", {});
		if (value == 9) game.Say("ann", "Ring", {});
		game.Tick();
	}
	game.Say("bob", "Ask", Words("a word"), true);
	game.Tick(20);

	// Ann walks over the border, and goes on where she is.
	const size_t before = game.Of("ann");
	(void)game.Town.In(before, [&](Store &store) {
		const Entity ann = game.Players["ann"];
		scene::ShardPassenger ready;
		ready.ReadyFor = 2;
		store.Set(ann, ready);
		const Entity root = store.Get<scene::Character>(scene::CharacterOf(store, ann))->Root;
		store.Set(root, scene::Transform{CFrame(Vector3{25.0f, 5.0f, 10.0f})});
		return true;
	});
	int missed = 0, said = 20;
	for (int tick = 0; tick < 20; tick++) {
		// Both handlers hear what she says on the way in the order she said it.
		if (game.Of("ann") < shards) game.Say("ann", "Score", Amount(++said));
		game.Tick();
		// She is in nobody's hands for a moment, and in everybody's list all the time.
		for (size_t shard = 0; shard < shards; shard++)
			missed +=
				game.Town.In(
					shard,
					[&](Store &store) {
						return store.FindFirstChild(scene::PlayersOf(store), "ann") == game.Players["ann"];
					}
				)
					? 0
					: 1;
	}
	CHECK(missed == 0);
	REQUIRE(game.Of("ann") == east);
	for (int more = 0; more < 5; more++) {
		game.Say("ann", "Score", Amount(++said));
		game.Tick();
	}
	CHECK(said > 35);
	game.Tick(20);
	CHECK(game.Of("ann") == east);
	(void)game.Town.In(game.Of("bob"), [&](Store &store) {
		(void)scene::RemoveCharacter(store, game.Players["bob"]);
		store.DestroyInstance(game.Players["bob"]);
		return true;
	});
	game.Tick(20);

	// Every shard has the same board and the same list, whoever wrote it.
	for (size_t shard = 0; shard < shards; shard++) {
		INFO("shard " << shard);
		(void)game.Town.In(shard, [&](Store &store) {
			const Entity board = store.FindFirstChild(Service(store, "ReplicatedStorage"), "Board");
			CHECK(Number(store, board, "joined") == 2.0);
			CHECK(Number(store, board, "left") == 1.0);
			ecs::AttributeValue gone;
			REQUIRE(ecs::GetAttribute(store, board, Name("gone"), gone));
			CHECK(gone.String == "bob");
			ecs::AttributeValue fault;
			CHECK_FALSE(ecs::GetAttribute(store, board, Name("fault"), fault));
			for (const auto &[name, score] : std::map<std::string, int64_t>{{"ann", said}, {"bob", 20}}) {
				INFO(name);
				const Entity row = store.FindFirstChild(board, name);
				REQUIRE(row != NULL_ENTITY);
				int64_t value = 0;
				REQUIRE(store.GetProperty(row, Name("Value"), &value, sizeof(value)));
				CHECK(value == score);
			}
			std::vector<std::string> listed;
			store.EachChild(scene::PlayersOf(store), [&](Entity player) {
				listed.emplace_back(store.InstanceNameOf(player).Text());
			});
			CHECK(listed == std::vector<std::string>{"ann"});
			return true;
		});
	}
	(void)game.Town.In(east, [&](Store &store) {
		const Entity bell = store.FindFirstChild(scene::WorkspaceOf(store), "bell");
		CHECK(Number(store, bell, "rung") == 2.0);
		CHECK(Number(store, bell, "joined") == 2.0);
		ecs::AttributeValue fault;
		CHECK_FALSE(ecs::GetAttribute(store, bell, Name("fault"), fault));
		return true;
	});

	// Each client heard what is for it, once and in the order it was said.
	const auto scores = [&](const std::string &name) {
		std::vector<std::string> out;
		for (const std::string &line : game.Heard[name])
			if (line.starts_with("score")) out.push_back(line);
		return out;
	};
	for (const auto &[name, last] : std::map<std::string, int>{{"ann", said}, {"bob", 20}}) {
		INFO(name);
		std::vector<std::string> wanted;
		for (int value = 1; value <= last; value++)
			wanted.push_back("score " + std::to_string(value));
		CHECK(scores(name) == wanted);
		CHECK(std::ranges::count(game.Heard[name], "rung by bob") == 1);
		CHECK(std::ranges::count(game.Heard[name], "rung by ann") == 1);
	}
	CHECK(std::ranges::count(game.Heard["bob"], "a word for bob") == 1);

	if (shards == 1) return;
	// What the home shard owns is not written in another one, and it is said who does.
	(void)game.Town.In(1, [&](Store &store) {
		const Entity shared = Service(store, "ReplicatedStorage");
		const Entity board = store.FindFirstChild(shared, "Board");
		CHECK(script::ShardCopyRefusal(store, board).find("'Town'") != std::string::npos);
		CHECK(script::ShardCopyRefusal(store, shared, "SetAttribute").find("'Town'") != std::string::npos);
		CHECK(script::ShardCopyRefusal(store, shared, "GetChildren").empty());
		CHECK(
			script::ShardCopyRefusal(store, store.FindFirstChild(shared, "Ring"), "FireAllClients").empty()
		);
		return true;
	});
	(void)game.Town.In(0, [&](Store &store) {
		CHECK(
			script::ShardCopyRefusal(
				store, store.FindFirstChild(Service(store, "ReplicatedStorage"), "Board")
			)
				.empty()
		);
		CHECK(scene::GhostOwnerOf(store, game.Players["ann"]) == "Town~1");
		return true;
	});
}

TEST_CASE("what a player is told stays in order over every border", "[game][shards][scripting]") {
	const uint32_t shards = GENERATE(2u, 3u, 4u);
	INFO(shards << " shards");
	Game game(shards, true);
	(void)game.Town.In(0, [](Store &store) {
		script::ReachTextChat(store).Fanout = true;
		return true;
	});
	game.Tick(5);
	game.Join(0, "ann", -25.0f);
	game.Tick(20);

	std::vector<int> lines;
	int longest = 0;
	// Every shard says a line in each tick too, and the home shard numbers them.
	const auto tick = [&] {
		for (size_t shard = 0; shard < shards; shard++)
			(void)game.Town.In(shard, [&](Store &store) {
				(void)script::PostSystemMessage(store, "System", "a line");
				return true;
			});
		const size_t heard = game.Heard["ann"].size();
		game.Tick();
		const size_t at = game.Of("ann");
		if (at < shards && !game.Full.contains("ann"))
			(void)game.Town.In(at, [&](Store &store) {
				script::DeliverTextChat(
					store, game.Players["ann"], [&](const script::TextChatMessage &message) {
						lines.push_back(static_cast<int>(message.Id));
						return true;
					}
				);
				return true;
			});
		return game.Heard["ann"].size() > heard;
	};
	const auto go = [&](size_t to) {
		(void)game.Town.In(game.Of("ann"), [&](Store &store) {
			scene::ShardPassenger ready;
			ready.ReadyFor = static_cast<uint32_t>(to) + 1;
			store.Set(game.Players["ann"], ready);
			const Entity root =
				store.Get<scene::Character>(scene::CharacterOf(store, game.Players["ann"]))->Root;
			const float x = to == 0 ? -25.0f : to == 1 ? 20.0f : to + 1 == shards ? 90.0f : 60.0f;
			store.Set(root, scene::Transform{CFrame(Vector3{x, 5.0f, 10.0f})});
			return true;
		});
		for (int wait = 0; game.Of("ann") != to; wait++) {
			REQUIRE(wait < 30);
			(void)tick();
		}
	};
	std::vector<size_t> way{1, 0};
	if (shards == 3) way = {1, 2, 1, 0, 1, 0};
	if (shards == 4) way = {1, 2, 3, 2, 1, 0};
	// Her connection has no room for some ticks before she crosses, and has some at once after it.
	for (const int full : {0, 1, 2, 3, 6}) {
		for (const size_t to : way) {
			INFO("to " << to << " after " << full << " ticks without room");
			if (full > 0) game.Full.insert("ann");
			for (int at = 0; at < full; at++)
				(void)tick();
			go(to);
			game.Full.clear();
			int silent = 0;
			while (!tick()) {
				silent++;
				REQUIRE(silent < 30);
			}
			longest = std::max(longest, silent);
			for (int at = 0; at < 8; at++)
				(void)tick();
		}
	}
	for (int at = 0; at < 10; at++)
		(void)tick();
	// Held back for a few ticks only.
	CHECK(longest <= static_cast<int>(shards) + 1);

	std::map<std::string, std::vector<int>> told;
	for (const std::string &line : game.Heard["ann"])
		if (line.starts_with("teller")) {
			const size_t space = line.find(' ');
			told[line.substr(0, space)].push_back(std::stoi(line.substr(space + 1)));
		}
	told["chat"] = lines;
	CHECK(told.size() == 5);
	for (const auto &[from, numbers] : told) {
		INFO(from);
		REQUIRE(numbers.size() > 100);
		std::string wrong;
		for (size_t at = 1; at < numbers.size(); at++)
			if (numbers[at] != numbers[at - 1] + 1)
				wrong += std::to_string(numbers[at]) + " after " + std::to_string(numbers[at - 1]) + ", ";
		CHECK(wrong == "");
	}
}

TEST_CASE("who dies in one shard and spawns in another is the same player", "[game][shards][scripting]") {
	const uint32_t shards = GENERATE(1u, 2u);
	INFO(shards << " shards");
	Game game(shards);
	game.Tick(5);
	game.Join(0, "ann", -25.0f);
	const Entity ann = game.Players["ann"];
	Entity stats, coins;
	(void)game.Town.In(0, [&](Store &store) {
		stats = Child(store, ann, "Folder", "leaderstats");
		coins = Child(store, stats, "IntValue", "Coins");
		Set(store, ann, "RespawnTime", 0.05f);
		return true;
	});
	game.Tick(10);

	constexpr int LIVES = 20;
	for (int life = 1; life <= LIVES; life++) {
		INFO("life " << life);
		const bool east = life % 2 == 1;
		const size_t to = east ? shards - 1 : 0;
		const size_t from = game.Of("ann");
		REQUIRE(from < shards);
		const Entity body = game.Town.In(from, [&](Store &store) {
			const Entity team = store.FindFirstChild(Service(store, "Teams"), east ? "east" : "west");
			Set(store, ann, "Team", team);
			int64_t value = -1;
			REQUIRE(store.GetProperty(coins, Name("Value"), &value, sizeof(value)));
			CHECK(value == life - 1);
			value = life;
			Set(store, coins, "Value", value);
			ecs::AttributeValue mark;
			mark.Type = ecs::PropertyType::Double;
			mark.Double = life;
			REQUIRE(ecs::SetAttribute(store, ann, Name("life"), mark));
			scene::ShardPassenger ready;
			ready.ReadyFor = static_cast<uint32_t>(to) + 1;
			store.Set(ann, ready);
			const Entity old = scene::CharacterOf(store, ann);
			REQUIRE(scene::TakeDamage(store, store.Get<scene::Character>(old)->Humanoid, 1000.0f));
			return old;
		});
		bool stands = false;
		for (int tick = 0; tick < 60 && !stands; tick++) {
			game.Tick();
			if (game.Of("ann") != to) continue;
			stands = game.Town.In(to, [&](Store &store) {
				const Entity now = scene::CharacterOf(store, ann);
				return now != NULL_ENTITY && now != body && !store.Has<scene::Suspended>(now) &&
					   !store.Has<scene::ShardBirth>(ann);
			});
		}
		REQUIRE(stands);
		// Its own scripts start here.
		game.Tick(2);
		(void)game.Town.In(to, [&](Store &store) {
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, ann));
			const float x = store.Get<scene::Transform>(rig->Root)->Frame.Position.X;
			CHECK(std::abs(x - (east ? 100.0f : -100.0f)) < 3.0f);
			CHECK(store.ParentOf(stats) == ann);
			CHECK(store.ParentOf(coins) == stats);
			CHECK(Number(store, ann, "life") == life);
			// What the game script did to it in the home shard, before the first wait.
			const double born = life + 1;
			const Entity model = scene::CharacterOf(store, ann);
			const auto *human = store.Get<scene::Humanoid>(rig->Humanoid);
			CHECK(Number(store, ann, "Life") == born);
			CHECK(Number(store, model, "Life") == born);
			CHECK(human->MaxHealth == static_cast<float>(100.0 + born));
			CHECK(human->Health == static_cast<float>(100.0 + born));
			std::vector<std::string> tools;
			store.EachChild(store.FindFirstChild(ann, "Backpack"), [&](Entity tool) {
				tools.emplace_back(store.InstanceNameOf(tool).Text());
			});
			CHECK(tools == std::vector<std::string>{"Sword " + std::to_string(life + 1)});
			CHECK(Number(store, model, "Starts") == 1.0);
			return true;
		});
	}
	game.Tick(20);
	double births = 0.0;
	for (size_t shard = 0; shard < shards; shard++) {
		(void)game.Town.In(shard, [&](Store &store) {
			const Entity board = store.FindFirstChild(Service(store, "ReplicatedStorage"), "Board");
			CHECK(Number(store, board, "joined") == 1.0);
			CHECK(Number(store, board, "left") == -1.0);
			CHECK(store.FindFirstChild(scene::PlayersOf(store), "ann") == ann);
			for (const char *side : {"west pad", "east pad"}) {
				const Entity pad = store.FindFirstChild(scene::WorkspaceOf(store), side);
				if (pad == NULL_ENTITY || scene::IsGhost(store, pad)) continue;
				ecs::AttributeValue fault;
				CHECK_FALSE(ecs::GetAttribute(store, pad, Name("fault"), fault));
				if (shards == 1) CHECK(Number(store, pad, "births") == LIVES + 1.0);
				births += std::max(Number(store, pad, "births"), 0.0);
			}
			return true;
		});
	}
	// The home shard hears of all of them, and the other one of those that stand there.
	CHECK(births == (shards == 1 ? 2.0 * (LIVES + 1.0) : LIVES + 1.0 + LIVES / 2.0));
}

TEST_CASE("a script asks for a character in any shard", "[game][shards][scripting]") {
	const uint32_t shards = GENERATE(1u, 2u);
	INFO(shards << " shards");
	Game game(shards);
	const size_t east = shards - 1;
	const auto run = [&](size_t shard, std::string_view source) {
		return game.Town.In(shard, [&](Store &) {
			return game.Runtimes[shard]->Run(source) ? std::string() : game.Runtimes[shard]->LastError();
		});
	};
	CHECK(run(0, "game.Players.CharacterAutoLoads = false") == "");
	game.Tick(5);
	game.Join(east, "ann", 60.0f);
	const Entity ann = game.Players["ann"];
	game.Tick(10);
	const auto body = [&](size_t shard) {
		return game.Town.In(shard, [&](Store &store) { return scene::CharacterOf(store, ann); });
	};
	const auto stands = [&](size_t shard, float x) {
		return game.Town.In(shard, [&](Store &store) {
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, ann));
			if (!scene::IsHere(store, ann) || rig == nullptr || store.Has<scene::ShardBirth>(ann))
				return false;
			return std::abs(store.Get<scene::Transform>(rig->Root)->Frame.Position.X - x) < 3.0f;
		});
	};
	const Entity first = body(east);
	REQUIRE(first != NULL_ENTITY);
	(void)game.Town.In(east, [&](Store &store) {
		Set(store, ann, "Team", store.FindFirstChild(Service(store, "Teams"), "east"));
		REQUIRE(scene::TakeDamage(store, store.Get<scene::Character>(first)->Humanoid, 1000.0f));
		return true;
	});
	game.Tick(20);
	// Nobody gives them one unasked.
	CHECK(body(east) == first);
	const auto ask = [&](size_t shard) {
		const Entity before = body(east);
		CHECK(run(shard, "game.Players.ann:LoadCharacter()") == "");
		game.Tick(20);
		CHECK(stands(east, 100.0f));
		CHECK(body(east) != before);
	};
	// From the home shard, and from the one that has the player.
	ask(0);
	ask(east);
	(void)game.Town.In(east, [&](Store &store) {
		CHECK(Number(store, scene::CharacterOf(store, ann), "Life") == (shards == 1 ? 3.0 : 2.0));
		return true;
	});

	// Tied to something in no cell, it cannot go, and stands in the home shard.
	CHECK(run(east, "game.Players.ann:SetAttribute('Tied', true)") == "");
	CHECK(run(east, "game.Players.ann:LoadCharacter()") == "");
	game.Tick(20);
	CHECK(stands(0, 100.0f));
	(void)game.Town.In(0, [&](Store &store) {
		CHECK(Number(store, scene::CharacterOf(store, ann), "Starts") == 1.0);
		return true;
	});
}

TEST_CASE("the game hears each death once, wherever the character is", "[game][shards][scripting]") {
	const uint32_t shards = GENERATE(1u, 2u);
	INFO(shards << " shards");
	Game game(shards);
	const size_t last = shards - 1;
	game.Tick(5);
	game.Join(0, "ann", -25.0f);
	const Entity ann = game.Players["ann"];
	(void)game.Town.In(0, [&](Store &store) {
		Set(store, ann, "RespawnTime", 0.05f);
		return true;
	});
	const auto run = [&](std::string_view source) {
		return game.Town.In(0, [&](Store &) {
			return game.Runtimes[0]->Run(source) ? std::string() : game.Runtimes[0]->LastError();
		});
	};
	// In the shard that has her, once she is in one.
	const auto withAnn = [&](const auto &body) {
		for (int tick = 0; tick < 30; tick++) {
			if (const size_t at = game.Of("ann"); at < shards)
				return game.Town.In(at, [&](Store &store) { return body(store); });
			game.Tick();
		}
		FAIL("she is in no shard");
		return false;
	};
	const auto ready = [&](size_t to) {
		(void)withAnn([&](Store &store) {
			scene::ShardPassenger passenger;
			passenger.ReadyFor = static_cast<uint32_t>(to) + 1;
			store.Set(ann, passenger);
			return true;
		});
	};
	const auto place = [&](float x) {
		(void)withAnn([&](Store &store) {
			const Entity root = store.Get<scene::Character>(scene::CharacterOf(store, ann))->Root;
			store.Set(root, scene::Transform{CFrame(Vector3{x, 5.0f, 10.0f})});
			return true;
		});
	};
	game.Tick(10);

	constexpr int LIVES = 20;
	bool east = false;
	for (int life = 1; life <= LIVES; life++) {
		INFO("life " << life);
		// Three of four die some ticks after they were put past the border.
		if (life % 4 != 0) {
			ready(east ? 0 : last);
			place(east ? -25.0f : 25.0f);
			game.Tick(life % 9);
		}
		Entity body;
		(void)withAnn([&](Store &store) {
			body = scene::CharacterOf(store, ann);
			east = life % 2 == 1;
			Set(store, ann, "Team", store.FindFirstChild(Service(store, "Teams"), east ? "east" : "west"));
			REQUIRE(scene::TakeDamage(store, store.Get<scene::Character>(body)->Humanoid, 1000.0f));
			return true;
		});
		const size_t to = east ? last : 0;
		bool stands = false;
		for (int tick = 0; tick < 60 && !stands; tick++) {
			game.Tick();
			if (game.Of("ann") == shards) continue;
			ready(to);
			stands = game.Of("ann") == to && game.Town.In(to, [&](Store &store) {
				const Entity now = scene::CharacterOf(store, ann);
				return now != NULL_ENTITY && now != body && !store.Has<scene::ShardBirth>(ann);
			});
		}
		REQUIRE(stands);
		game.Tick(5);
		(void)game.Town.In(0, [&](Store &store) {
			const Entity board = store.FindFirstChild(Service(store, "ReplicatedStorage"), "Board");
			CHECK(Number(store, board, "died") == life);
			CHECK(Number(store, board, "removed") == life);
			CHECK(Number(store, board, "fault") == -1.0);
			// The home shard has every body, and nothing of those before.
			const Entity now = scene::CharacterOf(store, ann);
			CHECK((now != NULL_ENTITY && now != body));
			CHECK((!store.Alive(body) || !store.ClassOf(body).IsValid()));
			return true;
		});
	}

	for (size_t shard = 0; shard < shards; shard++)
		(void)game.Town.In(shard, [&](Store &store) {
			for (const char *side : {"west pad", "east pad"}) {
				const Entity pad = store.FindFirstChild(scene::WorkspaceOf(store), side);
				if (pad == NULL_ENTITY || scene::IsGhost(store, pad)) continue;
				INFO(side);
				// Of all it saw come, only the last may live, and that one is in the west.
				const bool sees = shards == 1 || shard == 0;
				CHECK(Number(store, pad, "deaths") == Number(store, pad, "births") - (sees ? 1.0 : 0.0));
			}
			return true;
		});

	// Far from the border she is told of now and then, to the home shard alone.
	(void)withAnn([&](Store &store) {
		east = true;
		Set(store, ann, "Team", store.FindFirstChild(Service(store, "Teams"), "east"));
		(void)scene::RemoveCharacter(store, ann);
		return true;
	});
	for (int tick = 0; tick < 30; tick++) {
		game.Tick();
		if (game.Of("ann") < shards) ready(last);
	}
	REQUIRE(game.Of("ann") == last);
	CHECK(run("assert(game.Players.ann.Character.HumanoidRootPart.Position.X > 90)") == "");
	place(80.0f);
	game.Tick(20);
	CHECK(run("assert(math.abs(game.Players.ann.Character.HumanoidRootPart.Position.X - 80) < 5)") == "");
	(void)withAnn([&](Store &store) {
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, ann));
		(void)scene::TakeDamage(store, rig->Humanoid, 30.0f);
		return true;
	});
	game.Tick(130);
	CHECK(
		run("assert(game.Players.ann.Character.Humanoid.Health < "
			"game.Players.ann.Character.Humanoid.MaxHealth)") == ""
	);
	const std::string refused = run("game.Players.ann.Character.Humanoid.Health = 5");
	if (shards == 1)
		CHECK(refused == "");
	else
		CHECK(refused.find("'Town~1'") != std::string::npos);
}
