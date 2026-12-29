// What a publish works out once and hands to every client.
//
// **The bytes a client is sent may not say whether the work behind them was
// shared.** `AuthoritySettings::ParallelClientThreshold` keeps the way where each
// client writes its own rows, so the same world goes through both here, with
// refused messages, lost answers and changing interest, and every message has to
// match. A blob shared by several clients is held against the one a client gets
// that has an authority to itself.
//
// The writers count their calls, because sharing that stopped working would still
// send the right bytes.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/replication/Audit.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.sharedwork")
// The stream whose bytes this compares, and the lanes it runs on.
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.replication.publishlanes")

using namespace engine;
using core::Name;
using ecs::Entity;
using ecs::Store;
using replication::Authority;
using replication::AuthoritySettings;
using replication::ClientId;
using replication::Message;
using replication::MessageKind;

namespace shared_work_test {

	struct Place {
		float X = 0.0f;
		float Y = 0.0f;
	};

	// A value of varying length, some of them longer than a message.
	struct Text {
		std::string Value;
		uint64_t Revision = 0;
	};

	std::atomic<size_t> TextWrites{0};

	void WriteTexts(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *texts = static_cast<const Text *>(source);
		for (size_t index = 0; index < count; index++) {
			TextWrites.fetch_add(1, std::memory_order_relaxed);
			writer.WriteString(texts[index].Value);
			writer.WriteUInt64(texts[index].Revision);
		}
	}

	void ReadTexts(core::ByteReader &reader, void *destination, size_t count) {
		auto *texts = static_cast<Text *>(destination);
		for (size_t index = 0; index < count; index++) {
			texts[index].Value = std::string(reader.ReadString());
			texts[index].Revision = reader.ReadUInt64();
		}
	}

	// The same value under a type that says when it changes.
	struct Keyed : Text {};

	uint64_t KeyedRevision(const void *value) {
		return static_cast<const Keyed *>(value)->Revision;
	}

	constexpr const char *PLACE = "shared_work_test.Place";
	constexpr const char *TEXT = "shared_work_test.Text";
	constexpr const char *KEYED = "shared_work_test.Keyed";
	constexpr uint32_t LONGEST_TEXT = 16384;

	void WriteKeyed(core::ByteWriter &writer, const void *source, size_t count) {
		for (size_t index = 0; index < count; index++)
			WriteTexts(writer, static_cast<const Text *>(static_cast<const Keyed *>(source) + index), 1);
	}

	void ReadKeyed(core::ByteReader &reader, void *destination, size_t count) {
		for (size_t index = 0; index < count; index++)
			ReadTexts(reader, static_cast<Text *>(static_cast<Keyed *>(destination) + index), 1);
	}

	void RegisterTypes() {
		static const bool once = [] {
			ecs::Components::Register<Place>(PLACE);
			ecs::Components::Register<Text>(TEXT, WriteTexts, ReadTexts, LONGEST_TEXT);
			ecs::Components::Register<Keyed>(KEYED, WriteKeyed, ReadKeyed, LONGEST_TEXT, KeyedRevision);
			return true;
		}();
		(void)once;
	}

	struct Pool {
		Pool() {
			parallel::Jobs::Start(3);
		}
		~Pool() {
			parallel::Jobs::Stop();
		}
	};

	AuthoritySettings SettingsWith(size_t threshold) {
		AuthoritySettings settings;
		settings.ChunksPerTick = 65536;
		settings.JoinsPerTick = 0;
		settings.ParallelClientThreshold = threshold;
		return settings;
	}

	Text TextOf(uint64_t seed, bool tooLong) {
		return {
			std::string(tooLong ? 3000 + seed % 500 : seed % 190, static_cast<char>('a' + seed % 26)), seed
		};
	}

	// Tells the authority that a client has everything of its last publish.
	void Acknowledge(Authority &server, ClientId client, uint64_t tick) {
		uint64_t revision = 0;
		for (const auto &bytes : server.Outgoing(client)) {
			core::ByteReader reader(bytes);
			Message message;
			REQUIRE(replication::ReadMessage(reader, message));
			if (message.Kind == MessageKind::Delta) revision = std::max(revision, message.Delta.Revision);
			if (message.Kind == MessageKind::SnapshotChunk)
				revision = std::max(revision, message.Chunk.Revision);
		}
		if (revision == 0) return;
		core::ByteWriter writer;
		WriteMessage(writer, replication::Applied{tick, 0, revision});
		server.Receive(client, writer.Bytes());
	}

