// A recorded walk down a street that streams.
//
// The town is written partitioned: its cells are in bundles, signed into the
// project's own store. One real server puts it back together, sends each client
// only what is near its character, and each client builds the trees from the
// same bundles itself. The server's script walks the first player along a fixed
// path and the second stays at the spawn.
//
// The second walk is through the `StreamedTown` demo itself: over its dungeon,
// down into it and out again.
//
// Skipped when the server binary is not beside the test binary.

#include "../fixtures/ReplicationRemote.hpp"

#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <set>

TEST_SUITE_ID("server.e2e.walk-streamed-town")
TEST_TIER("e2e")
TEST_DEPENDS("engine.game.cellstreamer")
TEST_DEPENDS("engine.replication.spatialinterest")

using namespace server_replication_test;
using engine::core::Vector3;
using engine::ecs::NULL_ENTITY;

namespace {
	namespace fs = std::filesystem;
	namespace assets = engine::assets;
	namespace game = engine::game;
	namespace scene = engine::scene;

	constexpr int CELLS = 24;
	constexpr float CELL = 32.0f;
	// What a range of 48 and a leave range of 64 can hold at once, over cells of
	// 32: those around somebody on the street, and those behind the doorway at
	// the start of it.
	constexpr size_t MOST_AT_ONCE = 7 + 5;
	// The house the doorway opens beside.
	constexpr int FAR_HOUSE = 16;

