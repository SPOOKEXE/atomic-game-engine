// What a peer that is trying to do harm can send, in both directions.
//
// `Ownership.cpp` holds what a client may write and `Protocol.cpp` what parses.
// This suite is the messages that are neither: they parse, or nearly parse, and
// were written by somebody who has read the decoders.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Random.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/replication/Submission.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.hostile")
TEST_DEPENDS("engine.replication.protocol")
TEST_DEPENDS("engine.replication.ownership")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::core::Random;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::replication::ApplyStatus;
using engine::replication::Authority;
using engine::replication::ClientId;
using engine::replication::ComponentDelta;
using engine::replication::Delta;
using engine::replication::MessageKind;
using engine::replication::Replica;

namespace hostile_test {
	struct Spot {
		float X = 0.0f;
	};

	// Holds memory of this process, so it has no reader: like every catalogue
	// and derived cache the engine registers.
	struct Private {
		std::vector<int> Held;
	};

	// Counts how often a client's bytes reached a reader.
	struct Counted {
		uint32_t Value = 0;
		static inline size_t Reads = 0;
	};
	void WriteCounted(ByteWriter &writer, const void *source, size_t count) {
		for (size_t index = 0; index < count; index++)
			writer.WriteUInt32(static_cast<const Counted *>(source)[index].Value);
	}
	void ReadCounted(ByteReader &reader, void *destination, size_t count) {
		Counted::Reads += count;
		for (size_t index = 0; index < count; index++)
			static_cast<Counted *>(destination)[index].Value = reader.ReadUInt32();
	}

	void RegisterTypes() {
		static const bool once = [] {
			Components::Register<Spot>("hostile_test.Spot");
			Components::Register<Private>("hostile_test.Private");
			Components::Register<Counted>("hostile_test.Counted", WriteCounted, ReadCounted);
			engine::ecs::Classes::RegisterInstanceRoot();
			engine::world::RegisterMailboxTypes();
			const std::array<engine::ecs::FieldSpec, 2> fields{
				engine::ecs::FieldSpec{.Name = "Label", .Type = engine::ecs::PropertyType::String},
				engine::ecs::FieldSpec{.Name = "Ramp", .Type = engine::ecs::PropertyType::NumberSequence}
			};
			const auto declared = engine::ecs::Schemas::Register("hostile_test.Declared", fields);
			constexpr std::array<std::string_view, 1> tags{"replicated"};
			engine::ecs::Schemas::SetTags(declared.Id, tags);
			return true;
		}();
		(void)once;
	}

	template <class T> std::vector<std::byte> Encode(const T &message) {
		ByteWriter writer;
		WriteMessage(writer, message);
		return writer.TakeBytes();
	}

	std::vector<std::byte> SpotBytes(float x) {
		std::vector<std::byte> bytes(sizeof(float));
		std::memcpy(bytes.data(), &x, sizeof(float));
		return bytes;
	}

	Delta Naming(std::string_view component, std::vector<Entity> entities, std::vector<std::byte> values) {
		Delta delta;
		delta.Tick = 1;
		delta.Final = true;
		ComponentDelta one;
		one.Component = Name(component);
		one.Entities = std::move(entities);
		one.Values = std::move(values);
		delta.Components.push_back(std::move(one));
		return delta;
	}

	// A server and a client in one process, joined, with a small tree between
	// them that uses every kind of row the wire carries.
	struct Pair {
		Pair() : Server("hostile_server"), Client("hostile_client") {
			RegisterTypes();
			for (const char *name :
				 {"hostile_test.Spot", "ecs.Hierarchy", "ecs.InstanceName", "ecs.InstanceClass"})
				Authority_.Replicate(Name(name));
			Authority_.Replicate(
				Name("ecs.AttributeTable"), engine::replication::ChangeDetection::Observed, true
			);
			Handle = Authority_.Admit();
			const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
			Root = Server.CreateInstance(instance, "Root");
			for (int index = 0; index < 4; index++) {
				const Entity child = Server.CreateInstance(instance, "Child" + std::to_string(index));
				Server.SetParent(child, Root);
				Server.Set(child, Spot{static_cast<float>(index)});
				Children.push_back(child);
			}
			for (int attempt = 0; attempt < 32 && !Replica_.Joined(); attempt++)
				Tick();
		}