	// The far end of one client's link.
	struct Peer {
		Store World{"shared_work_client"};
		replication::Replica Replica;
	};

	// A world that makes, moves, rewrites and destroys, published to clients whose
	// link refuses and loses, each by a rule both runs share.
	//
	// **Real replicas answer, because an answer is said again until the server has
	// it.** One that is lost and never repeated leaves a client waiting for
	// `ResnapshotAfterTicks`, which no connector does.
	struct Churn {
		static constexpr size_t CLIENTS = 20;

		Store World{"shared_work"};
		Authority Server;
		std::vector<ClientId> Clients;
		std::vector<std::unique_ptr<Peer>> Peers;
		std::vector<Entity> Entities;
		// What the messages each client took told it exists.
		std::vector<std::set<uint64_t>> Told;
		// What the copy of the world each client was last sent holds.
		std::vector<std::set<uint64_t>> Copied;
		uint64_t Tick = 1;
		// Which rows each client is shown.
		uint64_t View = 0;

		explicit Churn(size_t threshold) {
			RegisterTypes();
			AuthoritySettings settings = SettingsWith(threshold);
			settings.Audit.Enabled = true;
			settings.Audit.EveryTicks = 2;
			settings.BytesPerTick = 6000;
			settings.RecoveryRowsPerTick = 24;
			Server = Authority(settings);
			Server.Replicate(Name(PLACE), replication::ChangeDetection::Observed);
			Server.Replicate(Name(TEXT), replication::ChangeDetection::Observed);
			Server.SetInterest([this](ClientId client, Entity entity, const Store &) {
				return Sees(client, entity);
			});
			for (size_t index = 0; index < 160; index++)
				Make(index);
			for (size_t at = 0; at < CLIENTS; at++) {
				Clients.push_back(Server.Admit());
				Peers.push_back(std::make_unique<Peer>());
			}
			Told.resize(CLIENTS);
			Copied.resize(CLIENTS);
		}

		bool Sees(ClientId client, Entity entity) const {
			return (entity.Id + client.Index + View) % 5 != 0;
		}

		void Make(uint64_t seed) {
			const Entity entity = World.Create();
			World.Set(entity, Place{static_cast<float>(seed), 0.0f});
			if (seed % 3 != 0) World.Set(entity, TextOf(seed, seed % 41 == 7));
			Entities.push_back(entity);
		}

		void Step(bool clean) {
			// Moves on every few ticks, so rows leave a view and come back.
			View = Tick / 5;
			for (size_t at = 0; at < 40; at++) {
				const Entity entity = Entities[(Tick * 13 + at * 3) % Entities.size()];
				World.Set(entity, Place{static_cast<float>(Tick), static_cast<float>(at)});
				if (at % 5 == 0 && World.Has<Text>(entity))
					World.Set(entity, TextOf(Tick * 100 + at, (Tick + at) % 37 == 0));
			}
			for (size_t at = 0; at < 4; at++) {
				const size_t gone = (Tick * 7 + at * 31) % Entities.size();
				World.Destroy(Entities[gone]);
				Entities.erase(Entities.begin() + static_cast<ptrdiff_t>(gone));
				Make(Tick * 1000 + at);
			}

			Exchange(clean);
		}

		// One publish and what becomes of its messages.
		void Exchange(bool clean) {
			Server.Publish(World, Tick);
			for (size_t at = 0; at < Clients.size(); at++)
				Deliver(at, clean);
			World.ClearChanges();
			Tick++;
		}

		// A message may be refused, which the server is told, or a delta lost, or the
		// answer, which it is not.
		void Deliver(size_t at, bool clean) {
			const ClientId client = Clients[at];
			Peer &peer = *Peers[at];
			const size_t count = Server.Outgoing(client).size();
			const uint64_t fate = clean ? UINT64_MAX : (Tick * 31 + at * 17) % 9;
			const size_t refused = fate == 0 && count > 0 ? (Tick + at) % count : count;
			bool losing = fate == 1;

			for (size_t index = 0; index < count; index++) {
				const std::vector<std::byte> &bytes = Server.Outgoing(client)[index];
				core::ByteReader reader(bytes);
				Message message;
				REQUIRE(replication::ReadMessage(reader, message));
				if (IsWorld(message) && message.Chunk.Tick == Tick) Copied[at] = Expected(at);
				if (index == refused) {
					// Before the next goes out, because it may change what the last says.
					Server.Unsent(client, index);
					continue;
				}
				if (losing && message.Kind == MessageKind::Delta) {
					losing = false;
					continue;
				}
				Follow(at, message);
				(void)peer.Replica.Receive(peer.World, bytes);
			}
			// A replica names what its host may drop, and leaves the dropping to it.
			for (const Entity entity : peer.Replica.Forgotten())
				peer.World.Destroy(entity);
			peer.Replica.ClearForgotten();
			if (fate == 2) return;
			for (const std::vector<std::byte> &answer : {peer.Replica.Acknowledge(), peer.Replica.Dispute()})
				if (!answer.empty()) Server.Receive(client, answer);
		}

