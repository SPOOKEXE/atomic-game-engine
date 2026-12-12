// Attributes cross as one entry per instance, holding only what that client
// has not acknowledged. These cases drive an authority and replicas directly,
// losing, holding and reordering messages, and require every replica's view of
// the attributes it can see to match the server's once the link is quiet.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.attribute-deltas")
TEST_DEPENDS("engine.ecs.attributes")

namespace {
	using namespace engine;

	struct Marker {
		int32_t Value = 0;
	};

	// One connected client: its world, its replica, and messages it has been
	// sent but not yet handed (`Held`), for reordering.
	struct Peer {
		replication::ClientId Id;
		ecs::Store Store{"attribute-delta-replica"};
		replication::Replica Replica;
		std::vector<std::vector<std::byte>> Held;
	};

	// What happens to one outgoing message: delivered, lost, or held back.
	enum class Fate { Deliver, Lose, Hold };

	struct Net {
		ecs::Store Server{"attribute-delta-authority"};
		replication::Authority Authority;
		std::vector<std::unique_ptr<Peer>> Peers;
		std::function<bool(const Peer &, ecs::Entity)> Sees;
		uint64_t Tick = 0;

		explicit Net(const replication::AuthoritySettings &settings = {}) : Authority(settings) {
			static const auto marker =
				ecs::Components::Register<Marker>("replication_attribute_delta.Marker");
			(void)marker;
			ecs::RegisterAttributeComponents();
			Authority.Replicate(core::Name("replication_attribute_delta.Marker"));
			Authority.Replicate(
				core::Name("ecs.AttributeTable"), replication::ChangeDetection::Observed, true
			);
			Authority.SetInterest(
				[this](replication::ClientId client, ecs::Entity entity, const ecs::Store &) {
					if (!Sees) return true;
					for (const auto &peer : Peers)
						if (peer->Id == client) return Sees(*peer, entity);
					return true;
				}
			);
		}

		Peer &Join() {
			Peers.push_back(std::make_unique<Peer>());
			Peers.back()->Id = Authority.Admit();
			return *Peers.back();
		}

		ecs::Entity Make() {
			const auto entity = Server.Create();
			Server.Set(entity, Marker{1});
			return entity;
		}

		// One publish. `fate` decides each message; an acknowledgement is lost
		// when `ackLost` says so.
		void Step(
			const std::function<Fate(const Peer &, replication::MessageKind)> &fate = {},
			const std::function<bool(const Peer &)> &ackLost = {}
		) {
			Authority.Publish(Server, ++Tick);
			for (const auto &peer : Peers) {
				for (const auto &message : Authority.Outgoing(peer->Id)) {
					const auto kind =
						replication::PeekMessageKind(message).value_or(replication::MessageKind::User);
					const Fate chosen = fate ? fate(*peer, kind) : Fate::Deliver;
					if (chosen == Fate::Hold) peer->Held.push_back(message);
					if (chosen != Fate::Deliver) continue;
					const auto status = peer->Replica.Receive(peer->Store, message);
					REQUIRE(
						(status == replication::ApplyStatus::Ok || status == replication::ApplyStatus::Stale)
					);
				}
				const auto acknowledgement = peer->Replica.Acknowledge();
				if (!acknowledgement.empty() && !(ackLost && ackLost(*peer)))
					REQUIRE(Authority.Receive(peer->Id, acknowledgement));
			}
			Server.ClearChanges();
		}

		void Steps(size_t count) {
			for (size_t index = 0; index < count; ++index)
				Step();
		}

		// Hands a peer what it was holding, newest first.
		void Release(Peer &peer) {
			for (auto at = peer.Held.rbegin(); at != peer.Held.rend(); ++at) {
				const auto status = peer.Replica.Receive(peer.Store, *at);
				REQUIRE(
					(status == replication::ApplyStatus::Ok || status == replication::ApplyStatus::Stale)
				);
			}
			peer.Held.clear();
		}
	};

	ecs::AttributeValue Number(double value) {
		ecs::AttributeValue out;
		out.Type = ecs::PropertyType::Double;
		out.Double = value;
		return out;
	}

	ecs::AttributeValue Text(std::string value) {
		ecs::AttributeValue out;
		out.Type = ecs::PropertyType::String;
		out.String = std::move(value);
		return out;
	}

	// The attributes `entities` carry in `store`, encoded as a snapshot would
	// carry them, so two stores agree when the bytes do.
	std::vector<std::byte> Encoded(const ecs::Store &store, const std::vector<ecs::Entity> &entities) {
		const auto selected = ecs::SelectAttributes(store, entities);
		core::ByteWriter writer;
		ecs::Components::Describe(ecs::Components::Assigned<ecs::AttributeTable>())
			.Write(writer, &selected, 1);
		return writer.TakeBytes();
	}

