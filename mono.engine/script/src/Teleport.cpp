// Teleports: posting a group, admitting one, and settling what the router said.
//
// None of it needs a VM. `AdmitTeleports` and `SettleTeleports` run on every
// world through `RegisterTeleportAdmission`, because a world can be a teleport's
// destination without containing a line of script.
//
// @tier L9 · shared
// @since v0.18

#include <engine/assets/ContentHash.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/Teleport.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using world::BusKind;
		using world::Delivery;
		using world::Postbox;
		using world::Ticket;

		constexpr std::array<std::string_view, TELEPORT_STATE_COUNT> STATE_NAMES{
			"RequestedFromServer", "Started", "WaitingForServer", "Failed", "InProgress"
		};
		constexpr std::array<std::string_view, TELEPORT_OUTCOME_COUNT> OUTCOME_NAMES{
			"Success",
			"Failure",
			"GameNotFound",
			"GameEnded",
			"GameFull",
			"Unauthorized",
			"Flooded",
			"IsTeleporting"
		};

		constexpr size_t SECRET_DIGITS = 64;
		constexpr size_t PRIVATE_SERVER_DIGITS = 32;

		// The envelope's keys.
		constexpr const char *ENVELOPE_PLAYERS = "Players";
		constexpr const char *ENVELOPE_DATA = "Data";
		constexpr const char *ENVELOPE_SPAWN = "Spawn";
		constexpr const char *ENVELOPE_GROUP = "Group";
		// Where the players came from before another shard of this world sent them on.
		constexpr const char *ENVELOPE_SOURCE = "Source";

		// How long a group waits for a destination in this process, in simulated
		// seconds. It answers on its next tick, so only a suspended world is slow.
		constexpr float WAITING_NOTICE_SECONDS = 1.0f;
		constexpr float ADMISSION_SECONDS = 10.0f;

		bool IsHex(std::string_view text) {
			return std::ranges::all_of(text, [](char digit) {
				return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
			});
		}

		ScriptValue TextValue(std::string_view text) {
			ScriptValue value{ValueTag::String};
			value.Text = std::string(text);
			return value;
		}

		const ScriptValue *Entry(const ScriptValue &map, std::string_view key, ValueTag tag) {
			for (const auto &[name, value] : map.Entries)
				if (name == key && value.Tag == tag) return &value;
			return nullptr;
		}

		std::string_view TextEntry(const ScriptValue &map, std::string_view key) {
			const ScriptValue *value = Entry(map, key, ValueTag::String);
			return value == nullptr ? std::string_view{} : std::string_view(value->Text);
		}

		// Teleport state belongs to live connections and a live router, so a
		// restored world starts with none of it.
		void WriteTransient(core::ByteWriter &, const void *, size_t) {}

		template <typename Resource> void ReadTransient(core::ByteReader &, void *destination, size_t count) {
			auto *rows = static_cast<Resource *>(destination);
			for (size_t index = 0; index < count; index++)
				rows[index] = Resource{};
		}

		void WriteOptions(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const TeleportOptions *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteString(rows[index].ServerInstanceId);
				writer.WriteString(rows[index].ReservedServerAccessCode);
				writer.WriteBool(rows[index].ShouldReserveServer);
				writer.WriteString(
					{reinterpret_cast<const char *>(rows[index].Data.data()), rows[index].Data.size()}
				);
			}
		}

		void ReadOptions(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<TeleportOptions *>(destination);
			for (size_t index = 0; index < count; index++) {
				rows[index].ServerInstanceId = std::string(reader.ReadString());
				rows[index].ReservedServerAccessCode = std::string(reader.ReadString());
				rows[index].ShouldReserveServer = reader.ReadBool();
				const std::string_view data = reader.ReadString();
				const auto *bytes = reinterpret_cast<const std::byte *>(data.data());
				rows[index].Data.assign(bytes, bytes + data.size());
			}
		}

		// Leaves the join record under an arrived player.
		void WriteTeleportJoin(ecs::Store &store, ecs::Entity player, const TeleportJoin &join) {
			ScriptValue record{ValueTag::Map};
			record.Entries.emplace_back("Place", TextValue(join.SourcePlace));
			record.Entries.emplace_back("Instance", TextValue(join.SourceInstance));
			ScriptValue members{ValueTag::Array};
			for (const int64_t member : join.Members) {
				ScriptValue id{ValueTag::Number};
				id.Number = static_cast<double>(member);
				members.Items.push_back(std::move(id));
			}
			record.Entries.emplace_back("Members", std::move(members));
			if (join.Data.Tag != ValueTag::Nil) record.Entries.emplace_back("Data", join.Data);

			std::vector<std::byte> bytes;
			if (Encode(record, bytes) != CodecStatus::Ok) return;
			const ecs::Entity held =
				store.CreateInstance(ecs::Classes::Find(core::Name("StringValue")), TELEPORT_DATA);
			if (held == ecs::NULL_ENTITY) return;
			scene::TextContent text;
			text.Value.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
			store.Set(held, text);
			store.SetParent(held, player);
		}

		ScriptValue NumberValue(double number) {
			ScriptValue value{ValueTag::Number};
			value.Number = number;
			return value;
		}

		// Tells the world a group came from whether it was let in. False when the
		// answer could not be posted, and then nobody may be admitted: the source
		// keeps its players, and they must not be in both worlds.
		bool AnswerGroup(
			ecs::Store &store,
			core::Name source,
			double group,
			TeleportOutcome outcome,
			std::string_view refusal
		) {
			ScriptValue answer{ValueTag::Map};
			answer.Entries.emplace_back(ENVELOPE_GROUP, NumberValue(group));
			answer.Entries.emplace_back("Outcome", NumberValue(static_cast<double>(outcome)));
			answer.Entries.emplace_back("Refusal", TextValue(refusal));
			std::vector<std::byte> payload;
			return source.IsValid() && Encode(answer, payload) == CodecStatus::Ok &&
				   Postbox(store).SendTo(source.Text(), TELEPORT_ADMISSION_CHANNEL, payload).Value !=
					   Ticket::NONE;
		}

		// Removes the arrivals these clients never claimed, so a client that left
		// and came again does not fill the place with its own old bodies.
		void ReplaceUnclaimed(ecs::Store &store, const ScriptValue &group) {
			std::vector<ecs::Entity> stale;
			auto *handoffs = store.ResourceMutable<TeleportHandoffs>();
			for (const ScriptValue &member : group.Items) {
				const auto held = handoffs->Unclaimed.find(std::string(TextEntry(member, "Client")));
				if (held == handoffs->Unclaimed.end()) continue;
				if (store.Alive(held->second)) stale.push_back(held->second);
				handoffs->Unclaimed.erase(held);
			}
			for (const ecs::Entity player : stale) {
				(void)scene::RemoveCharacter(store, player);
				store.DestroyInstance(player);
			}
		}

		// Rebuilds an arriving group in this world, all of them or none.
		//
		// **The engine admits them, not a script.** Who is in a game is the
		// host's business, and a teleport that only worked in games whose author
		// had written an arrival handler would be a feature with a footnote.
		// `Players.PlayerAdded` fires from the parenting, so a game that wants to
		// react already can.
		size_t AdmitArrival(ecs::Store &store, const Delivery &delivery) {
			ScriptValue envelope;
			if (Decode(delivery.Payload, envelope) != CodecStatus::Ok || envelope.Tag != ValueTag::Map)
				return 0;
			const ScriptValue *group = Entry(envelope, ENVELOPE_PLAYERS, ValueTag::Array);
			if (group == nullptr || group->Items.empty() || group->Items.size() > MAXIMUM_TELEPORT_PARTY)
				return 0;

			// A token says a host on the other side waits for an answer. The first
			// arrival may come before this world's own host has installed the
			// resource it answers from.
			if (!TextEntry(group->Items.front(), "Token").empty()) {
				if (!store.HasResource<TeleportHandoffs>()) store.SetResource(TeleportHandoffs{});
				ReplaceUnclaimed(store, *group);
			}

			std::string refusal;
			TeleportOutcome outcome = TeleportOutcome::Success;
			const ecs::Entity service = scene::PlayersOf(store);
			const auto *settings = store.Get<scene::PlayersServiceComponent>(service);
			if (service == ecs::NULL_ENTITY) {
				refusal = "the destination has no Players service";
				outcome = TeleportOutcome::Failure;
			} else if (settings != nullptr && scene::PlayerCount(store) + group->Items.size() >
												  static_cast<size_t>(std::max(0, settings->MaxPlayers))) {
				refusal = group->Items.size() == 1 ? "the destination is full"
												   : "the destination has no room for the whole party";
				outcome = TeleportOutcome::GameFull;
			}

			if (const ScriptValue *answered = Entry(envelope, ENVELOPE_GROUP, ValueTag::Number);
				answered != nullptr && !AnswerGroup(store, delivery.From, answered->Number, outcome, refusal))
				return 0;

			// Read before anybody is added, because adding an instance may move the
			// service's row. `CharacterAutoLoads` off is a game that spawns people
			// itself, and an arrival is no different from a fresh join there.
			const bool spawns = settings == nullptr || settings->CharacterAutoLoads;

			std::vector<ecs::Entity> admitted;
			if (refusal.empty()) {
				for (const ScriptValue &member : group->Items) {
					const std::string_view name = TextEntry(member, "Name");
					admitted.push_back(scene::AddPlayer(store, name.empty() ? "Player" : name));
				}
			}

			// **Recorded only where a host will answer it**, which is where the
			// members carry tokens. A refusal is recorded too, so the source hears
			// it now rather than at its timeout.
			if (auto *handoffs = store.ResourceMutable<TeleportHandoffs>(); handoffs != nullptr) {
				for (size_t index = 0; index < group->Items.size(); index++) {
					TeleportArrival arrival;
					arrival.Player = admitted.empty() ? ecs::NULL_ENTITY : admitted[index];
					arrival.Token = std::string(TextEntry(group->Items[index], "Token"));
					arrival.Client = std::string(TextEntry(group->Items[index], "Client"));
					arrival.From = delivery.From;
					arrival.Refusal = refusal;
					arrival.Outcome = outcome;
					if (arrival.Player == ecs::NULL_ENTITY && refusal.empty()) {
						arrival.Refusal = "the destination could not build the player";
						arrival.Outcome = TeleportOutcome::Failure;
					}
					if (arrival.Token.size() != SECRET_DIGITS) continue;
					// Known at once, because a script may send the player on from
					// `PlayerAdded`, before the host has looked.
					if (arrival.Player != ecs::NULL_ENTITY && !arrival.Client.empty()) {
						handoffs->Clients[arrival.Player.Id] = arrival.Client;
						handoffs->Unclaimed[arrival.Client] = arrival.Player;
					}
					handoffs->Arrivals.push_back(std::move(arrival));
				}
			}
			std::erase(admitted, ecs::NULL_ENTITY);
			if (admitted.empty()) return 0;

			TeleportJoin join;
			join.SourceInstance = std::string(delivery.From.IsValid() ? delivery.From.Text() : "");
			// Another shard of this world only passed them on. A player who came to it
			// from nowhere has no join record here either.
			const bool passedOn = world::ShardedWorldOf(join.SourceInstance) == ServerInstanceOf(store);
			if (passedOn) join.SourceInstance = std::string(TextEntry(envelope, ENVELOPE_SOURCE));
			const bool connected = passedOn && join.SourceInstance.empty();
			join.SourcePlace = std::string(SplitInstanceName(join.SourceInstance).Place);
			for (const ecs::Entity player : admitted) {
				const auto *identity = store.Get<scene::PlayerIdentity>(player);
				join.Members.push_back(identity == nullptr ? 0 : identity->UserId);
			}
			for (const auto &[key, value] : envelope.Entries)
				if (key == ENVELOPE_DATA) join.Data = value;

			const std::optional<core::CFrame> pad =
				scene::FindSpawnNamed(store, TextEntry(envelope, ENVELOPE_SPAWN));
			for (const ecs::Entity player : admitted) {
				if (!connected) WriteTeleportJoin(store, player, join);
				if (!spawns) continue;
				if (pad.has_value())
					(void)scene::LoadCharacter(store, player, *pad);
				else
					(void)scene::LoadCharacter(store, player);
			}
			return admitted.size();
		}

		bool Refuse(TeleportRefusal &refusal, TeleportOutcome outcome, std::string message) {
			refusal.Outcome = outcome;
			refusal.Message = std::move(message);
			return false;
		}

		// Picks the world a target names. Everything a script may have got wrong
		// about a server is refused here.
		bool ResolveServer(
			const ecs::Store &store,
			const TeleportTarget &target,
			const TeleportHandoffs *handoffs,
			TeleportServer &server,
			TeleportRefusal &refusal
		) {
			const bool reserved = target.Reserve || !target.AccessCode.empty();
			// A reserved server's id is public, so its name must never do for the
			// code that admits players to it.
			if (!SplitInstanceName(target.Place).PrivateServer.empty())
				return Refuse(
					refusal, TeleportOutcome::Unauthorized, "a reserved server needs its access code"
				);
			if (reserved && !target.Instance.empty())
				return Refuse(
					refusal, TeleportOutcome::Failure, "name a server instance or a reserved server, not both"
				);
			if (target.Reserve && !target.AccessCode.empty())
				return Refuse(
					refusal,
					TeleportOutcome::Failure,
					"ShouldReserveServer and ReservedServerAccessCode cannot both be set"
				);

			if (reserved) {
				if (handoffs == nullptr || handoffs->Reservable.empty())
					return Refuse(
						refusal,
						TeleportOutcome::Unauthorized,
						"this host starts no reserved servers; run the server with --reserved-servers N"
					);
				server.AccessCode = target.Reserve ? DrawTeleportSecret() : target.AccessCode;
				if (server.AccessCode.size() != SECRET_DIGITS || !IsHex(server.AccessCode))
					return Refuse(refusal, TeleportOutcome::Unauthorized, "the access code is not valid");
				server.PrivateServer = PrivateServerIdOf(server.AccessCode);
				server.Instance = PrivateInstanceName(target.Place, server.PrivateServer);
			} else if (!target.Instance.empty()) {
				const InstanceNameParts wanted = SplitInstanceName(target.Instance);
				if (wanted.Place != target.Place)
					return Refuse(
						refusal,
						TeleportOutcome::GameNotFound,
						"server '" + target.Instance + "' is not running '" + target.Place + "'"
					);
				if (!wanted.PrivateServer.empty())
					return Refuse(
						refusal, TeleportOutcome::Unauthorized, "a reserved server needs its access code"
					);
				server.Instance = target.Instance;
			} else {
				server.Instance = target.Place;
			}

			if (server.Instance == store.Name() ||
				(!target.Shard && server.Instance == ServerInstanceOf(store)))
				return Refuse(refusal, TeleportOutcome::Failure, "the players are already here");

			// A host knows every place it can reach, so a wrong name is refused
			// before anybody is told they are leaving. In process the router is
			// the one that knows, and `SettleTeleports` hears from it.
			const std::vector<std::string> *reachable = handoffs == nullptr ? nullptr
														: reserved			? &handoffs->Reservable
																			: &handoffs->Places;
			if (reachable != nullptr && std::ranges::find(*reachable, target.Place) == reachable->end())
				return Refuse(
					refusal,
					TeleportOutcome::GameNotFound,
					"no server here holds a place called '" + target.Place + "'"
				);
			return true;
		}
	}

	std::string_view TeleportStateName(TeleportState state) {
		return STATE_NAMES[static_cast<size_t>(state)];
	}

	std::string_view TeleportOutcomeName(TeleportOutcome outcome) {
		return OUTCOME_NAMES[static_cast<size_t>(outcome)];
	}

	void RegisterTeleportComponents() {
		ecs::Components::Register<TeleportHandoffs>(
			"script.TeleportHandoffs", WriteTransient, ReadTransient<TeleportHandoffs>
		);
		ecs::Components::Register<TeleportOptions>("script.TeleportOptions", WriteOptions, ReadOptions);
		ecs::Components::Register<TeleportFlights>(
			"script.TeleportFlights", WriteTransient, ReadTransient<TeleportFlights>
		);
		ecs::Components::Register<TeleportNoticeLog>(
			"script.TeleportNoticeLog", WriteTransient, ReadTransient<TeleportNoticeLog>
		);
		ecs::Components::Register<TeleportBaggage>(
			"script.TeleportBaggage", WriteTransient, ReadTransient<TeleportBaggage>
		);
		ecs::EnumTable::Register("TeleportState", STATE_NAMES);
		ecs::EnumTable::Register("TeleportResult", OUTCOME_NAMES);
	}

	void LogTeleportNotice(ecs::Store &store, TeleportNotice notice) {
		if (!store.HasResource<TeleportNoticeLog>()) store.SetResource(TeleportNoticeLog{});
		auto &log = *store.ResourceMutable<TeleportNoticeLog>();
		notice.Sequence = log.NextSequence++;
		log.Records.push_back(std::move(notice));
		while (log.Records.size() > TeleportNoticeLog::CAPACITY)
			log.Records.pop_front();
	}

	uint64_t NextTeleportNotice(const ecs::Store &store) {
		const auto *log = store.Resource<TeleportNoticeLog>();
		return log == nullptr ? 1 : log->NextSequence;
	}

	std::vector<TeleportNotice> TakeTeleportNotices(const ecs::Store &store, uint64_t &cursor) {
		std::vector<TeleportNotice> out;
		const auto *log = store.Resource<TeleportNoticeLog>();
		if (log == nullptr || cursor == log->NextSequence) return out;
		for (const TeleportNotice &notice : log->Records)
			if (notice.Sequence >= cursor && store.Alive(notice.Player)) out.push_back(notice);
		cursor = log->NextSequence;
		return out;
	}

	std::optional<TeleportJoin> ReadTeleportJoin(const ecs::Store &store, ecs::Entity player) {
		const ecs::Entity held = store.FindFirstChild(player, TELEPORT_DATA);
		const auto *text = held == ecs::NULL_ENTITY ? nullptr : store.Get<scene::TextContent>(held);
		if (text == nullptr) return std::nullopt;
		ScriptValue record;
		const auto *bytes = reinterpret_cast<const std::byte *>(text->Value.data());
		if (Decode({bytes, text->Value.size()}, record) != CodecStatus::Ok || record.Tag != ValueTag::Map)
			return std::nullopt;

		TeleportJoin join;
		join.SourcePlace = std::string(TextEntry(record, "Place"));
		join.SourceInstance = std::string(TextEntry(record, "Instance"));
		if (const ScriptValue *members = Entry(record, "Members", ValueTag::Array))
			for (const ScriptValue &member : members->Items)
				join.Members.push_back(static_cast<int64_t>(member.Number));
		for (auto &[key, value] : record.Entries)
			if (key == "Data") join.Data = std::move(value);
		return join;
	}

	std::string DrawTeleportSecret() {
		std::random_device device;
		std::string secret;
		secret.reserve(SECRET_DIGITS);
		constexpr char DIGITS[] = "0123456789abcdef";
		while (secret.size() < SECRET_DIGITS) {
			const uint32_t value = device();
			for (int shift = 28; shift >= 0; shift -= 4)
				secret.push_back(DIGITS[(value >> shift) & 0xF]);
		}
		return secret;
	}

	std::string_view ServerInstanceOf(const ecs::Store &store) {
		const auto *replica = store.Resource<world::Replica>();
		const std::string_view name = replica != nullptr && replica->Active && replica->Of.IsValid()
										  ? replica->Of.Text()
										  : store.Name();
		// A script is told the world and not which shard of it runs the script. The
		// place is the split world's own, also on a client.
		const std::string_view whole = world::ShardedWorldOf(name);
		return whole != name && scene::StreamedPlaceOf(store) == whole ? whole : name;
	}

	std::string PrivateServerIdOf(std::string_view accessCode) {
		const auto *bytes = reinterpret_cast<const std::byte *>(accessCode.data());
		return assets::Hasher::Of({bytes, accessCode.size()}).ToHex().substr(0, PRIVATE_SERVER_DIGITS);
	}

	std::string PrivateInstanceName(std::string_view place, std::string_view privateServer) {
		return std::string(place) + "@" + std::string(privateServer);
	}

	InstanceNameParts SplitInstanceName(std::string_view instance) {
		const size_t at = instance.rfind('@');
		if (at == std::string_view::npos || at == 0) return {instance, {}};
		const std::string_view id = instance.substr(at + 1);
		if (id.size() != PRIVATE_SERVER_DIGITS || !IsHex(id)) return {instance, {}};
		return {instance.substr(0, at), id};
	}

	std::optional<TeleportServer> TeleportPlayers(
		ecs::Store &store,
		const TeleportTarget &target,
		std::span<const ecs::Entity> players,
		const ScriptValue *data,
		TeleportRefusal &refusal
	) {
		Postbox box(store);
		if (box.IsReplica() || store.AdoptOnly()) {
			Refuse(
				refusal,
				TeleportOutcome::Unauthorized,
				"this world is a replica and does not decide who is in it"
			);
			return std::nullopt;
		}
		if (target.Place.empty() || target.Place.size() > MAXIMUM_TELEPORT_NAME_BYTES ||
			target.Spawn.size() > MAXIMUM_TELEPORT_NAME_BYTES) {
			Refuse(
				refusal,
				TeleportOutcome::GameNotFound,
				"the place and spawn names must each contain at most 256 bytes"
			);
			return std::nullopt;
		}
		if (players.empty() || players.size() > MAXIMUM_TELEPORT_PARTY) {
			Refuse(refusal, TeleportOutcome::Failure, "a group is 1 to 50 players");
			return std::nullopt;
		}
		for (size_t index = 0; index < players.size(); index++) {
			const ecs::Entity player = players[index];
			if (!store.Alive(player) || !store.IsA(player, scene::PlayerClass())) {
				Refuse(refusal, TeleportOutcome::Failure, "every member must be a Player");
				return std::nullopt;
			}
			if (std::ranges::find(players.first(index), player) != players.first(index).end()) {
				Refuse(refusal, TeleportOutcome::Failure, "a player is in the group twice");
				return std::nullopt;
			}
			if (IsTeleporting(store, player)) {
				Refuse(
					refusal,
					TeleportOutcome::IsTeleporting,
					std::string(store.InstanceNameOf(player).Text()) + " is already being teleported"
				);
				return std::nullopt;
			}
		}

		const auto *handoffs = store.Resource<TeleportHandoffs>();
		TeleportServer server;
		if (!ResolveServer(store, target, handoffs, server, refusal)) return std::nullopt;

		std::vector<std::string> tokens(players.size());
		ScriptValue group{ValueTag::Array};
		for (size_t index = 0; index < players.size(); index++) {
			const core::Name name = store.InstanceNameOf(players[index]);
			ScriptValue member{ValueTag::Map};
			member.Entries.emplace_back("Name", TextValue(name.IsValid() ? name.Text() : "Player"));
			if (handoffs != nullptr) {
				tokens[index] = DrawTeleportSecret();
				member.Entries.emplace_back("Token", TextValue(tokens[index]));
				if (const auto client = handoffs->Clients.find(players[index].Id);
					client != handoffs->Clients.end())
					member.Entries.emplace_back("Client", TextValue(client->second));
			}
			group.Items.push_back(std::move(member));
		}
		ScriptValue envelope{ValueTag::Map};
		envelope.Entries.emplace_back(ENVELOPE_PLAYERS, std::move(group));
		if (data != nullptr && data->Tag != ValueTag::Nil)
			envelope.Entries.emplace_back(ENVELOPE_DATA, *data);
		if (target.Shard)
			if (const auto joined = ReadTeleportJoin(store, players.front()))
				envelope.Entries.emplace_back(ENVELOPE_SOURCE, TextValue(joined->SourceInstance));
		if (!target.Spawn.empty()) envelope.Entries.emplace_back(ENVELOPE_SPAWN, TextValue(target.Spawn));

		if (!store.HasResource<TeleportFlights>()) store.SetResource(TeleportFlights{});
		uint64_t groupId = 0;
		if (handoffs == nullptr) {
			auto &flights = *store.ResourceMutable<TeleportFlights>();
			groupId = flights.NextGroup++;
			envelope.Entries.emplace_back(ENVELOPE_GROUP, NumberValue(static_cast<double>(groupId)));
			// Opened at the barrier that routes the envelope, so before any answer.
			if (!flights.ChannelOpened)
				flights.ChannelOpened = box.OpenChannel(TELEPORT_ADMISSION_CHANNEL).Value != Ticket::NONE;
		}

		std::vector<std::byte> payload;
		if (const CodecStatus status = Encode(envelope, payload); status != CodecStatus::Ok) {
			Refuse(
				refusal,
				TeleportOutcome::Failure,
				std::string("the data cannot cross a world boundary: ") + Describe(status)
			);
			return std::nullopt;
		}
		const Ticket ticket = box.Teleport(server.Instance.c_str(), payload);
		if (ticket.Value == Ticket::NONE) {
			Refuse(
				refusal,
				TeleportOutcome::Flooded,
				"over this world's teleport budget for '" + target.Place + "'"
			);
			return std::nullopt;
		}

		for (size_t index = 0; index < players.size(); index++) {
			store.ResourceMutable<TeleportFlights>()->Players.push_back(
				{.Player = players[index],
				 .Place = target.Place,
				 .Spawn = target.Spawn,
				 .Ticket = ticket.Value,
				 .Group = groupId,
				 .Reserved = !server.PrivateServer.empty(),
				 .Waited = 0,
				 .Leaving = false,
				 .Options = target.Options}
			);
			if (auto *departing = store.ResourceMutable<TeleportHandoffs>(); departing != nullptr)
				departing->Departures.push_back(
					{players[index], target.Place, server.Instance, std::move(tokens[index])}
				);
			TeleportNotice started;
			started.Player = players[index];
			started.Place = target.Place;
			started.Spawn = target.Spawn;
			LogTeleportNotice(store, std::move(started));
		}
		return server;
	}

	bool SendToSpawnShard(ecs::Store &store, ecs::Entity player, TeleportRefusal &refusal) {
		const core::Name shard = scene::SpawnShardOf(store, player);
		if (!shard.IsValid()) return false;
		TeleportTarget target;
		target.Place = std::string(shard.Text());
		target.Shard = true;
		const std::optional<TeleportJoin> join = ReadTeleportJoin(store, player);
		return TeleportPlayers(store, target, {&player, 1}, join ? &join->Data : nullptr, refusal)
			.has_value();
	}

	bool IsTeleporting(const ecs::Store &store, ecs::Entity player) {
		const auto *flights = store.Resource<TeleportFlights>();
		return flights != nullptr &&
			   std::ranges::any_of(flights->Players, [player](const TeleportFlight &flight) {
				   return flight.Player == player;
			   });
	}

	void AdvanceTeleport(ecs::Store &store, ecs::Entity player, TeleportState state) {
		const auto *flights = store.Resource<TeleportFlights>();
		if (flights == nullptr) return;
		const auto found = std::ranges::find(flights->Players, player, &TeleportFlight::Player);
		if (found == flights->Players.end()) return;
		TeleportNotice step;
		step.Player = player;
		step.State = state;
		step.Place = found->Place;
		step.Spawn = found->Spawn;
		step.Options = found->Options;
		LogTeleportNotice(store, std::move(step));
	}

	bool
	FailTeleport(ecs::Store &store, ecs::Entity player, TeleportOutcome outcome, std::string_view message) {
		auto *flights = store.ResourceMutable<TeleportFlights>();
		if (flights == nullptr) return false;
		const auto found = std::ranges::find(flights->Players, player, &TeleportFlight::Player);
		if (found == flights->Players.end()) return false;
		TeleportNotice failed;
		failed.Player = player;
		failed.State = TeleportState::Failed;
		failed.Outcome = outcome;
		failed.Place = std::move(found->Place);
		failed.Spawn = std::move(found->Spawn);
		failed.Message = std::string(message);
		failed.Options = found->Options;
		flights->Players.erase(found);
		LogTeleportNotice(store, std::move(failed));
		return true;
	}

	void SettleTeleports(ecs::Store &store) {
		auto *flights = store.ResourceMutable<TeleportFlights>();
		if (flights == nullptr || flights->Players.empty()) return;
		std::erase_if(flights->Players, [&store](const TeleportFlight &flight) {
			return !store.Alive(flight.Player);
		});

		// Copied out, because settling destroys instances and may move both
		// resources.
		struct Failure {
			ecs::Entity Player;
			TeleportOutcome Outcome;
			std::string Message;
		};
		std::vector<Failure> refused;
		std::vector<std::pair<ecs::Entity, TeleportState>> advanced;
		std::vector<ecs::Entity> leaving;
		std::erase_if(flights->Players, [&leaving](const TeleportFlight &flight) {
			if (flight.Leaving) leaving.push_back(flight.Player);
			return flight.Leaving;
		});
		for (const ecs::Entity player : leaving) {
			(void)scene::RemoveCharacter(store, player);
			store.DestroyInstance(player);
		}
		flights = store.ResourceMutable<TeleportFlights>();
		const auto *inbox = store.Resource<world::Inbox>();
		if (inbox == nullptr) return;
		for (const Delivery &delivery : inbox->Arrived) {
			if (delivery.Bus == BusKind::Teleport && delivery.Reply.Expected()) {
				for (TeleportFlight &flight : flights->Players) {
					if (flight.Ticket != delivery.Reply.Value) continue;
					flight.Ticket = Ticket::NONE;
					if (delivery.Status == world::BusStatus::Ok) continue;
					if (delivery.Status != world::BusStatus::NoSuchWorld)
						refused.push_back(
							{flight.Player,
							 TeleportOutcome::Failure,
							 std::string("the teleport was not delivered: ") +
								 world::Describe(delivery.Status)}
						);
					else if (flight.Reserved)
						// The place was checked when the group left, so what is
						// missing is a server to run it.
						refused.push_back(
							{flight.Player, TeleportOutcome::GameFull, "every reserved server is in use"}
						);
					else
						refused.push_back({flight.Player, TeleportOutcome::GameNotFound, "no such place"});
				}
				continue;
			}
			if (delivery.Bus != BusKind::Channel || delivery.Reply.Expected() ||
				delivery.Key.Text() != TELEPORT_ADMISSION_CHANNEL)
				continue;
			ScriptValue answer;
			if (Decode(delivery.Payload, answer) != CodecStatus::Ok || answer.Tag != ValueTag::Map) continue;
			const ScriptValue *group = Entry(answer, ENVELOPE_GROUP, ValueTag::Number);
			const ScriptValue *outcome = Entry(answer, "Outcome", ValueTag::Number);
			if (group == nullptr || group->Number < 1 || outcome == nullptr || outcome->Number < 0 ||
				outcome->Number >= static_cast<double>(TELEPORT_OUTCOME_COUNT))
				continue;
			const auto result = static_cast<TeleportOutcome>(outcome->Number);
			for (TeleportFlight &flight : flights->Players) {
				if (static_cast<double>(flight.Group) != group->Number) continue;
				if (result == TeleportOutcome::Success) {
					flight.Leaving = true;
					advanced.emplace_back(flight.Player, TeleportState::InProgress);
				} else {
					refused.push_back({flight.Player, result, std::string(TextEntry(answer, "Refusal"))});
				}
			}
		}

		const float tick = std::max(store.Time().Delta, 1e-4f);
		const auto after = [tick](float seconds) { return static_cast<uint32_t>(seconds / tick); };
		for (TeleportFlight &flight : flights->Players) {
			if (flight.Group == 0 || flight.Leaving) continue;
			flight.Waited++;
			if (flight.Waited == after(WAITING_NOTICE_SECONDS))
				advanced.emplace_back(flight.Player, TeleportState::WaitingForServer);
			else if (flight.Waited >= after(ADMISSION_SECONDS))
				refused.push_back(
					{flight.Player, TeleportOutcome::Failure, "the destination did not answer"}
				);
		}

		for (const Failure &failure : refused)
			FailTeleport(store, failure.Player, failure.Outcome, failure.Message);
		// **A player leaves only once the destination has it**, so a misspelt
		// place or a full one costs a notice rather than a player.
		for (const auto &[player, state] : advanced)
			AdvanceTeleport(store, player, state);
	}

	size_t AdmitTeleports(ecs::Store &store) {
		size_t admitted = 0;

		// **Taken out of the inbox as it is admitted, and that is not tidiness.**
		// Reading without consuming means *whoever asks twice gets two people*,
		// and a host installing this system twice is not a hypothetical: the
		// studio's `Editor::BuildWorld` calls `client::InstallPresentation`,
		// which registers it, and then registered it again beside the physics
		// and gravity systems. Every arrival was therefore admitted twice - two
		// `Player` rows, two characters, one of them adopted by the play link
		// and the other an orphan nobody drives, standing in the world for ever
		// and one more of them per teleport.
		//
		// `RegisterTeleportAdmission` is idempotent, so two installers still
		// produce one admission pass.
		//
		// **Only teleports are taken.** A subscriber's message has to still be
		// there when a runtime pumps - the delivery pump reads the same list -
		// so everything else is left exactly where the driver put it.
		// **The inbox is re-read every time round and nothing is held across an
		// admission.** Admitting creates instances, and a store that moves its
		// resource storage under a reference taken before the call is a
		// use-after-free waiting for a scene large enough to trigger it.
		for (;;) {
			auto *inbox = store.ResourceMutable<world::Inbox>();
			if (inbox == nullptr) {
				break;
			}

			// **A reply is not an arrival, and the kind alone cannot tell them
			// apart.** `Postbox::Teleport` asks for one, so the *sender's* inbox
			// holds a `BusKind::Teleport` delivery carrying a ticket and no
			// payload. Taken as an arrival it decodes to nothing and builds
			// nobody - but it was still erased from the inbox, so a ticket
			// nothing could then await, and it was counted as an admission in any
			// world that has a `Players` service. `Ticket::Expected` is the field
			// that distinguishes them, exactly as it does in both delivery pumps.
			const auto next =
				std::find_if(inbox->Arrived.begin(), inbox->Arrived.end(), [](const Delivery &delivery) {
					return delivery.Bus == BusKind::Teleport && !delivery.Reply.Expected();
				});
			if (next == inbox->Arrived.end()) {
				break;
			}

			const Delivery taken = *next;
			inbox->Arrived.erase(next);

			admitted += AdmitArrival(store, taken);
		}

		return admitted;
	}

	void CollectTeleportHandoffAnswers(ecs::Store &store) {
		auto *handoffs = store.ResourceMutable<TeleportHandoffs>();
		if (handoffs == nullptr) return;
		world::Postbox box(store);
		if (!handoffs->ChannelOpened) {
			handoffs->ChannelOpened = box.OpenChannel(TELEPORT_HANDOFF_CHANNEL).Value != world::Ticket::NONE;
		}
		// **Read during the tick the mail arrived in**, because that is the only
		// time it is there: the next barrier drops what a ticked world left.
		for (const Delivery &delivery : box.Deliveries()) {
			if (delivery.Bus == BusKind::Channel && !delivery.Reply.Expected() &&
				delivery.Key.Text() == TELEPORT_HANDOFF_CHANNEL)
				handoffs->Answers.push_back(delivery.Payload);
		}
	}

	void RegisterTeleportAdmission(ecs::Scheduler &scheduler) {
		RegisterPortalTransferSystems(scheduler);
		if (scheduler.HasSystem("teleport.admit", ecs::Phase::PreSimulation)) {
			return;
		}
		scheduler.Add("teleport.admit", ecs::Phase::PreSimulation, [](ecs::Store &store) {
			SettleTeleports(store);
			(void)AdmitTeleports(store);
			CollectTeleportHandoffAnswers(store);
		});
	}
}
