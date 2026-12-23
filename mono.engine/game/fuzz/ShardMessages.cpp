// Every message one shard of a split world takes from another, or from the driver between
// them. The first byte of an input says which one it is, and the rest is the message.
//
// Whatever it holds, the shard it is for keeps what is its own, an offer the driver takes can
// always be carried out, and both shards tick on.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/ShardFollow.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/world/CellMover.hpp>
#include <engine/world/CellTable.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/TickExchange.hpp>
#include <engine/world/TickExchangeHost.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using ecs::Store;
	using world::TickExchangeReply;
	using world::TickExchangeRequest;

	enum class Kind : uint8_t { Request, Reply, Offers, Transfers, Cell, CellMoves, Control, Count };
	constexpr std::array<std::string_view, 3> CHANNELS{"game.piles", "scene.ghosts", "script.remotes"};
	constexpr std::array<std::string_view, 2> NAMES{"Town", "Town~1"};
	constexpr world::CellUnit GIVEN{-1, 0, 0};

	void Require(bool condition) {
		if (!condition) std::abort();
	}

	template <class T> void Set(Store &store, Entity row, std::string_view property, const T &value) {
		Require(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	// What a shard has that no message may take from it.
	std::vector<uint64_t> OwnOf(Store &store) {
		std::vector<uint64_t> own;
		store.Each<const scene::Transform>([&](Entity row, const scene::Transform &) {
			if (!scene::IsGhost(store, row)) own.push_back(row.Id);
		});
		std::ranges::sort(own);
		return own;
	}

	// Ticks until everything the shards have to tell each other has been told.
	constexpr int TOLD = 7;

	// Two shards that have seen each other, stopped after the questions of a tick.
	struct Town {
		std::array<std::unique_ptr<Store>, 2> Shards;
		ecs::Scheduler Clock;
		world::ShardTransferLog Log;
		// What each asked in the tick that is not over.
		std::array<std::vector<TickExchangeRequest>, 2> Asked;

		// @param ticks After how many. The first ones carry the copies and the tables.
		explicit Town(int ticks = TOLD) {
			const auto table = *world::CellTable::Create(Name("Town"), *world::ParseCellSplit("x:0"));
			for (uint32_t shard = 0; shard < 2; shard++) {
				Shards[shard] = std::make_unique<Store>(NAMES[shard]);
				Store &store = *Shards[shard];
				(void)scene::InstallServices(store);
				const Entity service = scene::WorldStreamingServiceOf(store);
				Set(store, service, "CellSize", Vector3{20.0f, 20.0f, 20.0f});
				Set(store, service, "StreamingRange", 40.0f);
				Set(store, service, "LeaveRange", 40.0f);
				Set(store, service, "Enabled", true);
				physics::PreparePhysicsWorld(store);
				Block(store, "west", -5.0f);
				Block(store, "far west", -15.0f);
				Block(store, "east", 5.0f);
				Block(store, "leaves", 15.0f);
				(void)scene::AssignCells(store);
				if (shard == 0) Log.SetLoaded(game::LoadedInCells(store, table));
				std::string error;
				Require(game::OpenWorldShard(store, table, shard, shard + 1, error).has_value());
				Log.GrantBlock(shard + 1, shard);
			}
			Store &home = *Shards[0];
			Require(scene::RegisterCollisionGroup(home, "Doors") == scene::CollisionGroupStatus::Ok);
			(void)scene::AddTag(home, Find(0, "west"), Name("Red"));
			script::ReachTextChat(home).Fanout = true;
			const Entity ann = scene::AddPlayer(home, "ann"), bob = scene::AddPlayer(*Shards[1], "bob");
			(void)scene::LoadCharacter(home, ann, core::CFrame(Vector3{-8.0f, 5.0f, 5.0f}));
			for (int tick = 0; tick < std::min(ticks, TOLD - 1); tick++)
				Tick();
			if (ticks < TOLD) {
				Ask();
				return;
			}
			(void)script::SubmitTextChat(*Shards[1], bob, "General", "hello");
			(void)script::PostSystemMessage(home, "System", "welcome");
			// Leaves the shard at the next look at the border.
			Shards[1]->Set(Find(1, "leaves"), scene::Transform{core::CFrame(Vector3{-3.0f, 5.0f, 5.0f})});
			Tick();
			Ask();
		}

		static void Block(Store &store, std::string_view name, float x) {
			const Entity part = store.CreateInstance(ecs::Classes::Find(Name("Part")), name);
			Require(store.SetParent(part, scene::WorkspaceOf(store)));
			Set(store, part, "Position", Vector3{x, 5.0f, 5.0f});
			Set(store, part, "Anchored", name != "leaves");
		}
		Entity Find(size_t shard, std::string_view name) const {
			return Shards[shard]->FindFirstChild(scene::WorkspaceOf(*Shards[shard]), name);
		}

		void Ask() {
			for (size_t shard = 0; shard < 2; shard++) {
				Clock.Tick(*Shards[shard], 1.0f / 60.0f);
				scene::StepCellSimulation(*Shards[shard], {});
				Require(world::CollectTickExchanges(*Shards[shard], NAMES[shard], Asked[shard]));
			}
		}
		TickExchangeReply Serve(const TickExchangeRequest &request) {
			return world::ServeTickExchange(
				*Shards[request.Stamp.DestinationWorld == NAMES[0] ? 0 : 1], request
			);
		}
		// Gives every question its answer.
		void Answer() {
			for (size_t shard = 0; shard < 2; shard++) {
				std::vector<TickExchangeReply> replies;
				for (const TickExchangeRequest &request : Asked[shard])
					replies.push_back(Serve(request));
				Require(world::ApplyTickExchanges(*Shards[shard], replies));
			}
		}
		void Tick() {
			Ask();
			Answer();
		}
	};

	// The upper half of the second byte says when, and the lower half what is asked: one of the
	// questions of that tick, or one of a channel that may have none in it.
	constexpr uint8_t MADE = 8;
	int TicksOf(uint8_t which) {
		return std::min(which >> 4, TOLD);
	}
	TickExchangeRequest Question(Town &town, uint8_t which) {
		std::vector<TickExchangeRequest> all;
		for (const auto &asked : town.Asked)
			all.insert(all.end(), asked.begin(), asked.end());
		Require(!all.empty() && !town.Asked[0].empty() && !town.Asked[1].empty());
		if ((which & MADE) == 0) return all[which % MADE % all.size()];
		const size_t from = which % 2;
		TickExchangeRequest request;
		request.Stamp = town.Asked[from].front().Stamp;
		request.Stamp.DestinationWorld = NAMES[1 - from];
		request.Stamp.Channel = CHANNELS[which / 2 % CHANNELS.size()];
		return request;
	}

	// Lets a decided entry into the shard it is for, as the driver tells it.
	void Carry(Town &town, uint32_t from, uint32_t to, std::span<const std::byte> cell = {}) {
		const world::ShardTransferCallbacks transfers = scene::ShardTransfers();
		for (const uint32_t shard : {from, to}) {
			std::vector<world::ShardTransfer> entries;
			Require(town.Log.Collect(
				shard, NAMES[shard], transfers.Applied(*town.Shards[shard]), 64u << 20, entries, 1
			));
			for (world::ShardTransfer &entry : entries) {
				// The bytes of a cell went ahead of it.
				if (entry.Cell && entry.Arriving) entry.Payload.assign(cell.begin(), cell.end());
				Require(transfers.Take(*town.Shards[shard], entry));
			}
		}
	}

	std::vector<std::byte> CellOf(std::span<const std::byte> contents) {
		core::ByteWriter writer;
		writer.WriteUInt32(0x4C4C4543);
		writer.WriteUInt16(2);
		for (int axis = 0; axis < 3; axis++)
			writer.WriteDouble(0.0);
		writer.WriteUInt32(static_cast<uint32_t>(contents.size()));
		writer.WriteRaw(contents.data(), contents.size());
		return writer.TakeBytes();
	}

	void Register() {
		static const bool once = [] {
			game::RegisterGameClasses();
			physics::RegisterPhysicsComponents();
			return true;
		}();
		(void)once;
	}

	template <class T, class Read, class Write>
	void RoundTrip(std::span<const std::byte> bytes, const Read &read, const Write &write) {
		core::ByteReader reader(bytes);
		T value;
		if (!read(reader, value)) return;
		core::ByteWriter writer;
		Require(write(writer, value));
		core::ByteReader again(writer.Bytes());
		T second;
		Require(read(again, second));
		core::ByteWriter twice;
		Require(write(twice, second));
		Require(std::ranges::equal(writer.Bytes(), twice.Bytes()));
	}

	void WriteSeeds(const std::filesystem::path &directory) {
		std::filesystem::create_directories(directory);
		int number = 0;
		const auto seed = [&](Kind kind, uint8_t which, std::span<const std::byte> bytes) {
			std::ofstream file(directory / ("seed" + std::to_string(number++)), std::ios::binary);
			file.put(static_cast<char>(kind));
			file.put(static_cast<char>(which));
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
			file.close();
			Require(file.good());
		};
		for (int ticks = 0; ticks <= TOLD; ticks++) {
			Town early(ticks);
			auto which = static_cast<uint8_t>(ticks << 4);
			for (const auto &asked : early.Asked)
				for (const TickExchangeRequest &request : asked) {
					seed(Kind::Request, which, request.Payload);
					seed(Kind::Reply, which++, early.Serve(request).Payload);
				}
		}
		Town town;
		std::vector<world::ShardOffer> offers;
		for (int tick = 0; tick < 8 && offers.empty(); tick++) {
			town.Tick();
			scene::ShardTransfers().Offer(*town.Shards[1], 1u << 20, offers);
		}
		Require(offers.size() == 1);
		core::ByteWriter offered;
		Require(world::WriteShardOffers(offered, offers));
		seed(Kind::Offers, 1, offered.Bytes());
		core::ByteWriter told;
		const std::vector<world::ShardTransfer> transfers{
			{std::string(NAMES[0]), 1, true, offers.front().Handles, offers.front().Payload}
		};
		Require(world::WriteShardTransfers(told, transfers));
		seed(Kind::Transfers, 0, told.Bytes());
		const std::vector<std::byte> cell = CellOf(offers.front().Payload);
		Require(scene::ShardTransfers().CheckCell(cell));
		seed(Kind::Cell, 1, cell);
		seed(Kind::Cell, 1, CellOf({}));

		std::vector<world::CellMoveCommand> commands(1);
		commands[0].World = NAMES[0];
		commands[0].Move = 1;
		commands[0].Operation = world::CellMoveOperation::Stage;
		commands[0].Unit = GIVEN;
		commands[0].Bytes = cell.size();
		commands[0].Piece = cell;
		commands[0].To = 1;
		core::ByteWriter moves;
		Require(world::WriteCellMoves(moves, commands));
		seed(Kind::CellMoves, 0, moves.Bytes());
		world::TickExchangeResult result;
		result.Operation = world::TickExchangeOperation::End;
		result.Frame = result.Rounds = 1;
		result.Success = true;
		result.Offers = offers;
		core::ByteWriter control;
		Require(world::WriteTickExchangeControl(control, result));
		seed(Kind::Control, 1, control.Bytes());
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	Register();
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	WriteSeeds((*arguments)[2]);
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	if (size < 2 || input[0] >= static_cast<uint8_t>(Kind::Count)) return 0;
	const uint8_t which = input[1];
	const auto bytes = std::as_bytes(std::span(input, size)).subspan(2);
	const world::ShardTransferCallbacks transfers = scene::ShardTransfers();

	// Those that never reach a world.
	switch (static_cast<Kind>(input[0])) {
	case Kind::Transfers:
		RoundTrip<std::vector<world::ShardTransfer>>(
			bytes, world::ReadShardTransfers, [](auto &to, auto &from) {
				return world::WriteShardTransfers(to, from);
			}
		);
		return 0;
	case Kind::CellMoves:
		if (which % 2 == 0)
			RoundTrip<std::vector<world::CellMoveCommand>>(
				bytes,
				[](auto &from, auto &to) { return world::ReadCellMoves(from, to); },
				[](auto &to, auto &from) { return world::WriteCellMoves(to, from); }
			);
		else
			RoundTrip<std::vector<world::CellMoveAnswer>>(
				bytes,
				[](auto &from, auto &to) { return world::ReadCellMoves(from, to); },
				[](auto &to, auto &from) { return world::WriteCellMoves(to, from); }
			);
		return 0;
	case Kind::Control: {
		const auto read = [](auto &from, auto &to) { return world::ReadTickExchangeControl(from, to); };
		const auto write = [](auto &to, auto &from) { return world::WriteTickExchangeControl(to, from); };
		if (which % 2 == 0)
			RoundTrip<world::TickExchangeCommand>(bytes, read, write);
		else
			RoundTrip<world::TickExchangeResult>(bytes, read, write);
		return 0;
	}
	default:
		break;
	}

	const auto kind = static_cast<Kind>(input[0]);
	Town town(kind == Kind::Request || kind == Kind::Reply ? TicksOf(which) : TOLD);
	switch (kind) {
	case Kind::Request: {
		TickExchangeRequest request = Question(town, which);
		request.Payload.assign(bytes.begin(), bytes.end());
		Store &shard = *town.Shards[request.Stamp.DestinationWorld == NAMES[0] ? 0 : 1];
		const auto own = OwnOf(shard);
		(void)town.Serve(request);
		Require(OwnOf(shard) == own);
		break;
	}
	case Kind::Reply: {
		const TickExchangeRequest request = Question(town, which);
		TickExchangeReply reply = town.Serve(request);
		reply.Status = world::TickExchangeStatus::Complete;
		reply.Payload.assign(bytes.begin(), bytes.end());
		Store &shard = *town.Shards[request.Stamp.SourceWorld == NAMES[0] ? 0 : 1];
		const auto own = OwnOf(shard);
		Require(world::ApplyTickExchanges(shard, {&reply, 1}));
		Require(OwnOf(shard) == own);
		break;
	}
	case Kind::Offers: {
		const uint32_t from = which % 2;
		std::vector<world::ShardOffer> offers;
		core::ByteReader reader(bytes);
		if (!world::ReadShardOffers(reader, offers)) return 0;
		const auto own = OwnOf(*town.Shards[1 - from]);
		for (world::ShardOffer &offer : offers) {
			if (offer.To != 1 - from || !transfers.Check(offer) ||
				town.Log.Admit(from, std::move(offer)) != world::ShardVerdict::Accepted)
				continue;
			Carry(town, from, 1 - from);
		}
		Require(std::ranges::includes(OwnOf(*town.Shards[1 - from]), own));
		break;
	}
	case Kind::Cell: {
		const uint32_t from = which % 2;
		if (!transfers.CheckCell(bytes)) return 0;
		auto handles = transfers.ListCell(bytes);
		Require(handles.has_value());
		const auto own = OwnOf(*town.Shards[1 - from]);
		if (town.Log.AdmitCell(from, 1 - from, GIVEN, 1, 2, *handles, {bytes.begin(), bytes.end()}) !=
			world::ShardVerdict::Accepted)
			return 0;
		Carry(town, from, 1 - from, bytes);
		Require(std::ranges::includes(OwnOf(*town.Shards[1 - from]), own));
		break;
	}
	default:
		return 0;
	}
	town.Answer();
	town.Tick();
	return 0;
}