		// How many rows a client lacks, has too many or holds an old value of.
		size_t Wrong(size_t at) const {
			const Store &held = Peers[at]->World;
			const std::set<uint64_t> expected = Expected(at);
			size_t wrong = 0;
			for (const uint64_t id : expected) {
				const Entity entity{id};
				const Place *place = held.Get<Place>(entity);
				const Place &wanted = *World.Get<Place>(entity);
				if (place == nullptr || place->X != wanted.X || place->Y != wanted.Y) wrong++;
				const Text *text = held.Get<Text>(entity);
				const Text *wantedText = World.Get<Text>(entity);
				if ((text == nullptr) != (wantedText == nullptr) ||
					(text != nullptr &&
					 (text->Value != wantedText->Value || text->Revision != wantedText->Revision)))
					wrong++;
			}
			Peers[at]->World.Each<const Place>([&](Entity entity, const Place &) {
				if (!expected.contains(entity.Id)) wrong++;
			});
			return wrong;
		}

		static bool IsWorld(const Message &message) {
			return message.Kind == MessageKind::SnapshotChunk &&
				   message.Chunk.Stage == replication::SnapshotStage::World;
		}

		// The structure messages alone have to keep a client's set exact: nothing
		// is made twice and nothing goes that it was not told of.
		void Follow(size_t at, const Message &message) {
			std::set<uint64_t> &told = Told[at];
			if (IsWorld(message)) {
				told = Copied[at];
				return;
			}
			if (message.Kind != MessageKind::Structure) return;
			CHECK(std::ranges::is_sorted(message.Structure.Created, {}, &Entity::Id));
			for (const Entity entity : message.Structure.Created)
				CHECK(told.insert(entity.Id).second);
			for (const Entity entity : message.Structure.Destroyed) {
				CHECK_FALSE(World.Alive(entity));
				CHECK(told.erase(entity.Id) == 1);
			}
			for (const Entity entity : message.Structure.Forgotten) {
				CHECK(World.Alive(entity));
				CHECK(told.erase(entity.Id) == 1);
			}
		}

		std::set<uint64_t> Expected(size_t at) const {
			std::set<uint64_t> seen;
			for (const Entity entity : Entities)
				if (Sees(Clients[at], entity)) seen.insert(entity.Id);
			return seen;
		}

		std::vector<std::vector<std::byte>> Sent() const {
			std::vector<std::vector<std::byte>> all;
			for (const ClientId client : Clients)
				for (const std::vector<std::byte> &message : Server.Outgoing(client))
					all.push_back(message);
			return all;
		}
	};
}

using namespace shared_work_test;

TEST_CASE(
	"rows written once for all send what each client would write, under loss", "[replication][parallel]"
) {
	const Pool workers;
	REQUIRE(parallel::Jobs::WorkerCount() > 0);

	const auto apart = std::make_unique<Churn>(SIZE_MAX);
	const auto shared = std::make_unique<Churn>(0);

	size_t oversized = 0;
	size_t audits = 0;
	for (int tick = 0; tick < 60; tick++) {
		INFO("tick " << tick);
		const bool clean = tick >= 50;
		apart->Step(clean);
		shared->Step(clean);
		REQUIRE(apart->Sent() == shared->Sent());
		oversized += shared->Server.Stats().Oversized;
		audits += shared->Server.Stats().Audits;
		CHECK((shared->Server.Stats().AuditBytes > 0) == (shared->Server.Stats().Audits > 0));
		CHECK(shared->Server.Stats().AuditBytes <= shared->Server.Stats().Bytes);
	}

	// Or the ways this is about were never taken.
	CHECK(oversized > 0);
	CHECK(audits > 0);

	// A world that stands still is agreed on, whatever was refused before.
	for (int tick = 0; tick < 40; tick++) {
		apart->Exchange(true);
		shared->Exchange(true);
		REQUIRE(apart->Sent() == shared->Sent());
	}
	for (size_t at = 0; at < shared->Clients.size(); at++) {
		INFO("client " << at);
		CHECK((shared->Told[at] == shared->Expected(at)));
		CHECK(shared->Wrong(at) == 0);
	}
}