	// Walks the first player from one end of the street to the other and back,
	// and changes a door at the end it is not at.
	constexpr std::string_view WALK = R"(
local PATH = {{0, 16}, {1.5, 16}, {5.5, 400}, {7, 400}, {10, 752}, {12, 752}, {17, 16}}
local clock = 0
local first
local function at(seconds)
	for index = 2, #PATH do
		local from, to = PATH[index - 1], PATH[index]
		if seconds < to[1] then
			return from[2] + (to[2] - from[2]) * (seconds - from[1]) / (to[1] - from[1])
		end
	end
	return PATH[#PATH][2]
end
local function door(index)
	return workspace:FindFirstChild("House" .. index):FindFirstChild("Door")
end
local function houses()
	local count = 0
	for _, child in workspace:GetChildren() do
		if string.sub(child.Name, 1, 5) == "House" then count += 1 end
	end
	return count
end
workspace:SetAttribute("Before", houses())
door(20).Transparency = 0.5
game:GetService("RunService").Heartbeat:Connect(function(step)
	first = first or game:GetService("Players"):GetPlayers()[1]
	if not workspace:GetAttribute("Walk") and not (first and first.Character and #game:GetService("Players"):GetPlayers() == 2) then
		return
	end
	workspace:SetAttribute("Walk", true)
	clock += step
	local root = first.Character and first.Character:FindFirstChild("HumanoidRootPart")
	if root then root.CFrame = CFrame.new(at(clock), 4, 16) end
	if clock > 10 then door(0).Transparency = 0.25 end
	if clock > 18 and not workspace:GetAttribute("After") then
		workspace:SetAttribute("After", houses())
	end
end)
)";

	assets::SigningKey Key() {
		const std::vector<std::byte> seed(assets::SigningKey::SEED_BYTES, std::byte{0x2a});
		auto key = assets::SigningKey::FromSeed(seed);
		REQUIRE(key.has_value());
		return std::move(*key);
	}

	Entity Make(Store &store, std::string_view klass, std::string_view name, Entity parent) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(klass)), name);
		REQUIRE(made != NULL_ENTITY);
		REQUIRE(store.SetParent(made, parent));
		return made;
	}

	template <class T> void Set(Store &store, Entity instance, std::string_view property, const T &value) {
		INFO(property);
		REQUIRE(store.SetProperty(instance, Name(property), &value, sizeof(T)));
	}

	Entity Block(
		Store &store,
		std::string_view klass,
		std::string_view name,
		Entity parent,
		const Vector3 &at,
		const Vector3 &half
	) {
		const Entity part = Make(store, klass, name, parent);
		store.GetMutable<Transform>(part)->Frame.Position = at;
		store.GetMutable<Bounds>(part)->HalfExtent = half;
		Set(store, part, "Anchored", true);
		return part;
	}

	// A street of houses along X, each in a cell of its own, with a tree in the
	// cell beside it.
	void BuildTown(Store &store) {
		const Entity workspace = scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		Set(store, service, "Enabled", true);
		Set(store, service, "CellSize", Vector3{CELL, 256.0f, CELL});
		Set(store, service, "StreamingRange", 48.0f);
		Set(store, service, "LeaveRange", 64.0f);
		Set(store, service, "NearRange", 8.0f);
		Set(store, service, "GraceSeconds", 0.2f);

		const Entity global = Make(store, "Folder", "Global", workspace);
		Set(store, global, "StreamingMode", Name("AlwaysLoaded"));
		(void)Block(store, "Part", "Ground", global, {384.0f, -2.0f, 16.0f}, {450.0f, 2.0f, 100.0f});
		const Entity spawn =
			Block(store, "SpawnLocation", "Spawn", global, {16.0f, 0.5f, 16.0f}, {3.0f, 0.5f, 3.0f});
		(void)spawn;
		const auto mouth = [&](const char *name, float x) {
			const Entity made = Make(store, "Wormhole", name, global);
			store.GetMutable<Transform>(made)->Frame.Position = {x, 4.0f, 26.0f};
			store.GetMutable<scene::Wormhole>(made)->Size = {1.5f, 1.5f, 1.5f};
			return made;
		};
		const Entity door = mouth("Doorway", 16.0f);
		store.GetMutable<scene::Wormhole>(door)->Destination =
			mouth("Beyond", (static_cast<float>(FAR_HOUSE) + 0.5f) * CELL);
		const Entity trees = Make(store, "Folder", "Trees", workspace);
		for (int index = 0; index < CELLS; index++) {
			const float x = (static_cast<float>(index) + 0.5f) * CELL;
			const Entity house = Make(store, "Model", "House" + std::to_string(index), workspace);
			(void)Block(store, "Part", "Wall", house, {x, 4.0f, 4.0f}, {10.0f, 4.0f, 0.5f});
			const Entity door = Block(store, "Part", "Door", house, {x, 4.0f, 5.0f}, {2.0f, 3.0f, 0.2f});
			if (index == 12) {
				const Entity pointer = Make(store, "ObjectValue", "Pointer", global);
				REQUIRE(store.RestoreReference(pointer, Name("Value"), door));
			}
			const Entity tree = Block(
				store,
				"MeshPart",
				"Tree" + std::to_string(index),
				trees,
				{x, 4.0f, CELL * 1.5f},
				{2.0f, 4.0f, 2.0f}
			);
			Set(store, tree, "MeshId", Name("tree.amesh"));
			for (const char *off : {"CanCollide", "CanQuery", "CanTouch"})
				Set(store, tree, off, false);
		}
		scene::DeclareCells(store);
		scene::StreamingIndex index;
		scene::BuildStreamingIndex(store, index);
		REQUIRE(index.Rows.size() == CELLS * 2);
		for (const Entity row : index.Rows)
			if (store.Get<scene::StreamingCellDeclaration>(row)->Coordinate.Z == 1)
				Set(store, row, "Policy", Name("PresentationOnly"));

		const Entity script = Make(
			store,
			"Script",
			"Walk",
			scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ServerScriptService")))
		);
		const Name path("scripts/walk.luau");
		Set(store, script, "Source", path);
		engine::script::SourceCache sources;
		sources.Set(path, std::string(WALK));
		store.SetResource(sources);
	}

	// The town on disk: a partitioned project and the signed store beside it.
	struct Town {
		fs::path Root = fs::temp_directory_path() / "server_e2e_streamed_town";
		std::string Publisher;

		Town() {
			std::error_code failed;
			fs::remove_all(Root, failed);
			fs::create_directories(Root);
			const assets::SigningKey key = Key();
			Publisher = key.Public().ToHex();

			game::RegisterGameClasses();
			engine::world::Universe universe;
			const auto id = universe.Create({.Name = Name("Town")});
			universe.Enter(id, [](Store &store) { BuildTown(store); });
			game::UniverseFileOptions options;
			options.PublisherKey = Publisher;
			options.BakedCells = Root / "baked";
			std::string error;
			const bool saved =
				game::SaveUniverse(universe, Name("Town"), {}, Root / "town.auniverse", options, error);
			INFO(error);
			REQUIRE(saved);

			auto store = assets::ChunkStore::Open(Root / "assets", true);
			REQUIRE(store.has_value());
			assets::Manifest manifest;
			std::vector<fs::path> files;
			for (const auto &entry : fs::recursive_directory_iterator(options.BakedCells))
				if (entry.is_regular_file()) files.push_back(entry.path());
			std::sort(files.begin(), files.end());
			REQUIRE(files.size() == CELLS * 2);
			for (const fs::path &file : files) {
				std::ifstream in(file, std::ios::binary);
				const std::string text((std::istreambuf_iterator<char>(in)), {});
				const std::span bytes = std::as_bytes(std::span(text));
				const assets::ContentHash chunk = assets::Hasher::Of(bytes);
				REQUIRE(store->Write(chunk, bytes));
				const std::array roots{manifest.AddAsset(
					fs::relative(file, options.BakedCells).generic_string(),
					assets::AssetKind::Data,
					{{.Hash = chunk, .Bytes = static_cast<uint32_t>(bytes.size())}}
				)};
				REQUIRE(manifest.AddBundle(roots).has_value());
			}
			REQUIRE(store->WriteManifest(manifest, key.SignManifestRoot(manifest.Root())));
		}
		~Town() {
			std::error_code failed;
			fs::remove_all(Root, failed);
		}
	};

	// One client and the cells it shows.
	struct Walker {
		Remote Link;
		std::unique_ptr<engine::delivery::AssetClient> Content;
		game::CellStreamer Cells;
		std::vector<engine::world::InterestSource> Sources;
		std::set<std::string> Seen;
		size_t MostHouses = 0;
		size_t MostTrees = 0;
		// Trees that came from the server, which is none.
		size_t SentTrees = 0;

		// One with no content of its own, which is sent everything.
		Walker() = default;

		explicit Walker(const Town &town) {
			engine::delivery::DeliverySettings settings;
			settings.Sources.push_back(
				{.Name = "project",
				 .Kind = engine::delivery::SourceKind::Directory,
				 .Location = (town.Root / "assets").string()}
			);
			settings.Publisher = *assets::PublicKey::FromHex(town.Publisher);
			Content = engine::delivery::MakeAssetClient(settings);
			REQUIRE(Content != nullptr);
		}

		// What the client program does each frame: take what arrived, drop what
		// the server says to forget, stream, and ask again.
		void Tick() {
			Link.Tick();
			Store &store = Link.World;
			for (const Entity gone : Link.Link->Forgotten())
				if (store.Alive(gone)) store.Destroy(gone);
			Link.Link->ClearForgotten();
			if (!Link.Link->Joined()) return;
			if (Content != nullptr) (void)Content->Pump();
			store.AdvanceTick(1.0f / 60.0f);
			const scene::StreamingSettings settings = scene::StreamingSettingsOf(store);
			Sources.clear();
			scene::AppendViewerInterest(store, settings, false, Sources);
			if (Content == nullptr) {
				Cells.Tick(store, nullptr, Sources);
			} else {
				const game::CellSource source = game::CellSourceOf(*Content);
				Cells.Tick(store, &source, Sources);
			}
			Look();
		}

		void Look() {
			size_t houses = 0;
			size_t trees = 0;
			Store &store = Link.World;
			const Entity workspace = scene::ServiceOf(store, engine::ecs::Classes::Find(Name("Workspace")));
			if (workspace == NULL_ENTITY) return;
			store.EachChild(workspace, [&](Entity child) {
				const std::string name(store.InstanceNameOf(child).Text());
				if (name.starts_with("House")) {
					houses++;
					Seen.insert(name);
				}
				if (name != "Trees") return;
				store.EachChild(child, [&](Entity tree) {
					trees++;
					SentTrees += !store.Has<engine::ecs::ClientLocal>(tree);
					Seen.insert(std::string(store.InstanceNameOf(tree).Text()));
				});
			});
			MostHouses = std::max(MostHouses, houses);
			MostTrees = std::max(MostTrees, trees);
		}

		Entity Find(std::initializer_list<std::string_view> path) {
			Entity at = scene::ServiceOf(Link.World, engine::ecs::Classes::Find(Name("Workspace")));
			for (const std::string_view name : path) {
				Entity next = NULL_ENTITY;
				if (at == NULL_ENTITY) return at;
				Link.World.EachChild(at, [&](Entity child) {
					if (Link.World.InstanceNameOf(child).Text() == name) next = child;
				});
				at = next;
			}
			return at;
		}

		float TransparencyOf(const std::string &house) {
			const Entity door = Find({house, "Door"});
			const Visual *look = door == NULL_ENTITY ? nullptr : Link.World.Get<Visual>(door);
			return look == nullptr ? -1.0f : look->Transparency;
		}

		double Number(const char *attribute) {
			engine::ecs::AttributeValue value;
			const Entity workspace =
				scene::ServiceOf(Link.World, engine::ecs::Classes::Find(Name("Workspace")));
			return workspace != NULL_ENTITY &&
						   engine::ecs::GetAttribute(Link.World, workspace, Name(attribute), value)
					   ? value.Double
					   : -1.0;
		}
	};
}