		std::vector<std::vector<std::byte>> Tick(bool deliver = true) {
			Now++;
			Authority_.Publish(Server, Now);
			std::vector<std::vector<std::byte>> sent;
			for (const auto &message : Authority_.Outgoing(Handle)) {
				sent.emplace_back(message.begin(), message.end());
				if (deliver) Replica_.Receive(Client, message);
			}
			Server.ClearChanges();
			if (const auto ack = Replica_.Acknowledge(); deliver && !ack.empty())
				Authority_.Receive(Handle, ack);
			return sent;
		}

		Store Server;
		Store Client;
		Authority Authority_;
		Replica Replica_;
		ClientId Handle;
		Entity Root;
		std::vector<Entity> Children;
		uint64_t Now = 0;
	};

	// Walks the tree every way a script or a system does. Returning at all is
	// the assertion: a cycle in it never would.
	size_t WalkTree(Store &store) {
		size_t seen = 0;
		store.EachEntity([&](Entity entity) {
			for (Entity up = store.ParentOf(entity); up != engine::ecs::NULL_ENTITY; up = store.ParentOf(up))
				seen++;
			seen += store.FindFirstChild(entity, "nothing is called this") != engine::ecs::NULL_ENTITY;
			seen += store.IsDescendantOf(entity, Entity{1}) ? 1 : 0;
		});
		return seen;
	}

	// Truncates at every length, then flips bytes, handing each result to `use`.
	template <class Use>
	void Mutate(const std::vector<std::byte> &message, uint32_t seed, uint32_t flips, const Use &use) {
		for (size_t length = 0; length < message.size(); length++)
			use(std::vector<std::byte>(message.begin(), message.begin() + static_cast<long>(length)));
		for (uint32_t flip = 0; flip < flips; flip++) {
			std::vector<std::byte> damaged = message;
			const uint32_t times = 1 + Random::Bits(seed, flip * 9) % 4;
			for (uint32_t at = 0; at < times; at++) {
				// The first three bytes only choose the version and the kind.
				const size_t where = 3 + Random::Bits(seed, flip * 9 + 1 + at * 2) % (damaged.size() - 3);
				damaged[where] = static_cast<std::byte>(Random::Bits(seed, flip * 9 + 2 + at * 2));
			}
			use(damaged);
		}
	}
}

using namespace hostile_test;

