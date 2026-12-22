#pragma once

// Moving players between worlds, with no VM and no socket in it.
//
// A teleport has one shape wherever the destination is. The source posts an
// envelope naming the players, the router says whether the destination exists,
// and the destination rebuilds the players from its own class table. Nothing
// crosses but names and bytes.
//
// Where clients connect from outside the process the host adds
// `TeleportHandoffs`, and the envelope then also carries the token each client
// claims its new player with. The host tells the client which server to dial
// only after that server has answered.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/script/Codec.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::script {

	// Where one player's teleport has got to, as `Enum.TeleportState`. The order
	// is the wire ordinal.
	enum class TeleportState : uint8_t {
		// A client asked its server for a teleport and has no answer yet.
		RequestedFromServer,
		// The source server posted the teleport.
		Started,
		// The destination has not answered within a second.
		WaitingForServer,
		// The teleport did not happen. The player is still here.
		Failed,
		// The destination holds the player and the client is moving to it.
		InProgress,
	};

	// How a teleport ended, as `Enum.TeleportResult`. The order is the wire
	// ordinal.
	enum class TeleportOutcome : uint8_t {
		Success,
		Failure,
		GameNotFound,
		GameEnded,
		GameFull,
		Unauthorized,
		Flooded,
		IsTeleporting,
	};

	constexpr size_t TELEPORT_STATE_COUNT = 5;
	constexpr size_t TELEPORT_OUTCOME_COUNT = 8;

	// The script-visible enum member names.
	std::string_view TeleportStateName(TeleportState state);
	std::string_view TeleportOutcomeName(TeleportOutcome outcome);

	// Most players one call may move together, which is Roblox's limit.
	constexpr size_t MAXIMUM_TELEPORT_PARTY = 50;

	// Longest place, spawn and server instance name a teleport accepts.
	constexpr size_t MAXIMUM_TELEPORT_NAME_BYTES = 256;

	// The state of an `Instance.new("TeleportOptions")`. Read once by
	// `TeleportAsync`, so it never replicates and changing it afterwards does
	// nothing.
	struct TeleportOptions {
		// The `game.JobId` of the server to join. Empty takes the place's own.
		std::string ServerInstanceId;
		// The code from `ReserveServerAsync`. Empty takes a public server.
		std::string ReservedServerAccessCode;
		// Reserves a new private server for this group.
		bool ShouldReserveServer = false;
		// `SetTeleportData`'s value, encoded. Empty carries none.
		std::vector<std::byte> Data;
	};

	// Where a group is going.
	struct TeleportTarget {
		// Destination place name.
		std::string Place;
		// The `game.JobId` to join, or empty for the place's public server.
		std::string Instance;
		// A reserved server's access code, or empty.
		std::string AccessCode;
		// The `SpawnLocation` to arrive on, or empty for the ordinary rules.
		std::string Spawn;
		// Reserve a new private server and go there.
		bool Reserve = false;
		// The `TeleportOptions` this came from, or null. Handed back with a
		// failure so a script can retry the same call.
		ecs::Entity Options;
		// `Place` is another shard of this world. The engine sets it and no script.
		bool Shard = false;
	};

	// The server a group was sent to.
	struct TeleportServer {
		// The destination world's name, which is its `game.JobId`.
		std::string Instance;
		// The reserved server's id, or empty for a public one.
		std::string PrivateServer;
		// The code that admits more players to it, or empty for a public one.
		std::string AccessCode;
	};

	// Why a group did not leave.
	struct TeleportRefusal {
		TeleportOutcome Outcome = TeleportOutcome::Failure;
		std::string Message;
	};

	// One step of one player's teleport.
	struct TeleportNotice {
		// Position in the world's log. Set by `LogTeleportNotice`.
		uint64_t Sequence = 0;
		ecs::Entity Player;
		TeleportState State = TeleportState::Started;
		TeleportOutcome Outcome = TeleportOutcome::Success;
		std::string Place;
		// The requested `SpawnLocation`, or empty.
		std::string Spawn;
		// Why it failed, for a person to read.
		std::string Message;
		// The call's `TeleportOptions`, or null.
		ecs::Entity Options;
	};

	// Recent teleport steps. Each script runtime and the host read it past their
	// own cursor. Bounded: the oldest records drop first.
	struct TeleportNoticeLog {
		static constexpr size_t CAPACITY = 512;
		uint64_t NextSequence = 1;
		std::deque<TeleportNotice> Records;
	};

	// Appends a step to the world's log, creating the log on first use.
	void LogTeleportNotice(ecs::Store &store, TeleportNotice notice);
	// The log position the next notice takes, for a reader starting now.
	uint64_t NextTeleportNotice(const ecs::Store &store);
	// Notices about living players past `cursor`, which moves to the log's end.
	std::vector<TeleportNotice> TakeTeleportNotices(const ecs::Store &store, uint64_t &cursor);

	// A player whose teleport has been posted and not settled.
	struct TeleportFlight {
		ecs::Entity Player;
		std::string Place;
		std::string Spawn;
		// The router's ticket, or zero once the router has answered.
		uint64_t Ticket = 0;
		// The group the destination answers for, or zero when a host hands the
		// clients over and hears the answer itself.
		uint64_t Group = 0;
		// Whether the destination is a reserved server.
		bool Reserved = false;
		// Ticks spent waiting for the destination world's answer.
		uint32_t Waited = 0;
		// Admitted by the destination, and removed at the next settle. The tick
		// between lets scripts hear `InProgress` while the player still exists.
		bool Leaving = false;
		// The call's `TeleportOptions`, or null.
		ecs::Entity Options;
	};

	// Every unsettled teleport of one world.
	struct TeleportFlights {
		std::vector<TeleportFlight> Players;
		uint64_t NextGroup = 1;
		// Whether this world has asked to receive on `TELEPORT_ADMISSION_CHANNEL`.
		bool ChannelOpened = false;
	};

	// The bus channel a destination in the same process answers a group on.
	constexpr const char *TELEPORT_ADMISSION_CHANNEL = "teleport-admission";

	// The bus channel a destination answers a handed-off teleport on.
	constexpr const char *TELEPORT_HANDOFF_CHANNEL = "teleport-handoff";

	// A player leaving this world for a place on another server, waiting for
	// that server to say where the client should connect.
	struct TeleportDeparture {
		// The leaving player, still in this world until its client disconnects.
		ecs::Entity Player;
		// Destination place name.
		std::string Place;
		// Destination world name.
		std::string Instance;
		// Hex of the 32 random bytes the client will claim its new player with.
		std::string Token;
	};

	// A player who arrived from another server and has no client yet, or one
	// this world could not take.
	struct TeleportArrival {
		// The rebuilt player in this world. Null when `Refusal` is set.
		ecs::Entity Player;
		// The token a claiming client must present.
		std::string Token;
		// Hex public key of the client allowed to claim it. Empty allows any.
		std::string Client;
		// The world the player left, which the answer is addressed to.
		core::Name From;
		// Why no player was built, when one was not.
		std::string Refusal;
		// The refusal as an outcome a script can branch on.
		TeleportOutcome Outcome = TeleportOutcome::Success;
	};

	// A listening server's handoff state on its world.
	//
	// **Present only where clients connect from outside the process.** A world
	// without it teleports in process, which is what Studio and a single host
	// want. With it, only `Places` are reachable, every envelope carries a token
	// per player, and an arrival is recorded for the host to answer.
	struct TeleportHandoffs {
		// Places other server processes hold.
		std::vector<std::string> Places;
		// Places this host can start a reserved server of. Empty when it starts
		// none.
		std::vector<std::string> Reservable;
		// `Player` entity id to its client's hex public key, arrivals no client
		// has claimed yet included.
		std::unordered_map<uint64_t, std::string> Clients;
		// Client key to the arrival it has not claimed. A client that teleports
		// here again takes its own place, so it never holds two.
		std::unordered_map<std::string, ecs::Entity> Unclaimed;
		// Written by `TeleportPlayers`, drained by the host.
		std::vector<TeleportDeparture> Departures;
		// Written by `AdmitTeleports`, drained by the host.
		std::vector<TeleportArrival> Arrivals;
		// Payloads that arrived on `TELEPORT_HANDOFF_CHANNEL`, drained by the
		// host. Bytes, because what they say is the `game` layer's to decode.
		std::vector<std::vector<std::byte>> Answers;
		// Whether this world has asked to receive on the channel.
		bool ChannelOpened = false;
	};

	// The client-only half of a teleport: what the leaving client keeps.
	//
	// The host copies both members into the world the client arrives in, because
	// that world is a new store.
	struct TeleportBaggage {
		// The `ScreenGui` `SetTeleportGui` chose, in the world being left.
		ecs::Entity LeavingGui;
		// The gui the client arrived with, in the world arrived at.
		ecs::Entity ArrivedGui;
		// `SetTeleportSetting` values, kept for the life of the client.
		std::map<std::string, ScriptValue> Settings;
	};

	// How a player got here, kept in the `TELEPORT_DATA` child.
	struct TeleportJoin {
		// The place the player left, without a private server's id.
		std::string SourcePlace;
		// The world the player left.
		std::string SourceInstance;
		// `Player.UserId`s in this world of everyone who arrived together.
		std::vector<int64_t> Members;
		// The teleport data, or nil.
		ScriptValue Data;
	};

	// The `StringValue` child holding an arrived player's encoded
	// `TeleportJoin`. A child rather than a component, because a `StringValue`
	// already round-trips and replicates, so the client reads it too.
	constexpr const char *TELEPORT_DATA = "TeleportData";

	// The join record of a player a teleport brought, or nothing for one who
	// connected directly.
	std::optional<TeleportJoin> ReadTeleportJoin(const ecs::Store &store, ecs::Entity player);

	// Registers the `TeleportOptions` class. Called once, with the script classes.
	void RegisterTeleportClasses();

	// Registers every teleport component and enum, before the component table is
	// sealed.
	void RegisterTeleportComponents();

	// 32 bytes from the operating system's generator, as hex. Handoff tokens and
	// reserved server access codes are both one of these.
	std::string DrawTeleportSecret();

	// A reserved server's public id: 32 hex digits hashed from its access code,
	// so the id can be shown without handing out admission.
	std::string PrivateServerIdOf(std::string_view accessCode);

	// The world name of a place's reserved server.
	std::string PrivateInstanceName(std::string_view place, std::string_view privateServer);

	// A world name taken apart. `PrivateServer` is empty for a public server.
	struct InstanceNameParts {
		std::string_view Place;
		std::string_view PrivateServer;
	};
	InstanceNameParts SplitInstanceName(std::string_view instance);

	// The server instance a world's scripts are standing on: its own name, or on
	// a client the name of the server world it mirrors. `game.JobId`. Every shard
	// of a split world answers with the world's name.
	std::string_view ServerInstanceOf(const ecs::Store &store);

	// Sends a group to one server, all together or not at all.
	//
	// Every check runs before anything is posted, so a refusal has moved nobody.
	// On success each player has a `TeleportFlight` and a `Started` notice, and
	// is still in this world: it leaves when the router confirms the delivery,
	// or with its client when a host hands it over.
	//
	// @param store   The authoritative world the players are in.
	// @param target  Where they are going.
	// @param players The group, at most `MAXIMUM_TELEPORT_PARTY`.
	// @param data    Carried to every player's `TeleportJoin`, or null.
	// @param refusal Set when nothing was sent.
	// @return The server they were sent to.
	std::optional<TeleportServer> TeleportPlayers(
		ecs::Store &store,
		const TeleportTarget &target,
		std::span<const ecs::Entity> players,
		const ScriptValue *data,
		TeleportRefusal &refusal
	);

	// Sends a player whose spawn is another shard's to that shard, with the teleport
	// data they came with. See `scene::SpawnShardOf`.
	//
	// @param refusal Set when they could not be sent.
	// @return Whether they are on their way.
	bool SendToSpawnShard(ecs::Store &store, ecs::Entity player, TeleportRefusal &refusal);

	// Whether a player has an unsettled teleport.
	bool IsTeleporting(const ecs::Store &store, ecs::Entity player);

	// Logs a later step of a player's flight. Does nothing without one.
	void AdvanceTeleport(ecs::Store &store, ecs::Entity player, TeleportState state);

	// Ends a player's flight and logs the `Failed` notice. Does nothing for a
	// player with no flight, so a late answer cannot fail a teleport twice.
	bool
	FailTeleport(ecs::Store &store, ecs::Entity player, TeleportOutcome outcome, std::string_view message);

	// Applies what the router and the destination said to this world's flights.
	// A refusal from either fails the group. An admission from a destination in
	// this process reports the group `InProgress` and removes it a tick later.
	// Runs inside `RegisterTeleportAdmission`'s system.
	void SettleTeleports(ecs::Store &store);
}