namespace {
	// Takes the first player along the demo's street over the dungeon, round to its
	// ramp, down into it and back out. Each goal is a place, a speed and what to
	// write down there, and the legs nothing is watched on are run. Each step is
	// from where they are, so whoever is held stays held.
	constexpr std::string_view DESCENT = R"(
local streaming = game:GetService("WorldStreamingService")
streaming.GraceSeconds = 0.5
local PATH = {
	{6, 3, 112, 14}, {6, 3, 148, 14, "Above"}, {6, 3, 222, 40}, {0, 3, 222, 40}, {0, -11, 190, 14},
	{0, -11, 160, 14, "Inside"}, {0, -11, 190, 14}, {0, 3, 222, 40}, {6, 3, 222, 40}, {6, 3, 112, 40},
	{6, 3, 148, 14, "After"},
}
local heard = ""
local function note(text) heard ..= text .. ";" workspace:SetAttribute("Heard", heard) end
local function here() return workspace:FindFirstChild("Dungeon floor") ~= nil end
streaming.PlayerEnteredRegion:Connect(function(_, region) note("in " .. region.Name) end)
streaming.PlayerLeftRegion:Connect(function(_, region) note("out " .. region.Name) end)
local index = 1
game:GetService("RunService").Heartbeat:Connect(function(step)
	local first = game:GetService("Players"):GetPlayers()[1]
	local root = first and first.Character and first.Character:FindFirstChild("HumanoidRootPart")
	local goal = PATH[index]
	if not root or not goal then return end
	local region = streaming:GetRegionAt(root.Position)
	if region and region.Name == "Dungeon" and not here() then workspace:SetAttribute("Fell", true) end
	local way = Vector3.new(goal[1], goal[2], goal[3]) - root.Position
	if way.Magnitude > 0.5 then
		root.CFrame = CFrame.new(root.Position + way.Unit * math.min(way.Magnitude, step * goal[4]))
		root:SetLinearVelocity(Vector3.zero)
		return
	end
	if goal[5] then workspace:SetAttribute(goal[5], if here() then 1 else 0) end
	index += 1
end)
)";

	// The demo as a project: its own script, and the one above.
	void BuildDemo(Store &store) {
		const Entity workspace = scene::InstallServices(store);
		engine::ecs::AttributeValue blocks;
		blocks.Type = engine::ecs::PropertyType::Double;
		blocks.Double = 4.0;
		REQUIRE(engine::ecs::SetAttribute(store, workspace, Name("TownBlocks"), blocks));
		std::ifstream in(engine::examples::ExamplePath("StreamedTown.luau"), std::ios::binary);
		const std::string town((std::istreambuf_iterator<char>(in)), {});
		REQUIRE_FALSE(town.empty());
		engine::script::SourceCache sources;
		const auto add = [&](const char *name, const char *path, std::string text) {
			const Entity script = Make(
				store,
				"Script",
				name,
				scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ServerScriptService")))
			);
			Set(store, script, "Source", Name(path));
			sources.Set(Name(path), std::move(text));
		};
		add("Town", "scripts/town.luau", town);
		add("Walk", "scripts/walk.luau", std::string(DESCENT));
		store.SetResource(sources);
	}

	// The walk through the demo and what was seen on it. It is ticked beside the
	// street's walk, and what it saw is checked after both.
	struct DungeonWalk {
		fs::path Root = fs::temp_directory_path() / "server_e2e_streamed_dungeon";
		Walker Person;
		std::chrono::steady_clock::time_point Deadline;
		double Above = -1.0;
		double Inside = -1.0;
		double After = -1.0;
		bool SentAbove = false;
		bool Early = false;
		bool Body = false;
		// The pieces in the replica when each place was reached.
		bool SentBeforeDescent = false;
		bool Doorway = false;
		bool Barrel = false;
		bool Chest = false;

		DungeonWalk() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
			fs::create_directories(Root);
			game::RegisterGameClasses();
			engine::world::Universe universe;
			universe.Enter(universe.Create({.Name = Name("Town")}), [](Store &store) { BuildDemo(store); });
			std::string error;
			const bool saved =
				game::SaveUniverse(universe, Name("Town"), {}, Root / "town.auniverse", {}, error);
			INFO(error);
			REQUIRE(saved);
			REQUIRE(Person.Link.Start(0, (Root / "town.auniverse").string(), {"--seconds", "90"}));
			Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(80);
		}
		~DungeonWalk() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}

		bool Done() const {
			return After >= 0.0 || std::chrono::steady_clock::now() >= Deadline;
		}

		void Tick() {
			if (Done()) return;
			Person.Tick();
			Store &store = Person.Link.World;
			const auto *rig = store.Get<Character>(scene::CharacterOf(store, Person.Link.Mine));
			const auto *placed = rig == nullptr ? nullptr : store.Get<Transform>(rig->Root);
			if (placed != nullptr) {
				const bool floor = Person.Find({"Dungeon floor"}) != NULL_ENTITY;
				const Vector3 &at = placed->Frame.Position;
				const bool inside = at.Y < -8.0f && at.Z < 187.0f;
				Body = Body || inside;
				Early = Early || (inside && !floor);
				SentAbove = SentAbove || (floor && at.Y > 2.0f && at.Z < 150.0f);
			}
			if (Above < 0.0 && (Above = Person.Number("Above")) >= 0.0) {
				Doorway = Person.Find({"Dungeon"}) != NULL_ENTITY;
				SentBeforeDescent = SentAbove;
			}
			if (Inside < 0.0 && (Inside = Person.Number("Inside")) >= 0.0) {
				Barrel = Person.Find({"Barrel"}) != NULL_ENTITY;
				Chest = Person.Find({"Chest"}) != NULL_ENTITY;
			}
			After = Person.Number("After");
		}
	};
}