TEST_CASE("a client's delta reaches no reader it may not write through", "[replication][hostile]") {
	Pair pair;
	REQUIRE(pair.Replica_.Joined());
	const Entity mine = pair.Children[0];
	pair.Authority_.SetOwnership([mine](ClientId, Entity entity, const Store &) { return entity == mine; });
	pair.Authority_.SetSubmittable({Name("hostile_test.Spot")});
	uint64_t tick = 0;
	const auto submit = [&](Delta delta) {
		delta.Tick = ++tick;
		return pair.Authority_.Receive(pair.Handle, Encode(delta));
	};

	// A component with no reader. Reached through its descriptor this called a
	// null function, before anybody asked whether the client may write it.
	CHECK(submit(Naming("hostile_test.Private", {mine}, {})));
	CHECK(pair.Authority_.ApplySubmitted(pair.Handle, pair.Server) == ApplyStatus::Ok);
	CHECK(pair.Authority_.Stats().Unowned == 1);

	Counted::Reads = 0;
	CHECK(submit(Naming("hostile_test.Counted", {mine}, std::vector<std::byte>(4))));
	CHECK(submit(Naming("ecs.AttributeTable", {mine}, std::vector<std::byte>(64, std::byte{0xFF}))));
	CHECK(pair.Authority_.ApplySubmitted(pair.Handle, pair.Server) == ApplyStatus::Ok);
	CHECK(Counted::Reads == 0);
	CHECK(pair.Authority_.Stats().Unowned == 3);

	// Taking a component off a body its owner may only move.
	Delta removal = Naming("hostile_test.Spot", {mine}, SpotBytes(7.0f));
	removal.Components[0].Removed = {mine, engine::ecs::NULL_ENTITY};
	CHECK(submit(removal));
	CHECK(pair.Authority_.ApplySubmitted(pair.Handle, pair.Server) == ApplyStatus::Ok);
	REQUIRE(pair.Server.Get<Spot>(mine) != nullptr);
	CHECK(pair.Server.Get<Spot>(mine)->X == 7.0f);
	CHECK(pair.Authority_.Stats().Unowned == 5);

	// Text nobody here has seen stays unseen: an interned name is for ever.
	const size_t names = Name::Count();
	const auto refused = pair.Authority_.Stats().Refused;
	ByteWriter delta;
	delta.WriteUInt16(engine::replication::PROTOCOL_VERSION);
	delta.WriteUInt8(static_cast<uint8_t>(MessageKind::Delta));
	for (int word = 0; word < 4; word++)
		delta.WriteUInt64(100);
	delta.WriteUInt16(0);
	delta.WriteBool(true);
	delta.WriteUInt64(0);
	delta.WriteUInt32(0);
	delta.WriteUInt64(0);
	delta.WriteBool(false);
	delta.WriteUInt32(1);
	delta.WriteString("hostile_test.never interned by anybody");
	for (int word = 0; word < 5; word++)
		delta.WriteUInt32(0);
	CHECK_FALSE(pair.Authority_.Receive(pair.Handle, delta.Bytes()));
	ByteWriter schema;
	schema.WriteUInt16(engine::replication::PROTOCOL_VERSION);
	schema.WriteUInt8(static_cast<uint8_t>(MessageKind::Schemas));
	schema.WriteString("hostile_test.nor was this");
	schema.WriteUInt32(4);
	schema.WriteUInt32(0);
	schema.WriteUInt32(4);
	schema.WriteUInt32(0);
	CHECK_FALSE(pair.Authority_.Receive(pair.Handle, schema.Bytes()));
	CHECK(Name::Count() == names);
	CHECK(pair.Authority_.Stats().Refused == refused + 2);

	// What waits for a tick that is not coming is bounded.
	size_t inputs = 0;
	size_t submissions = 0;
	for (uint32_t at = 0; at < 5000; at++) {
		inputs +=
			pair.Authority_.Receive(pair.Handle, Encode(engine::replication::Input{.Tick = at, .Bytes = {}}));
		submissions += submit(Naming("hostile_test.Spot", {mine}, SpotBytes(1.0f)));
	}
	CHECK(inputs == pair.Authority_.Inputs(pair.Handle).size());
	CHECK(inputs < 5000);
	// A submission is a client's whole answer, so the oldest one makes room.
	CHECK(submissions == 5000);
	CHECK(pair.Authority_.Stats().Refused == refused + 2 + (5000 - inputs));
	// A tick that does come makes room again.
	CHECK(pair.Authority_.ApplySubmitted(pair.Handle, pair.Server) == ApplyStatus::Ok);
	CHECK(submit(Naming("hostile_test.Spot", {mine}, SpotBytes(1.0f))));
	pair.Authority_.ClearInputs(pair.Handle);
	CHECK(pair.Authority_.Receive(pair.Handle, Encode(engine::replication::Input{.Tick = 1, .Bytes = {}})));
}