	bool Agrees(const Net &net, const Peer &peer, const std::vector<ecs::Entity> &entities) {
		return Encoded(net.Server, entities) == Encoded(peer.Store, entities);
	}

	// Attribute entries and their value bytes in the deltas of one step.
	struct Carried {
		size_t Entries = 0;
		size_t Bytes = 0;
		size_t Snapshots = 0;
	};

	Carried Count(const Net &net, const Peer &peer) {
		Carried carried;
		for (const auto &message : net.Authority.Outgoing(peer.Id)) {
			core::ByteReader reader(message);
			replication::Message parsed;
			REQUIRE(replication::ReadMessage(reader, parsed));
			if (parsed.Kind == replication::MessageKind::SnapshotChunk) carried.Snapshots++;
			if (parsed.Kind != replication::MessageKind::Delta) continue;
			for (const auto &component : parsed.Delta.Components) {
				if (component.Component != core::Name("ecs.AttributeTable")) continue;
				carried.Entries += component.Entities.size();
				carried.Bytes += component.Values.size();
			}
		}
		return carried;
	}
}

TEST_CASE("attribute changes cross per instance and cost what changed", "[replication][attributes]") {
	Net net;
	std::vector<ecs::Entity> parts;
	for (int index = 0; index < 400; ++index) {
		const auto part = net.Make();
		parts.push_back(part);
		REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Phase"), Number(index)));
		REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Base"), Number(index * 2)));
		REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Label"), Text("part")));
	}
	auto &peer = net.Join();
	net.Steps(60);
	REQUIRE(peer.Replica.Joined());
	REQUIRE(Agrees(net, peer, parts));

	// Two instances change one attribute each: two entries, each holding one
	// value, and no blob.
	REQUIRE(ecs::SetAttribute(net.Server, parts[3], core::Name("Phase"), Number(-1)));
	REQUIRE(ecs::SetAttribute(net.Server, parts[300], core::Name("Phase"), Number(-2)));
	net.Authority.Publish(net.Server, ++net.Tick);
	const Carried carried = Count(net, peer);
	CHECK(carried.Entries == 2);
	CHECK(carried.Snapshots == 0);
	CHECK(carried.Bytes < 64);
	for (const auto &message : net.Authority.Outgoing(peer.Id))
		REQUIRE(peer.Replica.Receive(peer.Store, message) == replication::ApplyStatus::Ok);
	REQUIRE(net.Authority.Receive(peer.Id, peer.Replica.Acknowledge()));
	net.Server.ClearChanges();
	CHECK(Agrees(net, peer, parts));

	// Acknowledged, nothing is offered again on quiet ticks.
	net.Authority.Publish(net.Server, ++net.Tick);
	CHECK(Count(net, peer).Entries == 0);
}

TEST_CASE(
	"attribute entries converge under loss, lost acknowledgements and reordering", "[replication][attributes]"
) {
	Net net;
	std::vector<ecs::Entity> parts;
	for (int index = 0; index < 40; ++index) {
		parts.push_back(net.Make());
		REQUIRE(ecs::SetAttribute(net.Server, parts.back(), core::Name("Phase"), Number(index)));
	}
	auto &peer = net.Join();
	net.Steps(30);
	REQUIRE(peer.Replica.Joined());

	// Every tick changes values, adds and removes attributes and changes a
	// value's type, while deltas are lost, held back and released in reverse,
	// and acknowledgements are lost.
	for (int round = 0; round < 60; ++round) {
		for (size_t index = 0; index < parts.size(); index += 3)
			REQUIRE(
				ecs::SetAttribute(
					net.Server, parts[index], core::Name("Phase"), Number(round * 100.0 + index)
				)
			);
		const auto &flip = parts[static_cast<size_t>(round) % parts.size()];
		if (round % 2 == 0)
			REQUIRE(ecs::SetAttribute(net.Server, flip, core::Name("Phase"), Text("now text")));
		REQUIRE(
			ecs::SetAttribute(
				net.Server,
				parts[static_cast<size_t>(round * 7) % parts.size()],
				core::Name("Extra"),
				round % 3 == 0 ? ecs::AttributeValue{} : Number(round)
			)
		);
		net.Step(
			[round](const Peer &, replication::MessageKind kind) {
				if (kind != replication::MessageKind::Delta) return Fate::Deliver;
				if (round % 5 == 1) return Fate::Lose;
				if (round % 5 == 3) return Fate::Hold;
				return Fate::Deliver;
			},
			[round](const Peer &) { return round % 4 == 2; }
		);
		if (round % 5 == 4) net.Release(peer);
	}
	net.Release(peer);
	net.Steps(40);
	CHECK(Agrees(net, peer, parts));
}