TEST_CASE("a changed row is written once however many clients are sent it", "[replication][parallel]") {
	const Pool workers;
	RegisterTypes();
	Store world("shared_once");
	Authority server(SettingsWith(2));
	server.Replicate(Name(TEXT), replication::ChangeDetection::Observed);
	std::vector<Entity> entities;
	for (size_t index = 0; index < 700; index++) {
		entities.push_back(world.Create());
		world.Set(entities.back(), TextOf(index % 20, false));
	}
	std::vector<ClientId> clients;
	for (size_t at = 0; at < 12; at++)
		clients.push_back(server.Admit());

	// Twelve joins of one view are one copy of the world, written once.
	TextWrites = 0;
	server.Publish(world, 1);
	CHECK(TextWrites == entities.size());
	for (const ClientId client : clients) {
		REQUIRE_FALSE(server.Outgoing(client).empty());
		CHECK(std::ranges::equal(server.Outgoing(client), server.Outgoing(clients.front())));
		Acknowledge(server, client, 1);
	}
	world.ClearChanges();

	// More rows than one block holds.
	for (size_t index = 0; index < 600; index++)
		world.Set(entities[index], TextOf(index % 20 + 1, false));
	TextWrites = 0;
	server.Publish(world, 2);
	CHECK(TextWrites == 600);
	for (const ClientId client : clients)
		CHECK_FALSE(server.Outgoing(client).empty());
}

TEST_CASE("a shared blob is the one a client alone would get", "[replication][parallel]") {
	const Pool workers;
	RegisterTypes();

	// Three clients of one server, the last with a view of its own, beside a server
	// each for the first and the last.
	struct Host {
		Store World{"shared_blob"};
		Authority Server{SettingsWith(8)};
		std::vector<Entity> Entities;
		std::vector<ClientId> Clients;

		Host(size_t clients, uint32_t narrow) {
			Server.Replicate(Name(PLACE), replication::ChangeDetection::Observed);
			Server.Replicate(Name(TEXT), replication::ChangeDetection::Observed);
			Server.SetInterest([narrow](ClientId client, Entity entity, const Store &) {
				return client.Index != narrow || entity.Id % 3 != 0;
			});
			for (size_t index = 0; index < 90; index++) {
				Entities.push_back(World.Create());
				World.Set(Entities.back(), Place{static_cast<float>(index), 1.0f});
				World.Set(Entities.back(), TextOf(index, false));
			}
			for (size_t at = 0; at < clients; at++)
				Clients.push_back(Server.Admit());
		}

		void Step(uint64_t tick) {
			Server.Publish(World, tick);
			World.ClearChanges();
		}
	};
	Host together(3, 2);
	Host wide(1, UINT32_MAX);
	Host narrow(1, 0);
	const std::array hosts{&together, &wide, &narrow};

	const auto compare = [&] {
		const auto first = together.Server.Outgoing(together.Clients[0]);
		CHECK(std::ranges::equal(first, together.Server.Outgoing(together.Clients[1])));
		CHECK(std::ranges::equal(first, wide.Server.Outgoing(wide.Clients[0])));
		CHECK(
			std::ranges::equal(
				together.Server.Outgoing(together.Clients[2]), narrow.Server.Outgoing(narrow.Clients[0])
			)
		);
	};

	uint64_t tick = 1;
	size_t overlays = 0;
	for (int round = 0; round < 12; round++) {
		INFO("round " << round);
		// A value no message holds goes as a slice, a tick after it changed.
		if (round % 4 == 1)
			for (Host *host : hosts)
				for (const size_t index : {4u, 5u, 40u})
					host->World.Set(host->Entities[index], TextOf(tick * 10 + index, true));
		for (Host *host : hosts) {
			host->World.Set(host->Entities[tick * 7 % 90], Place{static_cast<float>(tick), 3.0f});
			host->Step(tick);
		}
		compare();
		for (const auto &bytes : together.Server.Outgoing(together.Clients[0])) {
			core::ByteReader reader(bytes);
			Message message;
			REQUIRE(replication::ReadMessage(reader, message));
			overlays += message.Kind == MessageKind::SnapshotChunk &&
								message.Chunk.Stage == replication::SnapshotStage::Overlay
							? 1
							: 0;
		}
		// One answer is lost, and once the link refuses the end of a slice.
		for (Host *host : hosts)
			for (const ClientId client : host->Clients) {
				const size_t sent = host->Server.Outgoing(client).size();
				if (round == 6 && sent > 0)
					host->Server.Unsent(client, sent - 1);
				else if (round != 3)
					Acknowledge(host->Server, client, tick);
			}
		tick++;
	}
	CHECK(overlays > 0);
}