TEST_CASE("a server cannot name its way into a client's memory", "[replication][hostile]") {
	Pair pair;
	REQUIRE(pair.Replica_.Joined());
	pair.Client.SetResource(engine::world::Replica{.Active = true, .Of = Name("Root"), .View = {}});
	uint64_t tick = pair.Now;
	const auto send = [&](Delta delta) {
		delta.Tick = delta.Revision = ++tick;
		return pair.Replica_.Receive(pair.Client, Encode(delta));
	};

	CHECK(send(Naming("hostile_test.Private", {pair.Children[0]}, {})) == ApplyStatus::UnknownComponent);

	// The mirror stays a mirror, or a script on it could post as this client.
	Delta unmark = Naming("world.Replica", {}, {});
	unmark.Components[0].Removed = {engine::ecs::NULL_ENTITY};
	CHECK(send(unmark) == ApplyStatus::Ok);
	ByteWriter inactive;
	inactive.WriteBool(false);
	inactive.WriteString("");
	inactive.WriteString("");
	CHECK(
		send(Naming(
			"world.Replica", {engine::ecs::NULL_ENTITY}, {inactive.Bytes().begin(), inactive.Bytes().end()}
		)) == ApplyStatus::Ok
	);
	REQUIRE(pair.Client.Resource<engine::world::Replica>() != nullptr);
	CHECK(pair.Client.Resource<engine::world::Replica>()->Active);

	// One handle near the end of the range is every page below it.
	const size_t before = pair.Client.EntityCount();
	const auto create = [&](uint32_t index) {
		engine::replication::Structure structure;
		structure.Tick = ++tick;
		structure.Created = {Entity{(uint64_t{1} << 32) | index}};
		structure.Destroyed = {pair.Children[3]};
		return pair.Replica_.Receive(pair.Client, Encode(structure));
	};
	CHECK(create(engine::ecs::SparseSet::AUTHORITATIVE_INDICES - 1) == ApplyStatus::Malformed);
	CHECK(create(engine::ecs::SparseSet::PREDICTED_BASE + 5) == ApplyStatus::Malformed);
	CHECK(pair.Client.EntityCount() == before);
	CHECK(pair.Client.Alive(pair.Children[3]));
	CHECK(create(5000) == ApplyStatus::Ok);

	// A world of several shards has handles in many blocks, and the last of one is
	// legal. The last of all of them would be 40 GiB of pages.
	REQUIRE(pair.Client.SplitHandles(0));
	engine::replication::Structure ends;
	engine::replication::Structure starts;
	for (uint32_t block = 1; block < engine::ecs::SparseSet::BLOCKS; block++) {
		const uint32_t start = block * engine::ecs::SparseSet::BLOCK_INDICES;
		starts.Created.push_back(Entity{(uint64_t{1} << 32) | start});
		ends.Created.push_back(
			Entity{(uint64_t{1} << 32) | (start + engine::ecs::SparseSet::BLOCK_INDICES - 1)}
		);
	}
	const auto alive = [&](const engine::replication::Structure &structure) {
		size_t count = 0;
		for (const Entity entity : structure.Created)
			count += pair.Client.Alive(entity) ? 1 : 0;
		return count;
	};
	ends.Tick = ++tick;
	CHECK(pair.Replica_.Receive(pair.Client, Encode(ends)) == ApplyStatus::Malformed);
	CHECK(alive(ends) == 0);
	starts.Tick = ++tick;
	CHECK(pair.Replica_.Receive(pair.Client, Encode(starts)) == ApplyStatus::Ok);
	CHECK(alive(starts) == starts.Created.size());

	// A total is what the client allocates, whatever the chunk holds.
	engine::replication::SnapshotChunk chunk;
	chunk.Tick = chunk.Revision = tick + 10;
	chunk.TotalBytes = std::numeric_limits<uint32_t>::max();
	chunk.Bytes = {std::byte{1}};
	CHECK(pair.Replica_.Receive(pair.Client, Encode(chunk)) == ApplyStatus::Malformed);
	CHECK(pair.Replica_.SnapshotOutstanding() == 0);
}