TEST_CASE("a client joining later gets the table whole and changes after", "[replication][attributes]") {
	Net net;
	std::vector<ecs::Entity> parts;
	for (int index = 0; index < 60; ++index) {
		parts.push_back(net.Make());
		REQUIRE(ecs::SetAttribute(net.Server, parts.back(), core::Name("Phase"), Number(index)));
	}
	auto &first = net.Join();
	for (int round = 0; round < 40; ++round) {
		REQUIRE(
			ecs::SetAttribute(
				net.Server, parts[static_cast<size_t>(round)], core::Name("Phase"), Number(-round)
			)
		);
		net.Step();
	}
	REQUIRE(first.Replica.Joined());

	// The second client joins while values keep changing under it.
	auto &second = net.Join();
	for (int round = 0; round < 40; ++round) {
		REQUIRE(
			ecs::SetAttribute(
				net.Server, parts[static_cast<size_t>(round)], core::Name("Phase"), Number(round * 3)
			)
		);
		if (round == 10)
			REQUIRE(ecs::SetAttribute(net.Server, parts[0], core::Name("Phase"), ecs::AttributeValue{}));
		net.Step();
	}
	net.Steps(20);
	REQUIRE(second.Replica.Joined());
	CHECK(Agrees(net, first, parts));
	CHECK(Agrees(net, second, parts));
}

TEST_CASE("an instance re-entering a client's view gets its row whole", "[replication][attributes]") {
	Net net;
	const auto hidden = net.Make();
	const auto steady = net.Make();
	const std::vector<ecs::Entity> parts{hidden, steady};
	REQUIRE(ecs::SetAttribute(net.Server, hidden, core::Name("Kept"), Number(1)));
	REQUIRE(ecs::SetAttribute(net.Server, hidden, core::Name("Dropped"), Number(2)));
	REQUIRE(ecs::SetAttribute(net.Server, steady, core::Name("Kept"), Number(3)));
	auto &peer = net.Join();
	bool visible = true;
	net.Sees = [&](const Peer &, ecs::Entity entity) { return visible || entity != hidden; };
	net.Steps(30);
	REQUIRE(peer.Replica.Joined());
	REQUIRE(Agrees(net, peer, parts));

	// Out of view, its attributes change and one is removed; the client is
	// told nothing about them.
	visible = false;
	net.Steps(4);
	REQUIRE(ecs::SetAttribute(net.Server, hidden, core::Name("Kept"), Number(10)));
	REQUIRE(ecs::SetAttribute(net.Server, hidden, core::Name("Dropped"), ecs::AttributeValue{}));
	REQUIRE(ecs::SetAttribute(net.Server, hidden, core::Name("Added"), Text("new")));
	net.Steps(4);

	// Back in view, the client holds exactly what the server does.
	visible = true;
	net.Steps(10);
	CHECK(Agrees(net, peer, parts));
	ecs::AttributeValue read;
	CHECK_FALSE(ecs::GetAttribute(peer.Store, hidden, core::Name("Dropped"), read));
}

TEST_CASE(
	"attribute removals, type changes and an emptied table reach the client", "[replication][attributes]"
) {
	Net net;
	const auto part = net.Make();
	const std::vector<ecs::Entity> parts{part};
	REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Value"), Number(1)));
	auto &peer = net.Join();
	net.Steps(30);
	REQUIRE(peer.Replica.Joined());

	REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Value"), Text("one")));
	net.Steps(3);
	CHECK(Agrees(net, peer, parts));
	REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Value"), ecs::AttributeValue{}));
	net.Steps(3);
	CHECK(Agrees(net, peer, parts));
	ecs::AttributeValue read;
	CHECK_FALSE(ecs::GetAttribute(peer.Store, part, core::Name("Value"), read));
	REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Value"), Number(4)));
	net.Steps(3);
	CHECK(Agrees(net, peer, parts));

	// A replaced table voids every revision the client was measured against.
	ecs::AttributeTable replacement;
	replacement.SetValue(
		static_cast<uint32_t>(part.Id), core::Name("Other").Id(), Number(9), replacement.TakeRevision()
	);
	net.Server.SetResource(replacement);
	net.Steps(3);
	CHECK(Agrees(net, peer, parts));
	net.Server.RemoveResource<ecs::AttributeTable>();
	net.Steps(3);
	CHECK(peer.Store.Resource<ecs::AttributeTable>() == nullptr);
}