TEST_CASE("a leaf kept from an earlier audit is the leaf a fresh one makes", "[replication][audit]") {
	RegisterTypes();
	Store world("shared_leaves");
	std::vector<Entity> entities;
	for (size_t index = 0; index < 6; index++) {
		entities.push_back(world.Create());
		world.Set(entities.back(), Place{static_cast<float>(index), 2.0f});
		Keyed keyed;
		static_cast<Text &>(keyed) = TextOf(index + 1, index == 3);
		world.Set(entities.back(), keyed);
	}
	const std::array components{ecs::Components::Of<Place>(), ecs::Components::Of<Keyed>()};
	const std::array swapped{components[1], components[0]};
	replication::AuditLeaves leaves;
	const auto digest = [&](std::span<const ecs::ComponentId> list, replication::AuditLeaves *known) {
		return replication::AuditDigest(world, list, entities, replication::AuditSide::Authority, {}, known);
	};

	const auto fresh = digest(components, nullptr);
	CHECK(digest(components, &leaves) == fresh);
	// Only the type that says when it changes is kept.
	CHECK(leaves.Size() == entities.size());
	TextWrites = 0;
	CHECK(digest(components, &leaves) == fresh);
	CHECK(TextWrites == 0);

	// The place in the list is part of a leaf, and so is a new value.
	CHECK(digest(swapped, &leaves) == digest(swapped, nullptr));
	Keyed changed;
	static_cast<Text &>(changed) = TextOf(99, false);
	world.Set(entities[2], changed);
	CHECK(digest(components, &leaves) == digest(components, nullptr));
	CHECK(digest(components, &leaves) != fresh);

	// It never grows past its bound.
	for (uint32_t at = 0; at < replication::AuditLeaves::MAXIMUM_LEAVES * 2; at++)
		leaves.Keep({.Entity = at + 1, .Component = 1}, fresh);
	CHECK(leaves.Size() <= replication::AuditLeaves::MAXIMUM_LEAVES);
}

namespace shared_work_test {
	struct Late {
		uint32_t Value = 0;
	};
}

TEST_CASE("a type registered or enabled after the first publish still crosses", "[replication]") {
	RegisterTypes();
	Store world("shared_late");
	Authority server(SettingsWith(8));
	server.Replicate(Name(PLACE), replication::ChangeDetection::Observed);
	server.Replicate(Name("shared_work_test.Late"), replication::ChangeDetection::Observed);
	const Entity entity = world.Create();
	world.Set(entity, Place{1.0f, 2.0f});
	const ClientId client = server.Admit();

	const auto carries = [&](const char *component) {
		for (const auto &bytes : server.Outgoing(client)) {
			core::ByteReader reader(bytes);
			Message message;
			REQUIRE(replication::ReadMessage(reader, message));
			if (message.Kind != MessageKind::Delta) continue;
			for (const auto &entry : message.Delta.Components)
				if (entry.Component == Name(component)) return true;
		}
		return false;
	};
	uint64_t tick = 1;
	const auto step = [&] {
		server.Publish(world, tick);
		world.ClearChanges();
		Acknowledge(server, client, tick++);
	};
	step();
	step();
	CHECK_FALSE(carries("shared_work_test.Late"));

	ecs::Components::Register<Late>("shared_work_test.Late");
	world.Set(entity, Late{7});
	step();
	CHECK(carries("shared_work_test.Late"));

	server.Replicate(Name(TEXT), replication::ChangeDetection::Observed);
	world.Set(entity, TextOf(5, false));
	step();
	CHECK(carries(TEXT));
}