TEST_CASE("damaged messages from either side are refused or harmless", "[replication][hostile][fuzz]") {
	Pair pair;
	REQUIRE(pair.Replica_.Joined());
	const Entity mine = pair.Children[0];
	const Entity theirs = pair.Children[1];

	// --- what the server says, damaged on the way to a client ---
	const auto declared = Components::Find(Name("hostile_test.Declared"));
	engine::ecs::AttributeValue value;
	value.Type = engine::ecs::PropertyType::NumberSequence;
	value.NumberSequence = engine::core::NumberSequence{0.0f, 1.0f};
	engine::ecs::SetAttribute(pair.Server, theirs, Name("Ramp"), value);
	const auto &layout = Components::Describe(declared);
	alignas(std::max_align_t) std::array<std::byte, 1024> row{};
	REQUIRE(layout.Size <= row.size());
	layout.DefaultConstruct(row.data(), 1);
	pair.Server.SetComponent(theirs, declared, row.data());
	layout.Destruct(row.data(), 1);
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	std::vector<std::vector<std::byte>> heard;
	for (int round = 0; round < 6; round++) {
		pair.Server.Set(theirs, Spot{static_cast<float>(round) + 10.0f});
		const Entity born = pair.Server.CreateInstance(instance, "Born");
		pair.Server.SetParent(born, pair.Root);
		if (round > 2) pair.Server.DestroyInstance(pair.Server.FindFirstChild(pair.Root, "Born"));
		for (auto &message : pair.Tick())
			heard.push_back(std::move(message));
	}
	// The join itself, whole blobs and all.
	{
		Pair joining;
		Replica fresh;
		Authority second;
		second.Replicate(Name("hostile_test.Spot"));
		second.Replicate(Name("ecs.Hierarchy"));
		const ClientId client = second.Admit();
		for (uint64_t tick = 1; tick < 4; tick++) {
			second.Publish(joining.Server, tick);
			for (const auto &message : second.Outgoing(client))
				heard.emplace_back(message.begin(), message.end());
		}
	}
	REQUIRE(heard.size() > 6);

	ByteWriter world;
	REQUIRE(pair.Client.Save(world));
	uint32_t seed = 0;
	size_t applied = 0;
	for (const auto &message : heard) {
		CAPTURE(seed);
		// One client takes every damaged form of one message, so what an early
		// one left behind is what a later one lands on.
		Store client("hostile_target");
		ByteReader saved(world.Bytes());
		REQUIRE(client.Load(saved));
		Replica replica = pair.Replica_;
		Mutate(message, seed++, 60, [&](const std::vector<std::byte> &damaged) {
			applied += replica.Receive(client, damaged) == ApplyStatus::Ok;
		});
		(void)WalkTree(client);
	}
	CHECK(applied > 0);

	// --- what a client says, damaged on the way to the server ---
	pair.Authority_.SetOwnership([mine](ClientId, Entity entity, const Store &) { return entity == mine; });
	const float held = pair.Server.Get<Spot>(theirs)->X;
	const auto submission = Naming("hostile_test.Spot", {theirs, mine}, [] {
		auto bytes = SpotBytes(1.0f);
		const auto second = SpotBytes(2.0f);
		bytes.insert(bytes.end(), second.begin(), second.end());
		return bytes;
	}());
	const size_t names = Name::Count();
	for (const auto &message :
		 {Encode(submission),
		  pair.Replica_.Acknowledge(),
		  Encode(engine::replication::Input{.Tick = 3, .Bytes = std::vector<std::byte>(24)}),
		  Encode(engine::replication::Disputed{.Tick = pair.Now, .Groups = {1, 2, 3}})}) {
		Mutate(message, seed++, 400, [&](const std::vector<std::byte> &damaged) {
			(void)pair.Authority_.Receive(pair.Handle, damaged);
			(void)pair.Authority_.ApplySubmitted(pair.Handle, pair.Server);
			pair.Authority_.ClearInputs(pair.Handle);
		});
		(void)pair.Tick(false);
	}
	CHECK(Name::Count() == names);
	CHECK(pair.Server.Get<Spot>(theirs)->X == held);
	CHECK(pair.Server.Alive(theirs));
	CHECK(pair.Server.ParentOf(theirs) == pair.Root);
}