TEST_CASE("a reconnecting client starts from a fresh table", "[replication][attributes]") {
	Net net;
	std::vector<ecs::Entity> parts;
	for (int index = 0; index < 10; ++index) {
		parts.push_back(net.Make());
		REQUIRE(ecs::SetAttribute(net.Server, parts.back(), core::Name("Phase"), Number(index)));
	}
	auto &peer = net.Join();
	net.Steps(30);
	REQUIRE(Agrees(net, peer, parts));
	REQUIRE(net.Authority.Remove(peer.Id));
	net.Peers.clear();
	REQUIRE(ecs::SetAttribute(net.Server, parts[2], core::Name("Phase"), Number(50)));

	auto &again = net.Join();
	net.Steps(30);
	REQUIRE(again.Replica.Joined());
	CHECK(Agrees(net, again, parts));
}

TEST_CASE("an attribute row no message can hold arrives in an overlay", "[replication][attributes]") {
	Net net;
	const auto part = net.Make();
	const auto other = net.Make();
	const std::vector<ecs::Entity> parts{part, other};
	REQUIRE(ecs::SetAttribute(net.Server, other, core::Name("Small"), Number(1)));
	auto &peer = net.Join();
	net.Steps(30);
	REQUIRE(peer.Replica.Joined());

	REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Script"), Text(std::string(4096, 'x'))));
	REQUIRE(ecs::SetAttribute(net.Server, other, core::Name("Small"), Number(2)));
	net.Steps(30);
	CHECK(Agrees(net, peer, parts));

	// And later small changes still cross as entries.
	REQUIRE(ecs::SetAttribute(net.Server, other, core::Name("Small"), Number(3)));
	net.Steps(4);
	CHECK(Agrees(net, peer, parts));
}

// Becoming client-local, itself or through an ancestor, is leaving the
// client's view: the replica forgets the instance and keeps what it last held,
// attributes as much as components, and the row comes back whole.
TEST_CASE(
	"an instance that becomes client-local leaves the client like its components", "[replication][attributes]"
) {
	Net net;
	const auto folder =
		ecs::Classes::Register("ReplicationAttributeLocalFolder", ecs::Classes::RegisterInstanceRoot(), {});
	const auto instance = [&](const char *name) {
		const auto made = net.Server.CreateInstance(folder, name);
		net.Server.Set(made, Marker{1});
		return made;
	};
	const auto local = instance("local");
	const auto parent = instance("parent");
	const auto child = instance("child");
	const auto steady = instance("steady");
	REQUIRE(net.Server.SetParent(child, parent));
	const std::vector<ecs::Entity> parts{local, parent, child, steady};
	for (const auto part : parts) {
		REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Kept"), Number(1)));
		REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Dropped"), Number(2)));
	}
	auto &peer = net.Join();
	net.Steps(30);
	REQUIRE(peer.Replica.Joined());
	REQUIRE(Agrees(net, peer, parts));

	net.Server.Set(local, ecs::ClientLocal{});
	net.Server.Set(parent, ecs::ClientLocal{});
	net.Steps(4);
	std::vector<ecs::Entity> forgotten(peer.Replica.Forgotten().begin(), peer.Replica.Forgotten().end());
	std::sort(forgotten.begin(), forgotten.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
	CHECK(forgotten == std::vector<ecs::Entity>{local, parent, child});
	peer.Replica.ClearForgotten();

	// While local, nothing about them crosses; the client keeps its last rows.
	for (const auto part : parts) {
		REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Kept"), Number(10)));
		REQUIRE(ecs::SetAttribute(net.Server, part, core::Name("Dropped"), ecs::AttributeValue{}));
	}
	net.Steps(4);
	CHECK(Agrees(net, peer, {steady}));
	ecs::AttributeValue read;
	for (const auto part : {local, parent, child}) {
		REQUIRE(ecs::GetAttribute(peer.Store, part, core::Name("Kept"), read));
		CHECK(read.Double == 1);
	}

	net.Server.Remove<ecs::ClientLocal>(local);
	net.Server.Remove<ecs::ClientLocal>(parent);
	net.Steps(10);
	CHECK(Agrees(net, peer, parts));
	for (const auto part : parts)
		CHECK_FALSE(ecs::GetAttribute(peer.Store, part, core::Name("Dropped"), read));
}