TEST_CASE(
	"walks through two streamed towns show what is near, and a dungeon only when gone down into",
	"[server][streaming][region]"
) {
	if (!ServerAvailable()) {
		SKIP("the server program is not built into this preset");
	}
	// Both walks are paced by their servers' clocks, so they are taken at once.
	DungeonWalk dungeon;
	const Town town;
	Walker walker(town);
	REQUIRE(walker.Link.Start(
		0,
		(town.Root / "town.auniverse").string(),
		{"--seconds", "60", "--content-grant-key", std::string(64, '1')}
	));
	// Nothing answered the first link while this server started, and a busy machine
	// takes longer over that than a connector waits.
	REQUIRE(dungeon.Person.Link.Connect(dungeon.Person.Link.Port));
	const auto until = [&](Walker *other, auto &&done, int seconds) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
		while (!done() && std::chrono::steady_clock::now() < deadline) {
			walker.Tick();
			if (other != nullptr) other->Tick();
			dungeon.Tick();
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		return done();
	};
	REQUIRE(until(nullptr, [&] { return walker.Find({"House0", "Door"}) != NULL_ENTITY; }, 10));

	// The join carried the start of the street and not the rest of it.
	CHECK(walker.Find({"House10"}) == NULL_ENTITY);
	CHECK(walker.Find({"Global", "Ground"}) != NULL_ENTITY);
	const Entity pointer = walker.Find({"Global", "Pointer"});
	REQUIRE(pointer != NULL_ENTITY);

	Walker waiter(town);
	REQUIRE(waiter.Link.Connect(walker.Link.Port));
	REQUIRE(until(&waiter, [&] { return walker.Find({"House12", "Door"}) != NULL_ENTITY; }, 30));
	// A reference kept outside every cell names the same door once it is here.
	const auto pointed = [&] {
		Entity value = NULL_ENTITY;
		(void)walker.Link.World.GetProperty(pointer, Name("Value"), &value, sizeof(value));
		return value;
	};
	CHECK(pointed() == walker.Find({"House12", "Door"}));
	REQUIRE(until(&waiter, [&] { return walker.TransparencyOf("House20") == 0.5f; }, 30));
	REQUIRE(until(&waiter, [&] { return walker.Find({"House23"}) != NULL_ENTITY; }, 30));
	CHECK(walker.Find({"House0"}) == NULL_ENTITY);
	CHECK(walker.Find({"House12"}) == NULL_ENTITY);

	// Back at the start, the door says what it was set to while out of range.
	REQUIRE(until(&waiter, [&] { return walker.TransparencyOf("House0") == 0.25f; }, 30));
	REQUIRE(until(&waiter, [&] { return walker.Number("After") >= 0.0; }, 30));
	CHECK(walker.Seen.size() == CELLS * 2);
	CHECK(walker.MostHouses <= MOST_AT_ONCE);
	CHECK(walker.MostTrees <= MOST_AT_ONCE);
	CHECK(walker.MostTrees > 0);
	CHECK(walker.SentTrees == 0);
	CHECK(walker.Cells.Counters().Failed == 0);

	// The one that stayed saw its own end of the street, and through the doorway
	// what is beside its far side.
	CHECK(waiter.Find({"House0"}) != NULL_ENTITY);
	CHECK(waiter.Find({"House" + std::to_string(FAR_HOUSE), "Door"}) != NULL_ENTITY);
	CHECK(waiter.Seen.contains("Tree" + std::to_string(FAR_HOUSE)));
	CHECK(waiter.MostHouses <= MOST_AT_ONCE);
	for (const char *far : {"House8", "House23", "Tree8", "Tree23"})
		CHECK_FALSE(waiter.Seen.contains(far));
	CHECK(waiter.SentTrees == 0);

	// And nothing left the server's world.
	CHECK(walker.Number("Before") == CELLS);
	CHECK(walker.Number("After") == CELLS);

	while (!dungeon.Done()) {
		dungeon.Tick();
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	// Over it and back: not in the server's world, and never sent.
	CHECK(dungeon.Above == 0.0);
	CHECK(dungeon.Doorway);
	CHECK_FALSE(dungeon.SentBeforeDescent);
	// Down: there before the first step on its floor, at both ends.
	CHECK(dungeon.Inside == 1.0);
	CHECK(dungeon.Body);
	CHECK_FALSE(dungeon.Early);
	CHECK(dungeon.Barrel);
	// What only a script opens stays shut.
	CHECK_FALSE(dungeon.Chest);
	CHECK(dungeon.After == 0.0);
	Walker &demo = dungeon.Person;
	CHECK(demo.Find({"Dungeon floor"}) == NULL_ENTITY);
	// The mill runs for somebody who was never near it.
	CHECK(demo.Find({"Mill", "Sail"}) != NULL_ENTITY);
	engine::ecs::AttributeValue value;
	const Entity workspace = scene::ServiceOf(demo.Link.World, engine::ecs::Classes::Find(Name("Workspace")));
	REQUIRE(engine::ecs::GetAttribute(demo.Link.World, workspace, Name("Heard"), value));
	CHECK(value.String == "in Dungeon;out Dungeon;");
	CHECK_FALSE(engine::ecs::GetAttribute(demo.Link.World, workspace, Name("Fell"), value));
}
