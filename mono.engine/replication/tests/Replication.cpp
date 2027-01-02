// A server, a client, and the world going from one to the other.
//
// No transport here on purpose. `Authority` produces messages and `Replica`
// consumes them, so the whole of replication can be driven by handing byte
// vectors from one to the other - which is what lets these cases run in
// microseconds and what makes a lost or reordered message something a test
// *states* rather than something it waits for.

#include "Noise.hpp"

#include <engine/core/Random.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/Packet.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Prediction.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.stream")
TEST_TIER("fast")

using engine::core::Name;
using engine::core::Random;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::replication::ApplyStatus;
using engine::replication::Authority;
using engine::replication::AuthoritySettings;
using engine::replication::ChangeDetection;
using engine::replication::ClientId;
using engine::replication::Prediction;
using engine::replication::Replica;

namespace replication_test {
	struct Spot {
		float X = 0.0f;
		float Y = 0.0f;
	};
	struct Tag {};
	struct SnapshotPayload {
		std::string Bytes = replication_test::NoisyText(8192, 'a');
	};
	void WriteSnapshotPayload(engine::core::ByteWriter &writer, const void *source, size_t count) {
		const auto *rows = static_cast<const SnapshotPayload *>(source);
		for (size_t index = 0; index < count; ++index)
			writer.WriteString(rows[index].Bytes);
	}
	void ReadSnapshotPayload(engine::core::ByteReader &reader, void *destination, size_t count) {
		auto *rows = static_cast<SnapshotPayload *>(destination);
		for (size_t index = 0; index < count; ++index)
			rows[index].Bytes = reader.ReadString();
	}
	// A payload that names its content revision, as EditableMesh does.
	struct RevisedPayload {
		std::string Bytes = "initial";
		uint64_t Revision = 0;
	};
	void WriteRevisedPayload(engine::core::ByteWriter &writer, const void *source, size_t count) {
		const auto *rows = static_cast<const RevisedPayload *>(source);
		for (size_t index = 0; index < count; ++index) {
			writer.WriteString(rows[index].Bytes);
			writer.WriteUInt64(rows[index].Revision);
		}
	}
	void ReadRevisedPayload(engine::core::ByteReader &reader, void *destination, size_t count) {
		auto *rows = static_cast<RevisedPayload *>(destination);
		for (size_t index = 0; index < count; ++index) {
			rows[index].Bytes = reader.ReadString();
			rows[index].Revision = reader.ReadUInt64();
		}
	}
	uint64_t RevisedPayloadRevision(const void *value) {
		return static_cast<const RevisedPayload *>(value)->Revision;
	}
	// A long value that counts the words its writer was asked for, as a mesh is
	// written vertex by vertex.
	struct LongPayload {
		uint32_t Value = 0;
	};
	constexpr size_t LONG_WORDS = 20000;
	size_t LongWritten = 0;
	void WriteLongPayload(engine::core::ByteWriter &writer, const void *source, size_t count) {
		const auto *rows = static_cast<const LongPayload *>(source);
		for (size_t word = 0; word < count * LONG_WORDS; ++word) {
			LongWritten++;
			writer.WriteUInt32(rows[word / LONG_WORDS].Value + static_cast<uint32_t>(word));
		}
	}
	void ReadLongPayload(engine::core::ByteReader &reader, void *destination, size_t count) {
		auto *rows = static_cast<LongPayload *>(destination);
		for (size_t word = 0; word < count * LONG_WORDS; ++word) {
			const uint32_t value = reader.ReadUInt32();
			if (word % LONG_WORDS == 0) rows[word / LONG_WORDS].Value = value;
		}
	}
	struct CountedResource {
		uint32_t Value = 0;
	};
	size_t ResourceWrites = 0;
	void WriteCountedResource(engine::core::ByteWriter &writer, const void *source, size_t count) {
		ResourceWrites += count;
		const auto *rows = static_cast<const CountedResource *>(source);
		for (size_t row = 0; row < count; ++row)
			writer.WriteUInt32(rows[row].Value);
	}
	void ReadCountedResource(engine::core::ByteReader &reader, void *destination, size_t count) {
		auto *rows = static_cast<CountedResource *>(destination);
		for (size_t row = 0; row < count; ++row)
			rows[row].Value = reader.ReadUInt32();
	}
	struct Secret {
		int Value = 0;
	};
	struct Marked {
		uint8_t Value = 0;
	};

	// Registered once for the binary. Component ids are process-wide and a
	// second registration of one type under one name is what `Components`
	// aborts on.
	void RegisterTypes() {
		static bool once = [] {
			engine::ecs::Components::Register<Spot>("replication_test.Spot");
			engine::ecs::Components::Register<Tag>("replication_test.Tag");
			engine::ecs::Components::Register<SnapshotPayload>(
				"replication_test.SnapshotPayload", WriteSnapshotPayload, ReadSnapshotPayload
			);
			engine::ecs::Components::Register<LongPayload>(
				"replication_test.LongPayload", WriteLongPayload, ReadLongPayload
			);
			engine::ecs::Components::Register<CountedResource>(
				"replication_test.CountedResource", WriteCountedResource, ReadCountedResource
			);
			engine::ecs::Components::Register<RevisedPayload>(
				"replication_test.RevisedPayload",
				WriteRevisedPayload,
				ReadRevisedPayload,
				0,
				RevisedPayloadRevision
			);
			engine::ecs::Components::Register<Secret>("replication_test.Secret");
			engine::ecs::Components::Register<Marked>("replication_test.Marked");

			// `ecs.Hierarchy`, `ecs.InstanceName` and `ecs.InstanceClass` in one
			// call, and idempotent - which is why it replaces the hand-written
			// `Register<Hierarchy>` that used to stand here. Registering one of
			// the three by hand is how the other two get forgotten, which is the
			// same shape as the bug the cases below cover.
			engine::ecs::Classes::RegisterInstanceRoot();
			return true;
		}();
		(void)once;
	}

	// Two classes of this suite's own, so that "the class arrived" is a
	// statement about *which* class rather than about the only one there is.
	//
	// Their names are this suite's, because a class table is process-wide and a
	// stand-in under a real name is the collision `Defaults.cpp` already records
	// having made once.
	engine::ecs::ClassId HolderClass() {
		static const engine::ecs::ClassId id = engine::ecs::Classes::Register(
			"ReplicationTestHolder", engine::ecs::Classes::RegisterInstanceRoot(), {}
		);
		return id;
	}

	engine::ecs::ClassId CarriedClass() {
		static const engine::ecs::ClassId id = engine::ecs::Classes::Register(
			"ReplicationTestCarried", engine::ecs::Classes::RegisterInstanceRoot(), {}
		);
		return id;
	}

	std::vector<std::byte> Bytes(std::string_view text) {
		std::vector<std::byte> payload(text.size());
		if (!text.empty()) {
			std::memcpy(payload.data(), text.data(), text.size());
		}
		return payload;
	}

	// A server and a client wired together, with the world on the server side.
	struct Pair {
		Pair() : Server("server"), Client("client") {
			RegisterTypes();
			Authority_.Replicate(Name("replication_test.Spot"));
			Server.Observe<Spot>();
		}

		// One tick: publish, deliver everything, acknowledge.
		//
		// `drop` decides which messages are lost, by index within the tick -
		// an unreliable transport is the normal case, not the exception.
		void Tick(const std::function<bool(size_t)> &drop = {}) {
			Now++;
			Authority_.Publish(Server, Now);

			size_t index = 0;
			for (const std::vector<std::byte> &message : Authority_.Outgoing(Handle)) {
				const bool lost = drop && drop(index++);
				if (!lost) {
					Replica_.Receive(Client, message);
				}
			}

			// The world's change bits are the delta source, so they are cleared
			// after publishing and not before - clearing first is how a tick's
			// worth of movement goes missing.
			Server.ClearChanges();

			const std::vector<std::byte> ack = Replica_.Acknowledge();
			if (!ack.empty()) {
				Authority_.Receive(Handle, ack);
			}
		}

		// Ticks until the client has joined, or gives up.
		bool Join(int limit = 64) {
			for (int attempt = 0; attempt < limit && !Replica_.Joined(); attempt++) {
				Tick();
			}
			return Replica_.Joined();
		}

		Store Server;
		Store Client;
		Authority Authority_;
		Replica Replica_;
		ClientId Handle = Authority_.Admit();
		uint64_t Now = 0;
	};
}

using namespace replication_test;

// What the host makes for a client while its join is held is in the first blob,
// not a delta behind it.
TEST_CASE("a join waits until its host is ready", "[replication]") {
	Pair pair;
	bool ready = false;
	pair.Authority_.SetJoinReady([&](ClientId, const Store &) { return ready; });
	pair.Server.Set(pair.Server.Create(), Spot{});
	CHECK_FALSE(pair.Join(8));
	const Entity own = pair.Server.Create();
	pair.Server.Set(own, Spot{3.0f, 4.0f});
	ready = true;
	for (int tick = 0; tick < 64 && !pair.Replica_.Joined(); tick++)
		pair.Tick();
	REQUIRE(pair.Replica_.Joined());
	CHECK(pair.Replica_.Stats().Deltas == 0);
	CHECK(pair.Client.Has<Spot>(own));
}

TEST_CASE("replica snapshots preserve the local simulation clock", "[replication][replica-clock]") {
	Pair pair;
	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{3.0f, 0.0f});
	for (int tick = 0; tick < 11; ++tick)
		pair.Client.AdvanceTick(0.25f);
	pair.Client.SetFrame(0.125f, 0.5f);
	const auto before = pair.Client.Time();
	REQUIRE(pair.Join());
	CHECK(pair.Client.Time().Tick == before.Tick);
	CHECK(pair.Client.Time().Elapsed == before.Elapsed);
	CHECK(pair.Client.Time().Delta == before.Delta);
	CHECK(pair.Client.Time().FrameDelta == before.FrameDelta);
	CHECK(pair.Client.Time().Alpha == before.Alpha);

	engine::core::ByteWriter snapshot;
	pair.Server.Save(snapshot);
	for (const auto stage :
		 {engine::replication::SnapshotStage::Preface, engine::replication::SnapshotStage::World}) {
		pair.Client.AdvanceTick(0.25f);
		const auto local = pair.Client.Time();
		engine::replication::SnapshotChunk chunk;
		chunk.Tick = ++pair.Now;
		chunk.Stage = stage;
		chunk.Bytes = engine::replication::PackSnapshot(snapshot.Bytes());
		chunk.TotalBytes = static_cast<uint32_t>(chunk.Bytes.size());
		engine::core::ByteWriter message;
		WriteMessage(message, chunk);
		REQUIRE(pair.Replica_.Receive(pair.Client, message.Bytes()) == ApplyStatus::Ok);
		CHECK(pair.Client.Time().Tick == local.Tick);
		CHECK(pair.Client.Time().Elapsed == local.Elapsed);
		CHECK(pair.Client.Time().Delta == local.Delta);
		CHECK(pair.Client.Time().FrameDelta == local.FrameDelta);
		CHECK(pair.Client.Time().Alpha == local.Alpha);
		CHECK(pair.Client.Get<Spot>(entity)->X == 3.0f);
	}
}

TEST_CASE("component changes survive a snapshot streamed across ticks", "[replication][snapshot-changes]") {
	const auto detection = GENERATE(ChangeDetection::Observed, ChangeDetection::Signature);
	CAPTURE(detection);
	bool oversize = false;
	bool delayedAcknowledgement = false;
	SECTION("initial world snapshot") {}
	SECTION("oversize component slice after acknowledgement") {
		oversize = true;
	}

	SECTION("oversize slice with an older value acknowledgement still in flight") {
		oversize = true;
		delayedAcknowledgement = true;
	}

	AuthoritySettings settings;
	settings.ChunkBytes = 512;
	settings.ChunksPerTick = 1;
	settings.ResnapshotAfterTicks = 4096;
	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"), detection);
	pair.Authority_.Replicate(Name("replication_test.SnapshotPayload"), ChangeDetection::Observed);
	pair.Server.Observe<SnapshotPayload>();
	const Entity tracked = pair.Server.Create();
	pair.Server.Set(tracked, Spot{1, 0});
	const Entity large = pair.Server.Create();
	pair.Server.Set(large, SnapshotPayload{});

	std::vector<std::byte> delayedAck;
	const auto publish = [&](bool acknowledge = true) {
		pair.Authority_.Publish(pair.Server, ++pair.Now);
		for (const auto &message : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, message) != ApplyStatus::Malformed);
		pair.Server.ClearChanges();
		const auto acknowledgement = pair.Replica_.Acknowledge();
		if (acknowledge && !acknowledgement.empty())
			REQUIRE(pair.Authority_.Receive(pair.Handle, acknowledgement));
	};

	if (oversize) {
		REQUIRE(pair.Join());
		pair.Tick();
		REQUIRE(pair.Client.Get<Spot>(tracked));
		REQUIRE(pair.Client.Get<Spot>(tracked)->X == 1);
		pair.Server.GetMutable<SnapshotPayload>(large)->Bytes[0] = 'b';
		if (delayedAcknowledgement) pair.Server.Set(tracked, Spot{2, 0});
		// The first delta queues the oversized row; the next publish starts its slice.
		publish(!delayedAcknowledgement);
		if (delayedAcknowledgement) {
			REQUIRE(pair.Client.Get<Spot>(tracked)->X == 2);
			delayedAck = pair.Replica_.Acknowledge();
			REQUIRE_FALSE(delayedAck.empty());
		}
	}
	publish(!delayedAcknowledgement);
	REQUIRE(pair.Authority_.StatusOf(pair.Handle).SnapshotRemaining > settings.ChunkBytes * 2);
	pair.Server.Set(tracked, Spot{0, 0});
	publish(!delayedAcknowledgement);
	REQUIRE(pair.Authority_.StatusOf(pair.Handle).SnapshotRemaining > settings.ChunkBytes);
	if (delayedAcknowledgement) {
		// This acknowledges the delivered value 2, never the newer unsent value 0.
		REQUIRE(pair.Authority_.Receive(pair.Handle, delayedAck));
		REQUIRE(pair.Client.Get<Spot>(tracked)->X == 2);
	}
	// No further write can hide the lost transition by generating another dirty row.
	pair.Tick();
	for (int tick = 0; tick < 64 && pair.Authority_.StatusOf(pair.Handle).SnapshotRemaining != 0; ++tick)
		pair.Tick();
	REQUIRE(pair.Authority_.StatusOf(pair.Handle).SnapshotRemaining == 0);
	REQUIRE(pair.Replica_.Joined());
	for (int tick = 0; tick < 4; ++tick)
		pair.Tick();
	REQUIRE(pair.Client.Get<Spot>(tracked));
	CHECK(pair.Client.Get<Spot>(tracked)->X == 0);
	REQUIRE(pair.Client.Get<SnapshotPayload>(large));
	CHECK(pair.Client.Get<SnapshotPayload>(large)->Bytes[0] == (oversize ? 'b' : 'a'));
	CHECK(pair.Authority_.Stats().Resnapshots == 0);
}

TEST_CASE(
	"oversized child snapshots preserve their surrounding instance tree", "[replication][oversize-parent]"
) {
	bool moveParent = false;
	bool includeParent = false;
	SECTION("unchanged parent") {}
	SECTION("changed parent") {
		moveParent = true;
	}
	SECTION("parent and child are both oversized") {
		includeParent = true;
	}
	AuthoritySettings settings;
	settings.ChunkBytes = 512;
	settings.ChunksPerTick = 1;
	settings.ResnapshotAfterTicks = 4096;
	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	for (const auto name :
		 {"ecs.Hierarchy", "ecs.InstanceName", "ecs.InstanceClass", "replication_test.SnapshotPayload"})
		pair.Authority_.Replicate(Name(name), ChangeDetection::Observed);
	const auto parent = pair.Server.CreateInstance(HolderClass(), "PlayerScripts");
	const auto target = pair.Server.CreateInstance(HolderClass(), "OtherScripts");
	const auto before = pair.Server.CreateInstance(CarriedClass(), "Before");
	const auto source = pair.Server.CreateInstance(CarriedClass(), "LargeProgram");
	const auto after = pair.Server.CreateInstance(CarriedClass(), "After");
	REQUIRE(pair.Server.SetParent(before, parent));
	REQUIRE(pair.Server.SetParent(source, parent));
	REQUIRE(pair.Server.SetParent(after, parent));
	pair.Server.Set(source, SnapshotPayload{});
	if (includeParent) pair.Server.Set(parent, SnapshotPayload{});
	REQUIRE(pair.Join(128));
	for (int tick = 0; tick < 4; ++tick)
		pair.Tick();
	REQUIRE(pair.Client.ParentOf(source) == parent);
	const auto local = pair.Client.CreatePredictedInstance(CarriedClass(), "LocalGui");
	REQUIRE(local != Entity{});
	REQUIRE(pair.Client.SetParent(local, parent));
	pair.Server.GetMutable<SnapshotPayload>(source)->Bytes[0] = 'b';
	if (includeParent) pair.Server.GetMutable<SnapshotPayload>(parent)->Bytes[0] = 'b';
	if (moveParent) REQUIRE(pair.Server.SetParent(source, target));
	const auto oversizedBefore = pair.Authority_.Stats().Oversized;
	for (int tick = 0; tick < 100; ++tick)
		pair.Tick();
	REQUIRE(pair.Authority_.Stats().Oversized > oversizedBefore);
	REQUIRE(pair.Client.Get<SnapshotPayload>(source) != nullptr);
	CHECK(pair.Client.Get<SnapshotPayload>(source)->Bytes[0] == 'b');
	CHECK(pair.Client.ParentOf(source) == (moveParent ? target : parent));
	CHECK(pair.Client.ParentOf(before) == parent);
	CHECK(pair.Client.ParentOf(after) == parent);
	CHECK(pair.Client.ParentOf(local) == parent);
	std::vector<Entity> children;
	pair.Client.EachChild(parent, [&](Entity child) { children.push_back(child); });
	const std::vector<Entity> expected = moveParent ? std::vector<Entity>{before, after, local}
													: std::vector<Entity>{before, source, after, local};
	CHECK(children == expected);
	if (moveParent) CHECK(pair.Client.FindFirstChild(target, "LargeProgram") == source);
}

TEST_CASE("a value too long for a message is written once, for the message it goes in", "[replication]") {
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.LongPayload"), ChangeDetection::Observed);
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, LongPayload{1});
	REQUIRE(pair.Join(400));
	for (int tick = 0; tick < 4; ++tick)
		pair.Tick();

	LongWritten = 0;
	pair.Server.Set(entity, LongPayload{2});
	for (int tick = 0; tick < 200 && pair.Client.Get<LongPayload>(entity)->Value != 2; ++tick)
		pair.Tick();
	REQUIRE(pair.Client.Get<LongPayload>(entity)->Value == 2);
	// Finding out that it is too long takes no more of it than a message holds.
	CHECK(LongWritten >= LONG_WORDS);
	CHECK(LongWritten < LONG_WORDS + engine::net::Packet::MAXIMUM_MESSAGE_BYTES);
}

// --- joining -----------------------------------------------------------------

TEST_CASE("a client joins by full snapshot and sees the world", "[replication]") {
	Pair pair;

	std::vector<Entity> entities;
	for (int index = 0; index < 24; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		entities.push_back(entity);
	}

	REQUIRE(pair.Join());
	REQUIRE(pair.Replica_.Stats().Snapshots == 1);

	// The same entities, by the same handles - which only holds because the
	// snapshot reproduces the directory exactly, index and generation alike.
	for (int index = 0; index < 24; index++) {
		const Entity entity = entities[static_cast<size_t>(index)];
		REQUIRE(pair.Client.Alive(entity));
		REQUIRE(pair.Client.Get<Spot>(entity) != nullptr);
		REQUIRE(pair.Client.Get<Spot>(entity)->X == static_cast<float>(index));
	}
}

TEST_CASE("independent worlds publish through one signing batch", "[replication]") {
	Pair first;
	Pair second;
	const Entity firstEntity = first.Server.Create();
	const Entity secondEntity = second.Server.Create();
	first.Server.Set<Spot>(firstEntity, Spot{1.0f, 2.0f});
	second.Server.Set<Spot>(secondEntity, Spot{3.0f, 4.0f});

	std::array<Authority::PublishRequest, 2> requests{
		Authority::PublishRequest{first.Authority_, first.Server, ++first.Now},
		Authority::PublishRequest{second.Authority_, second.Server, ++second.Now},
	};
	CHECK(Authority::PublishMany(requests) == 2);

	for (const std::vector<std::byte> &message : first.Authority_.Outgoing(first.Handle)) {
		first.Replica_.Receive(first.Client, message);
	}
	for (const std::vector<std::byte> &message : second.Authority_.Outgoing(second.Handle)) {
		second.Replica_.Receive(second.Client, message);
	}

	REQUIRE(first.Client.Get<Spot>(firstEntity) != nullptr);
	REQUIRE(second.Client.Get<Spot>(secondEntity) != nullptr);
	CHECK(first.Client.Get<Spot>(firstEntity)->X == 1.0f);
	CHECK(second.Client.Get<Spot>(secondEntity)->X == 3.0f);
}

TEST_CASE("a big world joins over several ticks rather than one", "[replication]") {
	// A ten-megabyte world sent in one tick is ten megabytes into a link sized
	// for a few kilobytes. Spreading the join costs the joiner a moment and
	// costs everybody else nothing.
	AuthoritySettings settings;
	settings.ChunkBytes = 256;
	settings.ChunksPerTick = 2;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));

	for (int index = 0; index < 400; index++) {
		pair.Server.Set<Spot>(pair.Server.Create(), Spot{static_cast<float>(index), 0.0f});
	}

	pair.Tick();
	REQUIRE_FALSE(pair.Replica_.Joined());
	REQUIRE(pair.Replica_.SnapshotOutstanding() > 0);

	REQUIRE(pair.Join(512));
	REQUIRE(pair.Replica_.SnapshotOutstanding() == 0);
}

TEST_CASE("what a host puts in front of the world arrives in front of it", "[replication]") {
	// **`D00122`: a score orders a stream and a join is a byte cursor.** The
	// entities a host wants seen first were ranked ahead of everything for the
	// life of the connection and it changed nothing about the one moment that
	// matters - a client's first view of a world is one `ecs::Store::Save`
	// chunked across ticks in whatever order the store wrote its archetypes.
	//
	// What is asserted is *before* and not *eventually*: at the tick the
	// preface landed, the client holds it and holds nothing else. A case that
	// only proved it arrives passes against the code this exists to change.
	//
	// Spelled with this suite's own components rather than `scene`'s, because
	// `replication` does not link `scene` and must not - `Marked` stands in for
	// "under `ReplicatedFirst`", and the predicate reaching across that boundary
	// is exactly how the real one does it.
	AuthoritySettings settings;
	settings.ChunkBytes = 256;
	settings.ChunksPerTick = 1;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));
	pair.Authority_.Replicate(Name("replication_test.Marked"));
	pair.Authority_.SetPreface([](Entity entity, const Store &store) {
		return store.Get<Marked>(entity) != nullptr;
	});

	const Entity screen = pair.Server.Create();
	pair.Server.Set<Spot>(screen, Spot{-1.0f, -1.0f});
	pair.Server.Set<Marked>(screen, Marked{1});

	// A world large enough that its own snapshot takes many ticks at a chunk a
	// tick. Without that there is no window to be first in.
	for (int index = 0; index < 400; index++) {
		pair.Server.Set<Spot>(pair.Server.Create(), Spot{static_cast<float>(index), 0.0f});
	}

	int prefacedAt = -1;
	bool joinedThen = true;
	bool screenThen = false;
	size_t rowsThen = 0;

	for (int tick = 0; tick < 1024 && !pair.Replica_.Joined(); tick++) {
		pair.Tick();
		if (prefacedAt >= 0 || !pair.Replica_.Prefaced()) {
			continue;
		}

		prefacedAt = tick;
		joinedThen = pair.Replica_.Joined();
		screenThen = pair.Client.Get<Spot>(screen) != nullptr;
		rowsThen = pair.Client.CountMatching<Spot>();
	}

	REQUIRE(prefacedAt >= 0);
	INFO("the preface landed on tick " << prefacedAt << " with " << rowsThen << " rows in the replica");

	CHECK(screenThen);
	CHECK_FALSE(joinedThen);

	// The whole of the claim: one row, and it is the one that was put in front.
	CHECK(rowsThen == 1);

	// And the world blob that follows is still the complete picture, so its
	// authoritative sweep must not take the preface's rows back out.
	REQUIRE(pair.Replica_.Joined());
	CHECK(pair.Client.CountMatching<Spot>() == 401);
	CHECK(pair.Client.Get<Marked>(screen) != nullptr);
	CHECK(pair.Replica_.Stats().Prefaces == 1);
	CHECK(pair.Replica_.Stats().Snapshots == 1);
}

TEST_CASE("a joining client sees the entities nearest it before the whole world lands", "[replication]") {
	AuthoritySettings settings;
	settings.ChunkBytes = 256;
	settings.ChunksPerTick = 1;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));
	// Distance from the origin along X stands in for distance from the player.
	pair.Authority_.SetJoinNearness(
		[](ClientId, Entity entity, const Store &store) {
			const auto *spot = store.Get<Spot>(entity);
			return spot != nullptr ? std::abs(spot->X) : std::numeric_limits<float>::infinity();
		},
		8
	);

	// Created far to near, so storage order is the opposite of what should
	// arrive first.
	std::vector<Entity> spots;
	for (int index = 399; index >= 0; index--) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		spots.push_back(entity);
	}

	bool joinedThen = true;
	size_t rowsThen = 0;
	bool nearThen = false;
	bool farThen = true;
	for (int tick = 0; tick < 2048 && !pair.Replica_.Joined(); tick++) {
		pair.Tick();
		if (!pair.Replica_.Prefaced() || rowsThen != 0) continue;
		joinedThen = pair.Replica_.Joined();
		rowsThen = pair.Client.CountMatching<Spot>();
		nearThen = true;
		for (size_t at = spots.size() - 8; at < spots.size(); at++)
			nearThen = nearThen && pair.Client.Get<Spot>(spots[at]) != nullptr;
		farThen = pair.Client.Get<Spot>(spots.front()) != nullptr;
	}

	CHECK_FALSE(joinedThen);
	CHECK(rowsThen == 8);
	CHECK(nearThen);
	CHECK_FALSE(farThen);
	REQUIRE(pair.Replica_.Joined());
	CHECK(pair.Client.CountMatching<Spot>() == 400);
}

TEST_CASE("the preface is observable when a poll drains both blobs at once", "[replication]") {
	// **The defect that made `server.replication`'s version of the case above a
	// coin toss.** A poll is not a moment. `Connector::Poll` drains the socket
	// and applies every message that was waiting in it, so on a machine with no
	// spare core a client that sleeps 4 ms between polls wakes to several ticks'
	// worth of datagrams and applies the preface and the world behind it in one
	// call. Everything outside that call then sees a replica that has already
	// joined, and the window a loading screen lives in never existed as far as
	// any caller could tell. Measured at six failures in six under a saturating
	// build and none on an idle one.
	//
	// Reproduced here by holding the stream back and applying half a second of
	// it in one go, which is what a socket buffer does for free.
	// `Replica::OnPreface` runs inside the apply, so it sees the same window
	// whether the caller polls every tick or once a second.
	AuthoritySettings settings;
	settings.ChunkBytes = 512;
	settings.ChunksPerTick = 1;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));
	pair.Authority_.Replicate(Name("replication_test.Marked"));
	pair.Authority_.SetPreface([](Entity entity, const Store &store) {
		return store.Get<Marked>(entity) != nullptr;
	});

	const Entity screen = pair.Server.Create();
	pair.Server.Set<Spot>(screen, Spot{-1.0f, -1.0f});
	pair.Server.Set<Marked>(screen, Marked{1});

	for (int index = 0; index < 400; index++) {
		pair.Server.Set<Spot>(pair.Server.Create(), Spot{static_cast<float>(index), 0.0f});
	}

	int prefaces = 0;
	bool joinedInside = true;
	bool screenInside = false;
	size_t rowsInside = 0;
	pair.Replica_.OnPreface([&](Store &world) {
		prefaces++;
		joinedInside = pair.Replica_.Joined();
		screenInside = world.Get<Spot>(screen) != nullptr;
		rowsInside = world.CountMatching<Spot>();
	});

	// What a caller polling between drains would have seen, kept running beside
	// the hook so the difference between them is measured here rather than
	// asserted in a comment.
	bool seenBetweenPolls = false;

	std::vector<std::vector<std::byte>> waiting;
	for (int tick = 0; tick < 1024 && !pair.Replica_.Joined(); tick++) {
		pair.Now++;
		pair.Authority_.Publish(pair.Server, pair.Now);
		for (const std::vector<std::byte> &message : pair.Authority_.Outgoing(pair.Handle)) {
			waiting.push_back(message);
		}
		pair.Server.ClearChanges();

		// **One drain per thirty-two ticks, which is half a second at 60 Hz.**
		// The number has to be larger than the join is long or the drain lands
		// mid-world and the window is visible again for an uninteresting
		// reason - the point being reproduced is a client that was away for
		// the whole of it, which is what a 4 ms poll on a saturated machine
		// amounts to.
		if (tick % 32 != 31) {
			continue;
		}

		for (const std::vector<std::byte> &message : waiting) {
			pair.Replica_.Receive(pair.Client, message);
		}
		waiting.clear();

		const std::vector<std::byte> ack = pair.Replica_.Acknowledge();
		if (!ack.empty()) {
			pair.Authority_.Receive(pair.Handle, ack);
		}

		seenBetweenPolls = seenBetweenPolls || (pair.Replica_.Prefaced() && !pair.Replica_.Joined());
	}

	REQUIRE(pair.Replica_.Joined());

	// **The hook saw it**, once, with the screen present and the world absent.
	REQUIRE(prefaces == 1);
	CHECK_FALSE(joinedInside);
	CHECK(screenInside);
	CHECK(rowsInside == 1);

	// **And nothing outside the apply did**, which is the whole reason the hook
	// exists rather than a flag somebody checks after polling. If this ever
	// starts passing, the batching above has stopped reproducing what a loaded
	// machine does and the case is no longer about anything.
	CHECK_FALSE(seenBetweenPolls);

	// The world behind the preface still arrived whole and did not sweep the
	// preface's row back out.
	CHECK(pair.Client.CountMatching<Spot>() == 401);
	CHECK(pair.Client.Get<Marked>(screen) != nullptr);
	CHECK(pair.Replica_.Stats().Prefaces == 1);
	CHECK(pair.Replica_.Stats().Snapshots == 1);
}

TEST_CASE("a host that declares no preface joins in one blob", "[replication]") {
	// The default has to stay exactly what it was: one snapshot, one cursor, no
	// window. A preface nobody asked for would be a second blob's worth of
	// latency on every join in the engine.
	Pair pair;
	for (int index = 0; index < 24; index++) {
		pair.Server.Set<Spot>(pair.Server.Create(), Spot{static_cast<float>(index), 0.0f});
	}

	REQUIRE(pair.Join());
	CHECK_FALSE(pair.Replica_.Prefaced());
	CHECK(pair.Replica_.Stats().Prefaces == 0);
	CHECK(pair.Replica_.Stats().Snapshots == 1);
}

TEST_CASE("a re-snapshotted client is not emptied by the preface", "[replication]") {
	// **The failure that swapping the two apply modes would produce, and it is
	// invisible from the preface alone.** A preface is a slice of a world, so a
	// receiver applying it authoritatively sweeps everything it does not
	// mention - which on a join is nothing and on a *re-snapshot* is the entire
	// world this client already holds.
	AuthoritySettings settings;
	settings.ResnapshotAfterTicks = 4;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));
	pair.Authority_.Replicate(Name("replication_test.Marked"));
	pair.Authority_.SetPreface([](Entity entity, const Store &store) {
		return store.Get<Marked>(entity) != nullptr;
	});

	const Entity screen = pair.Server.Create();
	pair.Server.Set<Spot>(screen, Spot{-1.0f, -1.0f});
	pair.Server.Set<Marked>(screen, Marked{1});

	std::vector<Entity> world;
	for (int index = 0; index < 12; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		world.push_back(entity);
	}

	REQUIRE(pair.Join());
	REQUIRE(pair.Client.CountMatching<Spot>() == 13);

	// Every acknowledgement dropped, which is what "this client cannot be
	// caught up by deltas" looks like from the server's side.
	for (int tick = 0; tick < 40 && pair.Replica_.Stats().Snapshots < 2; tick++) {
		for (const Entity entity : world) {
			pair.Server.GetMutable<Spot>(entity)->Y += 1.0f;
		}

		pair.Now++;
		pair.Authority_.Publish(pair.Server, pair.Now);
		for (const std::vector<std::byte> &message : pair.Authority_.Outgoing(pair.Handle)) {
			pair.Replica_.Receive(pair.Client, message);
		}
		pair.Server.ClearChanges();

		// Nothing goes back, so the server sees a client that has stopped
		// applying and re-snapshots it.
		CHECK(pair.Client.CountMatching<Spot>() == 13);
	}

	REQUIRE(pair.Replica_.Stats().Snapshots == 2);
	REQUIRE(pair.Replica_.Stats().Prefaces == 2);
	CHECK(pair.Client.CountMatching<Spot>() == 13);
	CHECK(pair.Client.Get<Marked>(screen) != nullptr);
}

TEST_CASE("a tagged entity stops paying for a row the receiver derives", "[replication]") {
	// **`D00115`: the filter was per component and a character needed it per
	// row.** Five of a character's six parts have their frame derived from the
	// root by `scene::PoseCharacters` on whichever machine draws, so the frames
	// that crossed for them were overwritten the moment they landed - five
	// ten-byte quantised `CFrame`s per character per tick against roughly ten
	// for the root alone.
	//
	// Spelled here with the suite's own components rather than with `scene`'s,
	// because `replication` does not link `scene` and must not: the tag reaches
	// the authority as a *string*, which is the whole reason this works across
	// the tier boundary. `Marked` stands in for `scene.CharacterLimb`.
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Marked"));
	pair.Authority_.SuppressWhenTagged(Name("replication_test.Spot"), Name("replication_test.Marked"));

	const Entity root = pair.Server.Create();
	pair.Server.Set<Spot>(root, Spot{1.0f, 0.0f});

	const Entity limb = pair.Server.Create();
	pair.Server.Set<Spot>(limb, Spot{2.0f, 0.0f});
	pair.Server.Set<Marked>(limb, Marked{1});

	REQUIRE(pair.Join());

	// **The baseline carries one copy, and that is deliberate.** A client just
	// admitted holds the limb where the server last put it, so its first frame
	// is right before any derivation has run. Only the per-tick repeat stops.
	REQUIRE(pair.Client.Get<Spot>(limb) != nullptr);
	CHECK(pair.Client.Get<Spot>(limb)->X == 2.0f);

	// And the tag itself still crosses - it is what carries a limb's rest
	// offset, and filtering it would be the mistake `D00115` warned against.
	CHECK(pair.Client.Get<Marked>(limb) != nullptr);

	// Now move both. The untagged row is the control: without it a test that
	// asserted only the skip would also pass if replication had stopped
	// entirely.
	pair.Server.GetMutable<Spot>(root)->X = 11.0f;
	pair.Server.GetMutable<Spot>(limb)->X = 22.0f;

	for (int beat = 0; beat < 4; beat++) {
		pair.Tick();
	}

	INFO("the unsuppressed row is the control and must still arrive");
	CHECK(pair.Client.Get<Spot>(root)->X == 11.0f);

	INFO("the suppressed row must still hold what the baseline gave it");
	CHECK(pair.Client.Get<Spot>(limb)->X == 2.0f);
	pair.Server.Remove<Spot>(limb);
	pair.Tick();
	REQUIRE(pair.Client.Get<Spot>(limb));
	CHECK(pair.Client.Get<Spot>(limb)->X == 2.0f);
}

TEST_CASE("any of a component's tags stops its deltas, observed or signed", "[replication]") {
	// `scene.Transform` is derived on the far side for a limb and for each
	// deform drawable, which are different tags. `Marked` and `Tag` stand in
	// for two of them; the untagged row is the control.
	const auto detection = GENERATE(ChangeDetection::Observed, ChangeDetection::Signature);
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Spot"), detection);
	pair.Authority_.Replicate(Name("replication_test.Marked"));
	pair.Authority_.Replicate(Name("replication_test.Tag"));
	pair.Authority_.SuppressWhenTagged(Name("replication_test.Spot"), Name("replication_test.Marked"));
	pair.Authority_.SuppressWhenTagged(Name("replication_test.Spot"), Name("replication_test.Tag"));

	const Entity plain = pair.Server.Create();
	pair.Server.Set(plain, Spot{1, 0});
	const Entity limb = pair.Server.Create();
	pair.Server.Set(limb, Spot{2, 0});
	pair.Server.Set(limb, Marked{1});
	const Entity drawn = pair.Server.Create();
	pair.Server.Set(drawn, Spot{3, 0});
	pair.Server.Set(drawn, Tag{});
	REQUIRE(pair.Join());

	pair.Server.GetMutable<Spot>(plain)->X = 11;
	pair.Server.GetMutable<Spot>(limb)->X = 22;
	pair.Server.GetMutable<Spot>(drawn)->X = 33;
	for (int beat = 0; beat < 4; beat++)
		pair.Tick();
	CHECK(pair.Client.Get<Spot>(plain)->X == 11);
	CHECK(pair.Client.Get<Spot>(limb)->X == 2);
	CHECK(pair.Client.Get<Spot>(drawn)->X == 3);

	// An invalid name clears every tag, and the rows cross again.
	pair.Authority_.SuppressWhenTagged(Name("replication_test.Spot"), Name());
	pair.Server.GetMutable<Spot>(limb)->X = 23;
	pair.Server.GetMutable<Spot>(drawn)->X = 34;
	for (int beat = 0; beat < 4; beat++)
		pair.Tick();
	CHECK(pair.Client.Get<Spot>(limb)->X == 23);
	CHECK(pair.Client.Get<Spot>(drawn)->X == 34);
}

TEST_CASE("an entity with no replicated component is not in the snapshot", "[replication]") {
	// **A row with nothing in it still says how many entities the world holds.**
	// Interest filters entities and `Replicate` filters components, and the
	// entity that passed the first and had nothing left after the second used to
	// cross as a bare row - no data, and a count of a world the client was never
	// told it could see.
	//
	// Counted rather than inspected: what is being asserted is the *number* of
	// rows, because the number is the thing that leaked.
	Pair pair;

	std::vector<Entity> shown;
	for (int index = 0; index < 6; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		shown.push_back(entity);
	}

	// Twelve with nothing replicated on them at all, and six carrying only a
	// component nobody opted in to. Both are entities a client may not know
	// about, and neither has a value to send.
	for (int index = 0; index < 12; index++) {
		pair.Server.Create();
	}
	for (int index = 0; index < 6; index++) {
		pair.Server.Set<Secret>(pair.Server.Create(), Secret{index});
	}

	REQUIRE(pair.Join());

	size_t rows = 0;
	pair.Client.EachEntity([&rows](Entity) { rows++; });
	CHECK(rows == shown.size());

	// The server agrees about what it told them, which is what stops a later
	// delta naming a row the client does not hold.
	CHECK(pair.Authority_.StatusOf(pair.Handle).Known == shown.size());

	for (const Entity entity : shown) {
		CHECK(pair.Client.Alive(entity));
	}
}

TEST_CASE("an entity becomes visible when it gains a replicated component", "[replication]") {
	// The other half of the case above, and the reason it is not simply a
	// filter on the join: an entity with nothing to send is *not yet* something
	// to send, rather than something excluded for ever.
	Pair pair;
	pair.Server.Set<Spot>(pair.Server.Create(), Spot{0.0f, 0.0f});

	const Entity later = pair.Server.Create();
	REQUIRE(pair.Join());

	size_t rows = 0;
	pair.Client.EachEntity([&rows](Entity) { rows++; });
	REQUIRE(rows == 1);
	REQUIRE_FALSE(pair.Client.Alive(later));

	pair.Server.Set<Spot>(later, Spot{9.0f, 0.0f});
	pair.Tick();

	CHECK(pair.Client.Alive(later));
	CHECK(pair.Client.Get<Spot>(later)->X == 9.0f);
}

TEST_CASE("a client is not acknowledged before it has joined", "[replication]") {
	// A client that acknowledged a tick it had not applied would stop the
	// server sending the very thing it is still waiting for.
	Pair pair;
	pair.Server.Set<Spot>(pair.Server.Create(), Spot{1.0f, 0.0f});

	REQUIRE(pair.Replica_.Acknowledge().empty());
	REQUIRE(pair.Replica_.Applied() == 0);
}

// --- streaming ----------------------------------------------------------------

TEST_CASE("only what changed is sent after the join", "[replication]") {
	Pair pair;

	std::vector<Entity> entities;
	for (int index = 0; index < 50; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		entities.push_back(entity);
	}
	REQUIRE(pair.Join());

	// A quiet tick sends nothing at all.
	pair.Tick();
	REQUIRE(pair.Authority_.Stats().Messages == 0);

	// One entity moves, so one delta goes out.
	pair.Server.GetMutable<Spot>(entities[7])->X = 999.0f;
	pair.Tick();

	REQUIRE(pair.Client.Get<Spot>(entities[7])->X == 999.0f);
	REQUIRE(pair.Replica_.Stats().Deltas == 1);

	// And nothing else moved with it.
	REQUIRE(pair.Client.Get<Spot>(entities[8])->X == 8.0f);
}

TEST_CASE("a replica's listener hears a value the server changed", "[replication]") {
	Pair pair;
	const Entity still = pair.Server.Create();
	const Entity moved = pair.Server.Create();
	pair.Server.Set<Spot>(still, Spot{1.0f, 0.0f});
	pair.Server.Set<Spot>(moved, Spot{2.0f, 0.0f});
	REQUIRE(pair.Join());

	std::vector<Entity> heard;
	(void)pair.Client.OnChanged<Spot>([&](Store &, Entity entity, const Spot &) { heard.push_back(entity); });
	pair.Server.GetMutable<Spot>(moved)->X = 9.0f;
	pair.Tick();

	// The delta landed between two ticks, and a tick clears before it runs.
	pair.Client.ClearChanges();
	pair.Client.FlushSignals();
	REQUIRE(heard == std::vector<Entity>{moved});

	// Told once, not on every tick after.
	pair.Client.ClearChanges();
	pair.Client.FlushSignals();
	REQUIRE(heard.size() == 1);
}

TEST_CASE("an entity created after the join reaches the client", "[replication]") {
	Pair pair;
	pair.Server.Set<Spot>(pair.Server.Create(), Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());

	const Entity late = pair.Server.Create();
	pair.Server.Set<Spot>(late, Spot{42.0f, 0.0f});
	pair.Tick();

	REQUIRE(pair.Client.Alive(late));
}

TEST_CASE("an entity destroyed on the server is destroyed on the client", "[replication]") {
	Pair pair;
	const Entity doomed = pair.Server.Create();
	pair.Server.Set<Spot>(doomed, Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());
	REQUIRE(pair.Client.Alive(doomed));

	pair.Server.Destroy(doomed);
	pair.Tick();

	REQUIRE_FALSE(pair.Client.Alive(doomed));
}

TEST_CASE("a component nobody replicated never crosses", "[replication]") {
	// Opt in, not opt out. A world holds components no client has any business
	// receiving, and a default of "everything" makes leaking one the
	// consequence of forgetting rather than of deciding.
	Pair pair;
	pair.Server.Observe<Secret>();

	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());

	pair.Server.Set<Secret>(entity, Secret{9000});
	pair.Tick();

	REQUIRE(pair.Client.Alive(entity));
	REQUIRE_FALSE(pair.Authority_.Replicated(Name("replication_test.Secret")));
	REQUIRE(pair.Client.Get<Secret>(entity) == nullptr);
}

// --- what an instance is -------------------------------------------------------

TEST_CASE("an instance created after a join arrives with its name and its class", "[replication]") {
	// **The bug this case exists for was invisible from the server.**
	// `DefaultReplicatedComponents` admitted `ecs.Hierarchy` and the `scene.`
	// prefix and nothing else from `ecs.`, so `ecs.InstanceName` and
	// `ecs.InstanceClass` crossed in the join snapshot - `Store::Save` carries
	// every component - and never in a delta. An entity the world already held
	// was named on a client and an entity created while that client was
	// connected was not, which is why `server.replication` had to count a
	// player's tools by walking `ecs::Entity` handles instead of asking for a
	// child called `Backpack`.
	//
	// The join is deliberately taken *before* the instance is made, because a
	// snapshot would have carried both and the case would pass with the bug in.
	Pair pair;
	pair.Authority_.Replicate(Name("ecs.Hierarchy"));
	pair.Authority_.Replicate(Name("ecs.InstanceName"), ChangeDetection::Signature);
	pair.Authority_.Replicate(Name("ecs.InstanceClass"), ChangeDetection::Signature);

	REQUIRE(pair.Join());

	const Entity holder = pair.Server.CreateInstance(HolderClass(), "Holder");
	const Entity carried = pair.Server.CreateInstance(CarriedClass(), "Backpack");
	REQUIRE(pair.Server.SetParent(carried, holder));

	// Two ticks: the first says the entities exist, the second offers their
	// values through the recovery walk an entity coming into view already gets.
	pair.Tick();
	pair.Tick();

	REQUIRE(pair.Client.Alive(carried));

	// The name, and it is asked for the way a script would rather than read off
	// the component - `FindFirstChild` is the assertion the bug was hiding from.
	REQUIRE(pair.Client.InstanceNameOf(carried) == Name("Backpack"));
	REQUIRE(pair.Client.FindFirstChild(holder, "Backpack") == carried);

	// And the class, which is the half that could not simply be admitted: a
	// `ClassId` is a registration index, so what crosses is the registered
	// *name* and the receiver resolves it in its own table.
	REQUIRE(pair.Client.ClassOf(carried) == CarriedClass());
	REQUIRE(pair.Client.ClassOf(holder) == HolderClass());

	// A rename after the fact crosses too, which is why these are signed rather
	// than said once in the `Structure` message that created the entity. A fact
	// that only crossed at birth is the v0.7 recolour bug in another component.
	REQUIRE(pair.Server.SetInstanceName(carried, "Satchel"));
	pair.Tick();
	REQUIRE(pair.Client.InstanceNameOf(carried) == Name("Satchel"));
	REQUIRE(pair.Client.FindFirstChild(holder, "Satchel") == carried);
}

TEST_CASE("rows of different lengths land on the right entities", "[replication]") {
	// **A delta's rows are not one width, and the packer used to assume they
	// were.** It recorded one stride per component - the entry's bytes divided
	// by its rows - and sliced each row back out at `row * stride` after the
	// priority sort had reordered them. That is right only while every row
	// encodes to the same length, which is true of a `Transform` and false of
	// anything that writes a name: `scene.Visual` writes two, `ecs.InstanceName`
	// writes one, and a name is as long as its text.
	//
	// It was already reachable before instance names crossed - two parts whose
	// meshes are spelt differently is enough - and it was invisible because the
	// names in a demo world are almost always empty and therefore all four bytes
	// long. So the lengths here are deliberately far apart.
	Pair pair;
	pair.Authority_.Replicate(Name("ecs.InstanceName"), ChangeDetection::Signature);
	pair.Authority_.Replicate(Name("ecs.InstanceClass"), ChangeDetection::Signature);

	REQUIRE(pair.Join());

	const std::vector<std::string> names = {
		"a",
		"a name long enough that a stride taken from the average is wrong",
		"bb",
		"ccc",
		"an altogether different length again",
	};

	std::vector<Entity> made;
	for (const std::string &name : names) {
		made.push_back(pair.Server.CreateInstance(CarriedClass(), name));
	}

	pair.Tick();
	pair.Tick();

	for (size_t index = 0; index < names.size(); index++) {
		INFO("name: " << names[index]);
		REQUIRE(pair.Client.Alive(made[index]));
		REQUIRE(pair.Client.InstanceNameOf(made[index]) == Name(names[index]));
	}
}

// --- interest ------------------------------------------------------------------

TEST_CASE("a client is only sent what it may see", "[replication]") {
	Pair pair;

	std::vector<Entity> entities;
	for (int index = 0; index < 20; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		entities.push_back(entity);
	}

	// Only the first ten.
	std::vector<uint64_t> allowed;
	for (int index = 0; index < 10; index++) {
		allowed.push_back(entities[static_cast<size_t>(index)].Id);
	}
	pair.Authority_.SetInterest([allowed](ClientId, Entity entity, const Store &) {
		return std::find(allowed.begin(), allowed.end(), entity.Id) != allowed.end();
	});

	REQUIRE(pair.Join());
	REQUIRE(pair.Authority_.StatusOf(pair.Handle).Known == 10);
}

TEST_CASE("losing sight of an entity is a forget, never a destroy", "[replication]") {
	// A client that conflated the two would delete something still there and
	// then be wrong about it the moment it came back into view.
	Pair pair;

	const Entity watched = pair.Server.Create();
	pair.Server.Set<Spot>(watched, Spot{1.0f, 0.0f});
	pair.Server.Set<Spot>(pair.Server.Create(), Spot{2.0f, 0.0f});

	bool visible = true;
	pair.Authority_.SetInterest([&visible, watched](ClientId, Entity entity, const Store &) {
		return entity != watched || visible;
	});

	REQUIRE(pair.Join());
	REQUIRE(pair.Client.Alive(watched));

	visible = false;
	pair.Tick();

	// Told to forget it, and told nothing about it being destroyed.
	REQUIRE(pair.Replica_.Forgotten().size() == 1);
	REQUIRE(pair.Replica_.Forgotten()[0] == watched);
	REQUIRE(pair.Server.Alive(watched));
}

TEST_CASE("a forget too big for one datagram is split", "[replication]") {
	// **The same rule as a snapshot and a delta, and the path that missed it.**
	// A world going out of view all at once names every entity in one message,
	// and three hundred handles is well past a datagram - which `Link::Reserve`
	// refuses outright rather than fragmenting, so the one message that says
	// "stop drawing these" would be the one that never arrives and the client
	// would draw a world that is no longer there.
	AuthoritySettings settings;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));

	for (int index = 0; index < 300; index++) {
		pair.Server.Set<Spot>(pair.Server.Create(), Spot{static_cast<float>(index), 0.0f});
	}

	bool visible = true;
	pair.Authority_.SetInterest([&visible](ClientId, Entity, const Store &) { return visible; });

	REQUIRE(pair.Join(256));
	REQUIRE(pair.Authority_.StatusOf(pair.Handle).Known == 300);

	visible = false;
	pair.Tick();

	// Every handle arrived, and no message it arrived in could have been
	// refused for being oversized.
	REQUIRE(pair.Replica_.Forgotten().size() == 300);
	for (const std::vector<std::byte> &message : pair.Authority_.Outgoing(pair.Handle)) {
		REQUIRE(message.size() <= settings.ChunkBytes);
	}
}

// --- what a hostile peer sends ---------------------------------------------------

TEST_CASE("a malformed message is refused rather than partly applied", "[replication]") {
	Pair pair;
	pair.Server.Set<Spot>(pair.Server.Create(), Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());

	std::vector<std::byte> rubbish(96);
	for (size_t index = 0; index < rubbish.size(); index++) {
		rubbish[index] = static_cast<std::byte>(Random::Bits(3u, static_cast<uint32_t>(index)));
	}

	REQUIRE(pair.Replica_.Receive(pair.Client, rubbish) == ApplyStatus::Malformed);
	REQUIRE_FALSE(pair.Authority_.Receive(pair.Handle, rubbish));
	REQUIRE(pair.Authority_.Stats().Refused == 1);
}

TEST_CASE("a client cannot tell the server what the world is", "[replication]") {
	// The whole thing authority means. A client sending a delta is a client
	// trying to decide the world, and the server refuses it as malformed
	// rather than merging it.
	Pair pair;
	REQUIRE(pair.Join());

	engine::core::ByteWriter writer;
	engine::replication::Delta delta;
	delta.Tick = 99;
	WriteMessage(writer, delta);

	REQUIRE_FALSE(pair.Authority_.Receive(pair.Handle, writer.Bytes()));
}

TEST_CASE("no message fits a datagram only by luck", "[replication]") {
	// **Five separate bugs in this module have been a message that did not
	// fit**, and every one of them looked like a busy link at the call site
	// because `Link::Reserve` refuses an oversized message with the same answer
	// it gives ordinary backpressure. So the largest thing this can build is
	// measured rather than reasoned about, against the number `Reserve` actually
	// compares with - the plaintext limit, not the sealed one.
	//
	// `ChunkBytes` is asked for above what can ever fit, so what is being
	// measured is the cap rather than a value that happened to be small.
	AuthoritySettings settings;
	settings.ChunkBytes = engine::net::Packet::MAXIMUM_MESSAGE_BYTES * 2;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));

	std::vector<Entity> all;
	for (int index = 0; index < 600; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		all.push_back(entity);
	}

	// The join, a tick of structure and a tick of values, which between them are
	// every kind of message this builds.
	size_t largest = 0;
	const auto measure = [&]() {
		for (const std::vector<std::byte> &message : pair.Authority_.Outgoing(pair.Handle)) {
			largest = std::max(largest, message.size());
			REQUIRE(message.size() <= engine::net::Packet::MAXIMUM_MESSAGE_BYTES);
		}
	};

	for (int tick = 0; tick < 64 && !pair.Replica_.Joined(); tick++) {
		pair.Now++;
		pair.Authority_.Publish(pair.Server, pair.Now);
		measure();
		for (const std::vector<std::byte> &message : pair.Authority_.Outgoing(pair.Handle)) {
			pair.Replica_.Receive(pair.Client, message);
		}
		pair.Server.ClearChanges();
		pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge());
	}
	REQUIRE(pair.Replica_.Joined());

	for (const Entity entity : all) {
		pair.Server.GetMutable<Spot>(entity)->X = 1.0f;
	}
	pair.Now++;
	pair.Authority_.Publish(pair.Server, pair.Now);
	measure();

	// And the messages really were being filled, or the bound above is a bound
	// on nothing.
	REQUIRE(largest > engine::net::Packet::MAXIMUM_MESSAGE_BYTES / 2);
}

TEST_CASE("a re-snapshot is not counted as a tick short of a part", "[replication]") {
	// **A rejoin is the server giving up on the delta stream, not a part going
	// missing**, and `Statistics::Incomplete` is the number an operator reads to
	// decide which of those is happening. It has to stay honest across the one
	// sequence where the two meet.
	//
	// The sequence is real rather than contrived: while a snapshot is streaming,
	// `Publish` sends chunks and no delta at all, so the last delta before a
	// re-snapshot is very often one that never completed and that nothing newer
	// ever superseded.
	AuthoritySettings settings;
	settings.ChunkBytes = 256;
	settings.ResnapshotAfterTicks = 3;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));

	std::vector<Entity> all;
	for (int index = 0; index < 40; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		all.push_back(entity);
	}
	REQUIRE(pair.Join(512));

	// One tick short of a part, and nothing newer to supersede it: everything
	// after it is lost outright, which is what leaves the record standing when
	// the snapshot arrives.
	for (const Entity entity : all) {
		pair.Server.GetMutable<Spot>(entity)->X = 9.0f;
	}
	pair.Tick([](size_t index) { return index == 1; });
	REQUIRE(pair.Replica_.Stats().Incomplete == 0);

	size_t restarts = 0;
	for (int tick = 0; tick < 6; tick++) {
		pair.Tick([](size_t) { return true; });
		restarts += pair.Authority_.Stats().Resnapshots;
	}
	REQUIRE(restarts > 0);

	// The snapshot lands, and then an ordinary tick.
	for (int tick = 0; tick < 32 && pair.Replica_.Stats().Snapshots < 2; tick++) {
		pair.Tick();
	}
	REQUIRE(pair.Replica_.Stats().Snapshots == 2);

	pair.Server.GetMutable<Spot>(all[0])->X = 11.0f;
	pair.Tick();
	REQUIRE(pair.Replica_.Applied() == pair.Now);

	// One tick was short of a part and it was never superseded by a newer one,
	// so nothing ever abandoned it - and a rejoin must not be recorded as
	// having done so.
	REQUIRE(pair.Replica_.Stats().Incomplete == 0);
	REQUIRE(pair.Client.Get<Spot>(all[0])->X == 11.0f);
}

TEST_CASE("a part number past the bound is refused", "[replication]") {
	// **Every field of an inbound message is hostile, and this one decides how
	// much a receiver remembers.** The completeness record is indexed by part,
	// so an unbounded number is two bytes from a peer choosing the size of an
	// allocation. Refused at the read, before anything is kept.
	const auto encode = [](uint16_t part) {
		engine::core::ByteWriter writer;
		engine::replication::Delta delta;
		delta.Tick = 4;
		delta.Part = part;
		WriteMessage(writer, delta);
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	};

	engine::replication::Message message;

	const std::vector<std::byte> allowed = encode(engine::replication::MAXIMUM_PARTS - 1);
	engine::core::ByteReader inside(allowed);
	REQUIRE(ReadMessage(inside, message));

	// And the first number past it, so the bound is asserted at its edge rather
	// than at some value comfortably beyond it.
	const std::vector<std::byte> refused = encode(engine::replication::MAXIMUM_PARTS);
	engine::core::ByteReader outside(refused);
	REQUIRE_FALSE(ReadMessage(outside, message));
}

TEST_CASE("a message limit past what a part number can carry is capped", "[replication]") {
	// **A part a receiver refuses is a part that never arrives**, and a tick
	// missing a part is never acknowledged - so a limit above `MAXIMUM_PARTS`
	// would not merely waste the excess, it would stall the stream outright.
	// Capped at construction for the same reason `ChunkBytes` is.
	//
	// One entity per message, which is the cheapest way to a world that wants
	// more parts than the numbering allows.
	AuthoritySettings settings;
	settings.ChunkBytes = 208;
	settings.ChunksPerTick = 64;
	settings.MessagesPerTick = 4096;
	settings.BytesPerTick = 4 * 1024 * 1024;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));

	std::vector<Entity> all;
	for (int index = 0; index < 1400; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		all.push_back(entity);
	}
	REQUIRE(pair.Join(512));

	for (const Entity entity : all) {
		pair.Server.GetMutable<Spot>(entity)->X = 6.0f;
	}
	pair.Tick();

	// More parts than the world has entities is impossible, so the only way
	// every one of them was numbered inside the bound is the cap.
	REQUIRE(pair.Replica_.Stats().Malformed == 0);
	REQUIRE(pair.Replica_.Applied() == pair.Now);
	REQUIRE(pair.Replica_.Stats().Incomplete == 0);
}

TEST_CASE("a truncated message is refused at every length", "[replication]") {
	// Both shapes, because they truncate differently: a structure is three
	// counted entity lists and a delta is a counted list of named entries. A
	// case over one of them would leave the other's length arithmetic
	// unexercised.
	engine::core::ByteWriter structure;
	engine::replication::Structure said;
	said.Tick = 7;
	said.Created.push_back(Entity{123});
	said.Forgotten.push_back(Entity{456});
	WriteMessage(structure, said);

	engine::core::ByteWriter values;
	engine::replication::Delta delta;
	delta.Tick = 7;
	engine::replication::ComponentDelta moved;
	moved.Component = Name("replication_test.Spot");
	moved.Entities.push_back(Entity{123});
	moved.Values.assign(sizeof(Spot), std::byte{0});
	delta.Components.push_back(std::move(moved));
	WriteMessage(values, delta);

	for (const std::span<const std::byte> whole : {structure.Bytes(), values.Bytes()}) {
		for (size_t length = 0; length < whole.size(); length++) {
			engine::core::ByteReader reader(whole.subspan(0, length));
			engine::replication::Message message;
			REQUIRE_FALSE(ReadMessage(reader, message));
		}
	}
}

TEST_CASE("a tick's parts complete it in any order and however often", "[replication]") {
	// **A part number is a position, not an arrival order**, and this is the
	// case that says so. Parts ride the unreliable channel, which delivers out
	// of order and twice as readily as once and in order - so a receiver that
	// counted arrivals would read a duplicate as progress and acknowledge a tick
	// it is a part short of, which is D00013 with an extra step.
	//
	// Handed over directly rather than through a link, because a `net::Link`
	// discards an unreliable packet older than the newest it has seen: the
	// reorder this has to survive would never reach a `Replica` over one, and
	// the rule still has to hold without it.
	AuthoritySettings settings;
	settings.ChunkBytes = 256;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));

	std::vector<Entity> all;
	for (int index = 0; index < 40; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		all.push_back(entity);
	}
	REQUIRE(pair.Join(512));

	for (const Entity entity : all) {
		pair.Server.GetMutable<Spot>(entity)->X = 12.0f;
	}

	pair.Now++;
	pair.Authority_.Publish(pair.Server, pair.Now);

	const std::span<const std::vector<std::byte>> outgoing = pair.Authority_.Outgoing(pair.Handle);
	const std::vector<std::vector<std::byte>> parts(outgoing.begin(), outgoing.end());
	pair.Server.ClearChanges();

	// Several messages, or the ordering below proves nothing.
	REQUIRE(parts.size() > 2);

	// Backwards, and every one of them twice.
	for (size_t index = parts.size(); index > 0; index--) {
		REQUIRE(pair.Replica_.Receive(pair.Client, parts[index - 1]) == ApplyStatus::Ok);
		REQUIRE(pair.Replica_.Receive(pair.Client, parts[index - 1]) == ApplyStatus::Ok);
	}

	REQUIRE(pair.Replica_.Applied() == pair.Now);
	REQUIRE(pair.Replica_.Stats().Incomplete == 0);
	for (const Entity entity : all) {
		REQUIRE(pair.Client.Get<Spot>(entity)->X == 12.0f);
	}
}

TEST_CASE("a tick missing one of its parts is not acknowledged", "[replication]") {
	// The other half, and the one that decides whether the case above is
	// measuring anything: with the same messages and the same scrambling, one
	// held back has to leave the tick unacknowledged.
	AuthoritySettings settings;
	settings.ChunkBytes = 256;

	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));

	std::vector<Entity> all;
	for (int index = 0; index < 40; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		all.push_back(entity);
	}
	REQUIRE(pair.Join(512));

	const uint64_t before = pair.Replica_.Applied();

	// A middle part, not the first and not the last. The first is what a
	// receiver stopping at the first hole would have, and the last is the one
	// carrying the marker - so a hole in the middle is the case that needs the
	// whole set rather than a high-water mark.
	for (const Entity entity : all) {
		pair.Server.GetMutable<Spot>(entity)->X = 3.0f;
	}
	pair.Now++;
	pair.Authority_.Publish(pair.Server, pair.Now);

	const std::span<const std::vector<std::byte>> outgoing = pair.Authority_.Outgoing(pair.Handle);
	const std::vector<std::vector<std::byte>> parts(outgoing.begin(), outgoing.end());
	pair.Server.ClearChanges();
	REQUIRE(parts.size() > 2);

	// **Every survivor twice, which is what makes this case discriminating.**
	// A receiver counting arrivals rather than positions would have as many
	// deltas as the tick had parts and read the hole as filled - and the hole is
	// filled by duplicates of the wrong parts, which is the D00013 bug with a
	// receiver that looks like it is checking.
	for (size_t index = 0; index < parts.size(); index++) {
		if (index == 1) {
			continue;
		}
		REQUIRE(pair.Replica_.Receive(pair.Client, parts[index]) == ApplyStatus::Ok);
		REQUIRE(pair.Replica_.Receive(pair.Client, parts[index]) == ApplyStatus::Ok);
	}

	const std::vector<std::byte> ack = pair.Replica_.Acknowledge();
	if (!ack.empty()) {
		pair.Authority_.Receive(pair.Handle, ack);
	}

	REQUIRE(pair.Replica_.Stats().Deltas > parts.size());
	REQUIRE(pair.Replica_.Applied() == before);

	// And it is passed over rather than waited for: the next whole tick is
	// acknowledged, and the tick with the hole is counted once.
	pair.Tick();
	REQUIRE(pair.Replica_.Applied() == pair.Now);
	REQUIRE(pair.Replica_.Stats().Incomplete == 1);

	// Including the rows that were only ever in the part that was dropped, which
	// is the repair D00013 was open for.
	for (const Entity entity : all) {
		REQUIRE(pair.Client.Get<Spot>(entity)->X == 3.0f);
	}
}

TEST_CASE("a stale delta is ignored without being an error", "[replication]") {
	// An unreliable transport reorders and the newer state is already applied.
	// Not a reason to disconnect.
	Pair pair;
	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());

	pair.Server.GetMutable<Spot>(entity)->X = 5.0f;
	pair.Tick();

	engine::core::ByteWriter writer;
	engine::replication::Delta old;
	old.Tick = 1;
	WriteMessage(writer, old);

	REQUIRE(pair.Replica_.Receive(pair.Client, writer.Bytes()) == ApplyStatus::Stale);
	REQUIRE(pair.Client.Get<Spot>(entity)->X == 5.0f);
}

// --- prediction ------------------------------------------------------------------

TEST_CASE("reconciliation retires what the server consumed and keeps the rest", "[replication]") {
	Prediction prediction;
	for (uint64_t tick = 1; tick <= 10; tick++) {
		prediction.Record(tick, Bytes("input"));
	}
	REQUIRE(prediction.Ahead() == 10);

	REQUIRE(prediction.Reconcile(6) == 6);
	REQUIRE(prediction.Ahead() == 4);

	// What is left is exactly what has to be replayed to arrive back at the
	// present - the inputs *after* the acknowledged tick, oldest first.
	REQUIRE(prediction.Pending()[0].Tick == 7);
	REQUIRE(prediction.Pending().back().Tick == 10);
}

TEST_CASE("reconciling a tick nobody sent retires nothing", "[replication]") {
	Prediction prediction;
	prediction.Record(5, Bytes("a"));
	prediction.Record(6, Bytes("b"));

	REQUIRE(prediction.Reconcile(1) == 0);
	REQUIRE(prediction.Ahead() == 2);
}

TEST_CASE("the prediction buffer is bounded and says when it overflowed", "[replication]") {
	// The server may simply stop acknowledging, and an unbounded history is a
	// memory leak driven by the other end.
	engine::replication::PredictionSettings settings;
	settings.MaximumPending = 4;

	Prediction prediction(settings);
	for (uint64_t tick = 1; tick <= 10; tick++) {
		prediction.Record(tick, Bytes("input"));
	}

	REQUIRE(prediction.Ahead() == 4);
	REQUIRE(prediction.Dropped() == 6);
	CHECK(prediction.CoveredThrough() == 6);
	CHECK(prediction.RecordedThrough() == 10);

	// The oldest went, not the newest - the newest is the input the player just
	// made, and it is the one they can see not happening.
	REQUIRE(prediction.Pending().front().Tick == 7);
	REQUIRE(prediction.Pending().back().Tick == 10);
	prediction.Clear();
	CHECK(prediction.CoveredThrough() == 0);
	CHECK(prediction.RecordedThrough() == 0);
}

TEST_CASE("input reaches the server and is handed over once", "[replication]") {
	Pair pair;
	REQUIRE(pair.Join());

	engine::core::ByteWriter writer;
	WriteMessage(writer, engine::replication::Input{4, Bytes("jump")});
	REQUIRE(pair.Authority_.Receive(pair.Handle, writer.Bytes()));

	REQUIRE(pair.Authority_.Inputs(pair.Handle).size() == 1);
	REQUIRE(pair.Authority_.Inputs(pair.Handle)[0].Tick == 4);

	pair.Authority_.ClearInputs(pair.Handle);
	REQUIRE(pair.Authority_.Inputs(pair.Handle).empty());
}

// --- clients ---------------------------------------------------------------------

TEST_CASE("a dropped client's handle stops resolving", "[replication]") {
	Pair pair;
	REQUIRE(pair.Authority_.Holds(pair.Handle));

	REQUIRE(pair.Authority_.Remove(pair.Handle));
	REQUIRE_FALSE(pair.Authority_.Holds(pair.Handle));
	REQUIRE_FALSE(pair.Authority_.Remove(pair.Handle));

	// The slot is reused and the generation moves, so the old handle does not
	// start naming the new client.
	const ClientId next = pair.Authority_.Admit();
	REQUIRE(next.Index == pair.Handle.Index);
	REQUIRE_FALSE(next == pair.Handle);
	REQUIRE_FALSE(pair.Authority_.Holds(pair.Handle));
	REQUIRE(pair.Authority_.Holds(next));
}

// --- the whole thing, under loss --------------------------------------------------

TEST_CASE("a client converges however much is lost on the way", "[replication][fuzz]") {
	// The property the whole layer exists for, stated as a differential test:
	// whatever is dropped or reordered, a client that keeps receiving ends up
	// agreeing with the server.
	Pair pair;

	std::vector<Entity> entities;
	for (int index = 0; index < 40; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		entities.push_back(entity);
	}
	REQUIRE(pair.Join());

	for (uint32_t round = 0; round < 300; round++) {
		// The server moves some of the world.
		for (size_t index = 0; index < entities.size(); index++) {
			if (Random::Bits(round, static_cast<uint32_t>(index)) % 3 == 0) {
				pair.Server.GetMutable<Spot>(entities[index])->X = static_cast<float>(round * 10 + index);
			}
		}

		// And the link drops a third of what it is given.
		pair.Tick([round](size_t message) {
			return Random::Bits(round, 900u + static_cast<uint32_t>(message)) % 3 == 0;
		});
	}

	// A last clean tick, with everything moving and nothing lost. A delta only
	// carries what changed, so convergence is a property of the *stream*: once
	// every row has moved once without loss, the two agree.
	for (size_t index = 0; index < entities.size(); index++) {
		pair.Server.GetMutable<Spot>(entities[index])->X = 7777.0f;
	}
	pair.Tick();

	for (const Entity entity : entities) {
		REQUIRE(pair.Client.Get<Spot>(entity) != nullptr);
		REQUIRE(pair.Client.Get<Spot>(entity)->X == 7777.0f);
	}
}

// --- the acknowledged baseline -----------------------------------------------
//
// A delta built from the dirty bits alone describes exactly one tick. That is
// correct only while nothing is lost: an entity that moved on a tick whose
// datagram went missing and then stopped moving is wrong on that client
// forever, because no later delta mentions it and the client is acknowledging
// happily so nothing re-snapshots it. Carrying the unconfirmed entries forward
// makes the stream converge instead.

TEST_CASE("a value lost in transit is resent until it is confirmed", "[replication]") {
	Pair pair;

	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1.0f, 1.0f});
	REQUIRE(pair.Join());
	REQUIRE(pair.Replica_.Applied() > 0);

	// One move, and then the entity is still for the rest of the test. This is
	// the case that used to be unrecoverable - a change that happens once and
	// whose only delta is dropped.
	pair.Server.Set<Spot>(entity, Spot{9.0f, 9.0f});
	pair.Tick([](size_t) { return true; });

	REQUIRE(pair.Client.Get<Spot>(entity)->X == 1.0f);

	// Nothing changes on the server from here. The value still has to arrive.
	for (int tick = 0; tick < 4; tick++) {
		pair.Tick();
	}

	REQUIRE(pair.Client.Get<Spot>(entity)->X == 9.0f);
	REQUIRE(pair.Client.Get<Spot>(entity)->Y == 9.0f);
}

TEST_CASE(
	"a received part waits until its entity exists before acknowledgement", "[replication][applied-order]"
) {
	Pair pair;
	REQUIRE(pair.Join());
	const uint64_t before = pair.Replica_.Applied();
	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{42.0f, 7.0f});
	pair.Authority_.Publish(pair.Server, ++pair.Now);
	pair.Server.ClearChanges();

	std::vector<std::byte> structure;
	engine::replication::Delta early;
	for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle)) {
		engine::core::ByteReader reader(bytes);
		engine::replication::Message message;
		REQUIRE(ReadMessage(reader, message));
		if (message.Kind == engine::replication::MessageKind::Structure) {
			structure = bytes;
		} else if (message.Kind == engine::replication::MessageKind::Delta) {
			early = message.Delta;
		}
	}
	REQUIRE_FALSE(structure.empty());
	REQUIRE_FALSE(early.Components.empty());
	early.Part = 0;
	early.Final = false;
	engine::core::ByteWriter first;
	WriteMessage(first, early);
	REQUIRE(pair.Replica_.Receive(pair.Client, first.Bytes()) == ApplyStatus::Ok);
	REQUIRE_FALSE(pair.Client.Alive(entity));
	REQUIRE(pair.Replica_.Receive(pair.Client, structure) == ApplyStatus::Ok);

	engine::replication::Delta final;
	final.Tick = early.Tick;
	final.Baseline = early.Baseline;
	final.Part = 1;
	final.Final = true;
	engine::core::ByteWriter last;
	WriteMessage(last, final);
	REQUIRE(pair.Replica_.Receive(pair.Client, last.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Replica_.Applied() == before);
	REQUIRE_FALSE(pair.Client.Has<Spot>(entity));

	REQUIRE(pair.Replica_.Receive(pair.Client, first.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Replica_.Applied() == pair.Now);
	REQUIRE(pair.Client.Has<Spot>(entity));
	CHECK(pair.Client.Get<Spot>(entity)->X == 42.0f);
}

TEST_CASE(
	"a tag cannot acknowledge an entity whose structure has not arrived", "[replication][applied-order]"
) {
	Pair pair;
	REQUIRE(pair.Join());
	const uint64_t before = pair.Replica_.Applied();
	const Entity entity = pair.Server.Create();
	engine::replication::Delta delta;
	delta.Tick = ++pair.Now;
	delta.Baseline = before;
	delta.Final = true;
	engine::replication::ComponentDelta tag;
	tag.Component = Name("replication_test.Tag");
	tag.Entities.push_back(entity);
	delta.Components.push_back(std::move(tag));
	engine::core::ByteWriter values;
	WriteMessage(values, delta);
	REQUIRE(pair.Replica_.Receive(pair.Client, values.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Replica_.Applied() == before);
	REQUIRE_FALSE(pair.Client.Alive(entity));

	engine::replication::Structure created;
	created.Tick = pair.Now;
	created.Created.push_back(entity);
	engine::core::ByteWriter structure;
	WriteMessage(structure, created);
	REQUIRE(pair.Replica_.Receive(pair.Client, structure.Bytes()) == ApplyStatus::Ok);
	REQUIRE(pair.Replica_.Receive(pair.Client, values.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Client.Has<Tag>(entity));
	CHECK(pair.Replica_.Applied() == pair.Now);
}

TEST_CASE(
	"a newer acknowledgement retains older rows outside the recovery budget", "[replication][applied-order]"
) {
	Pair pair;
	AuthoritySettings settings;
	settings.RecoveryRowsPerTick = 1;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));
	std::vector<Entity> entities;
	for (int index = 0; index < 8; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{});
		entities.push_back(entity);
	}
	REQUIRE(pair.Join());
	for (const Entity entity : entities) {
		pair.Server.Set<Spot>(entity, Spot{17.0f, 0.0f});
	}
	pair.Tick([](size_t) { return true; });
	for (size_t tick = 0; tick < entities.size() + 1; tick++) {
		pair.Tick();
	}
	for (const Entity entity : entities) {
		CHECK(pair.Client.Get<Spot>(entity)->X == 17.0f);
	}
	CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
}

TEST_CASE("a confirmed value stops being resent", "[replication]") {
	Pair pair;

	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1.0f, 1.0f});
	REQUIRE(pair.Join());

	pair.Server.Set<Spot>(entity, Spot{5.0f, 5.0f});
	pair.Tick();
	REQUIRE(pair.Client.Get<Spot>(entity)->X == 5.0f);

	// Acknowledged, so the entry retires. A world where nothing is moving has
	// to fall silent - a baseline that never retired would turn every delta
	// into a full world update forever, which is the opposite of what carrying
	// one is for.
	pair.Tick();
	REQUIRE(pair.Authority_.Outgoing(pair.Handle).empty());
}

TEST_CASE("a run of losses still converges", "[replication]") {
	Pair pair;

	std::vector<Entity> entities;
	for (int index = 0; index < 24; index++) {
		const Entity entity = pair.Server.Create();
		pair.Server.Set<Spot>(entity, Spot{0.0f, 0.0f});
		entities.push_back(entity);
	}
	REQUIRE(pair.Join());

	// Move everything, then lose ten consecutive ticks' worth of deltas. A
	// client this far behind is still not behind enough to be re-snapshotted,
	// which is exactly the window where a one-tick delta leaves it wrong.
	for (size_t index = 0; index < entities.size(); index++) {
		pair.Server.Set<Spot>(entities[index], Spot{static_cast<float>(index), 2.0f});
	}
	for (int tick = 0; tick < 10; tick++) {
		pair.Tick([](size_t) { return true; });
	}

	for (int tick = 0; tick < 4; tick++) {
		pair.Tick();
	}

	for (size_t index = 0; index < entities.size(); index++) {
		REQUIRE(pair.Client.Get<Spot>(entities[index])->X == static_cast<float>(index));
		REQUIRE(pair.Client.Get<Spot>(entities[index])->Y == 2.0f);
	}
}

TEST_CASE("only the parent crosses, and the replica builds its own links", "[replication]") {
	// **`ecs.Hierarchy` is a structure, not a value.** `Parent` is what an
	// author decided; `FirstChild`, `LastChild`, `NextSibling` and
	// `PreviousSibling` are an index the store that owns the tree maintains.
	// They used to cross verbatim, which wrote one store's index into another
	// store's tree - and a replica's sibling list came to contain itself. The
	// walk that collects it allocated until the allocator refused: measured as a
	// single sixteen-gigabyte request out of a studio Play session.
	//
	// Now only the parent crosses and the far side calls `SetParent`, which
	// refuses a cycle outright - see `IsDescendantOf` in `SetParent`.
	Pair pair;
	pair.Authority_.Replicate(Name("ecs.Hierarchy"));
	pair.Authority_.Replicate(Name("ecs.InstanceName"), ChangeDetection::Signature);

	REQUIRE(pair.Join());

	const Entity parent = pair.Server.CreateInstance(HolderClass(), "Parent");
	std::vector<Entity> children;
	for (int index = 0; index < 3; index++) {
		const Entity child = pair.Server.CreateInstance(CarriedClass(), "C" + std::to_string(index));
		REQUIRE(pair.Server.SetParent(child, parent));
		children.push_back(child);
	}

	pair.Tick();
	pair.Tick();

	// The links the replica built for itself, in the order the sender has them.
	std::vector<Entity> seen;
	pair.Client.EachChild(parent, [&seen](Entity child) { seen.push_back(child); });
	CHECK(seen == children);

	// **And the walk terminates**, which is the property the crash was about.
	// A list that contained itself would not have got here.
	CHECK(seen.size() == 3);

	// Re-parenting on the server moves it on the client, rather than leaving the
	// row in two lists at once.
	const Entity other = pair.Server.CreateInstance(HolderClass(), "Other");
	REQUIRE(pair.Server.SetParent(children[1], other));
	pair.Tick();
	pair.Tick();

	CHECK(pair.Client.ParentOf(children[1]) == other);

	std::vector<Entity> after;
	pair.Client.EachChild(parent, [&after](Entity child) { after.push_back(child); });
	CHECK(after == std::vector<Entity>{children[0], children[2]});
}

TEST_CASE("a destroyed entity leaves the replica's tree walkable", "[replication]") {
	// **The repair may not be left to the delta that follows.** A destroy rides
	// the reliable channel and the corrected links ride the delta, and the two
	// do not arrive together - `ApplyStructure` says so itself. A client renders
	// in between, and a parent still naming a freed child makes `EachChild` hand
	// its body a dead handle and stop there, taking every sibling behind it off
	// the tree.
	Pair pair;
	pair.Authority_.Replicate(Name("ecs.Hierarchy"), engine::replication::ChangeDetection::Signature);

	const Entity parent = pair.Server.Create();
	pair.Server.Set<engine::ecs::Hierarchy>(parent, engine::ecs::Hierarchy{});
	pair.Server.Set<Spot>(parent, Spot{0.0f, 0.0f});

	std::vector<Entity> children;
	for (int index = 0; index < 3; index++) {
		const Entity child = pair.Server.Create();
		pair.Server.Set<engine::ecs::Hierarchy>(child, engine::ecs::Hierarchy{});
		pair.Server.Set<Spot>(child, Spot{static_cast<float>(index), 0.0f});
		pair.Server.SetParent(child, parent);
		children.push_back(child);
	}

	REQUIRE(pair.Join());
	pair.Tick();

	std::vector<Entity> seen;
	pair.Client.EachChild(parent, [&](Entity child) { seen.push_back(child); });
	REQUIRE(seen == children);

	pair.Server.DestroyInstance(children[1]);

	// Delivered one message at a time, and the tree is checked between each.
	// Whether the delta that heals this arrives in the same tick is not
	// something the invariant is allowed to depend on.
	pair.Now++;
	pair.Authority_.Publish(pair.Server, pair.Now);

	size_t dead = 0;
	for (const std::vector<std::byte> &message : pair.Authority_.Outgoing(pair.Handle)) {
		pair.Replica_.Receive(pair.Client, message);
		pair.Client.EachChild(parent, [&](Entity child) {
			if (!pair.Client.Alive(child)) {
				dead++;
			}
		});
	}
	pair.Server.ClearChanges();

	REQUIRE(dead == 0);

	seen.clear();
	pair.Client.EachChild(parent, [&](Entity child) { seen.push_back(child); });
	REQUIRE(seen == std::vector<Entity>{children[0], children[2]});
}

// --- a spawn is not shown half-built ------------------------------------------

namespace replication_test {
	// One `ecs.Hierarchy` row, encoded the way the authority encodes one.
	std::vector<std::byte> HierarchyRow(Entity parent) {
		const engine::ecs::ComponentId id = engine::ecs::Components::Find(Name("ecs.Hierarchy"));
		REQUIRE(id.IsValid());

		const engine::ecs::TypeDescriptor &descriptor = engine::ecs::Components::Describe(id);

		engine::ecs::Hierarchy row;
		row.Parent = parent;

		engine::core::ByteWriter writer;
		if (descriptor.Wire.Present()) {
			descriptor.Wire.Write(writer, &row, 1);
		} else {
			descriptor.Write(writer, &row, 1);
		}
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	}

	// One part of a tick's delta, carrying a parent for one entity.
	std::vector<std::byte>
	ParentPart(uint64_t tick, uint16_t part, bool final_, Entity child, Entity parent) {
		engine::replication::Delta delta;
		delta.Tick = tick;
		delta.Part = part;
		delta.Final = final_;

		if (child != Entity{}) {
			engine::replication::ComponentDelta hierarchy;
			hierarchy.Component = Name("ecs.Hierarchy");
			hierarchy.Entities.push_back(child);
			hierarchy.Values = HierarchyRow(parent);
			delta.Components.push_back(std::move(hierarchy));
		}

		engine::core::ByteWriter writer;
		WriteMessage(writer, delta);
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	}

	// The `Structure` that says an entity now exists.
	std::vector<std::byte> Spawn(uint64_t tick, Entity made) {
		engine::replication::Structure structure;
		structure.Tick = tick;
		structure.Created.push_back(made);

		engine::core::ByteWriter writer;
		WriteMessage(writer, structure);
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	}
}

TEST_CASE(
	"a recycled authority child preserves reachable local siblings", "[replication][structure][reused-index]"
) {
	Pair pair;
	const Entity parent = pair.Server.Create();
	const Entity persistent = pair.Server.Create();
	const Entity previous = pair.Server.Create();
	for (const Entity entity : {parent, persistent, previous})
		pair.Server.Set(entity, Spot{});
	REQUIRE(pair.Join());
	for (const Entity entity : {parent, persistent, previous})
		pair.Client.Set(entity, engine::ecs::Hierarchy{});
	REQUIRE(pair.Client.SetParent(persistent, parent));
	REQUIRE(pair.Client.SetParent(previous, parent));
	const Entity local = pair.Client.CreatePredicted();
	pair.Client.Set(local, engine::ecs::Hierarchy{});
	REQUIRE(pair.Client.SetParent(local, parent));
	const Entity localDescendant = pair.Client.CreatePredicted();
	pair.Client.Set(localDescendant, engine::ecs::Hierarchy{});
	REQUIRE(pair.Client.SetParent(localDescendant, previous));
	pair.Server.Destroy(previous);
	const Entity replacement = pair.Server.Create();
	REQUIRE(static_cast<uint32_t>(replacement.Id) == static_cast<uint32_t>(previous.Id));
	REQUIRE(replacement != previous);

	engine::replication::Structure structure;
	structure.Tick = ++pair.Now;
	structure.Created.push_back(replacement);
	structure.Destroyed.push_back(previous);
	engine::core::ByteWriter message;
	SECTION("one combined structure") {
		WriteMessage(message, structure);
		REQUIRE(pair.Replica_.Receive(pair.Client, message.Bytes()) == ApplyStatus::Ok);
	}
	SECTION("authority emits creation before retirement in separate structures") {
		engine::replication::Structure created;
		created.Tick = structure.Tick;
		created.Created = structure.Created;
		WriteMessage(message, created);
		REQUIRE(pair.Replica_.Receive(pair.Client, message.Bytes()) == ApplyStatus::Ok);
		engine::core::ByteWriter retired;
		engine::replication::Structure destroyed;
		destroyed.Tick = structure.Tick;
		destroyed.Destroyed = structure.Destroyed;
		WriteMessage(retired, destroyed);
		REQUIRE(pair.Replica_.Receive(pair.Client, retired.Bytes()) == ApplyStatus::Ok);
	}
	REQUIRE(
		pair.Replica_.Receive(
			pair.Client, replication_test::ParentPart(pair.Now, 0, true, replacement, parent)
		) == ApplyStatus::Ok
	);
	CHECK_FALSE(pair.Client.Alive(previous));
	CHECK(pair.Client.Alive(replacement));
	CHECK(pair.Client.ParentOf(local) == parent);
	CHECK(pair.Client.Alive(localDescendant));
	CHECK(pair.Client.ParentOf(localDescendant) == Entity{});
	CHECK(pair.Client.CountMatching<Spot>() == 2);
	std::vector<Entity> children;
	pair.Client.EachChild(parent, [&](Entity child) { children.push_back(child); });
	CHECK(children == std::vector<Entity>{persistent, local, replacement});
}

TEST_CASE(
	"a structure cannot both create and destroy the same generation", "[replication][structure][reused-index]"
) {
	Pair pair;
	const Entity parent = pair.Server.Create();
	const Entity child = pair.Server.Create();
	for (const Entity entity : {parent, child})
		pair.Server.Set(entity, Spot{});
	REQUIRE(pair.Join());
	for (const Entity entity : {parent, child})
		pair.Client.Set(entity, engine::ecs::Hierarchy{});
	REQUIRE(pair.Client.SetParent(child, parent));
	engine::replication::Structure structure;
	structure.Tick = ++pair.Now;
	structure.Created.push_back(child);
	structure.Destroyed.push_back(child);
	engine::core::ByteWriter message;
	WriteMessage(message, structure);
	CHECK(pair.Replica_.Receive(pair.Client, message.Bytes()) == ApplyStatus::Malformed);
	CHECK(pair.Client.Alive(child));
	CHECK(pair.Client.ParentOf(child) == parent);
	std::vector<Entity> children;
	pair.Client.EachChild(parent, [&](Entity entity) { children.push_back(entity); });
	CHECK(children == std::vector<Entity>{child});
}

// **The flash, at the far end of the wire.** A spawn crosses as a `Structure`
// naming the entity and a delta carrying its rows, and the bandwidth budget
// splits a delta - so the row that puts a part in `Workspace` can arrive a tick
// before the row that says where it is. In between, the client's own
// `scene::SyncRendered` reaches it and it draws at the identity: a part at the
// origin, then a jump. `examples/Slide.luau` shows it on every block it spawns.
//
// So an arriving entity is unparented until the tick that made it is whole,
// which is this module's version of what every Roblox script already does: set
// the properties, then set `Parent`.
TEST_CASE("a spawned entity is not put in the tree until its tick is whole", "[replication]") {
	Pair pair;
	const Entity room = pair.Server.Create();
	pair.Server.Set<Spot>(room, Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());
	REQUIRE(pair.Client.Alive(room));

	// **The parent is a node of the tree, because `SetParent` refuses one that
	// is not.** In a real world it is `Workspace` or something under it and it
	// has a `Hierarchy` by construction; here the fixture's entities are bare,
	// so the component is put on by hand rather than the case quietly testing a
	// refusal.
	pair.Client.Set<engine::ecs::Hierarchy>(room, engine::ecs::Hierarchy{});

	// A handle the client has never seen, minted by the server so it is shaped
	// like one the authority would issue.
	const Entity child = pair.Server.Create();
	const uint64_t tick = pair.Now + 1;

	REQUIRE(pair.Replica_.Receive(pair.Client, replication_test::Spawn(tick, child)) == ApplyStatus::Ok);
	REQUIRE(pair.Client.Alive(child));

	// Part zero of the tick: it says where the entity goes and the tick is not
	// finished, so the rest of what it is - its transform, its size, its colour
	// - has not arrived.
	REQUIRE(
		pair.Replica_.Receive(pair.Client, replication_test::ParentPart(tick, 0, false, child, room)) ==
		ApplyStatus::Ok
	);

	// **Not in the tree.** This is the whole fix: nothing walks to it, so
	// nothing draws it, so there is no frame of it at the origin.
	CHECK(pair.Client.ParentOf(child) == engine::ecs::NULL_ENTITY);

	// The last part completes the tick.
	REQUIRE(
		pair.Replica_.Receive(pair.Client, replication_test::ParentPart(tick, 1, true, Entity{}, Entity{})) ==
		ApplyStatus::Ok
	);

	// And now it is where the server put it.
	CHECK(pair.Client.ParentOf(child) == room);
}

// The budget may leave some of an entity's rows for later ticks, and each of those
// ticks is whole. What is in the tree has every row the server has for it, because
// a script acts on an instance the moment it sees one.
TEST_CASE("a spawned entity is not put in the tree before all of its rows", "[replication]") {
	AuthoritySettings settings;
	settings.BytesPerTick = 424;
	settings.ChunkBytes = 212;
	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	for (const char *name : {"ecs.Hierarchy", "replication_test.Spot", "replication_test.Marked"})
		pair.Authority_.Replicate(Name(name), ChangeDetection::Signature);
	const Entity room = pair.Server.Create();
	pair.Server.Set(room, engine::ecs::Hierarchy{});
	pair.Server.Set(room, Spot{});
	REQUIRE(pair.Join());

	std::vector<Entity> made;
	for (int index = 0; index < 60; index++) {
		const Entity child = pair.Server.Create();
		pair.Server.Set(child, engine::ecs::Hierarchy{});
		REQUIRE(pair.Server.SetParent(child, room));
		pair.Server.Set(child, Spot{1.0f, 2.0f});
		pair.Server.Set(child, Marked{7});
		made.push_back(child);
	}

	const bool lossy = GENERATE(false, true);
	CAPTURE(lossy);
	uint32_t sent = 0;
	size_t shown = 0;
	int ticks = 0;
	for (; ticks < 600 && shown < made.size(); ticks++) {
		// Only values can be lost. What was created goes on the reliable channel.
		pair.Tick([&](size_t index) {
			const auto kind =
				engine::replication::PeekMessageKind(pair.Authority_.Outgoing(pair.Handle)[index]);
			return lossy && kind == engine::replication::MessageKind::Delta &&
				   Random::Float(sent++, 7) < 0.3f;
		});
		shown = 0;
		for (const Entity child : made) {
			if (!pair.Client.Alive(child) || pair.Client.ParentOf(child) == Entity{}) continue;
			shown++;
			CHECK(pair.Client.Has<Spot>(child));
			CHECK(pair.Client.Has<Marked>(child));
		}
	}
	CHECK(shown == made.size());
	CHECK(ticks > 3);
}

// **A bound, because content that never appears is worse than content that
// appears in two steps.** The release is meant to come from a tick completing;
// if partial deltas keep arriving and none ever does, holding for ever would
// turn a bandwidth problem into a missing object with nothing to say so.
TEST_CASE("an entity held too long is shown anyway", "[replication]") {
	Pair pair;
	const Entity room = pair.Server.Create();
	pair.Server.Set<Spot>(room, Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());
	pair.Client.Set<engine::ecs::Hierarchy>(room, engine::ecs::Hierarchy{});

	const Entity child = pair.Server.Create();
	const uint64_t tick = pair.Now + 1;

	REQUIRE(pair.Replica_.Receive(pair.Client, replication_test::Spawn(tick, child)) == ApplyStatus::Ok);
	REQUIRE(
		pair.Replica_.Receive(pair.Client, replication_test::ParentPart(tick, 0, false, child, room)) ==
		ApplyStatus::Ok
	);
	CHECK(pair.Client.ParentOf(child) == engine::ecs::NULL_ENTITY);

	// Nothing ever completes. Every one of these is a part of a later tick that
	// says nothing about the child.
	for (uint16_t part = 1; part <= 130; part++) {
		(void)pair.Replica_.Receive(
			pair.Client, replication_test::ParentPart(tick + part, 0, false, Entity{}, Entity{})
		);
	}

	CHECK(pair.Client.ParentOf(child) == room);
}

// The bandwidth budget orders rows by what they are worth and not by the tree, so
// a child's parent can arrive a whole tick before the parent's own row does. That
// tick is acknowledged, so nobody sends the child's again.
TEST_CASE("a child waits for a parent whose own row comes in a later tick", "[replication]") {
	Pair pair;
	const Entity room = pair.Server.Create();
	pair.Server.Set<Spot>(room, Spot{1.0f, 0.0f});
	REQUIRE(pair.Join());
	pair.Client.Set<engine::ecs::Hierarchy>(room, engine::ecs::Hierarchy{});

	const Entity model = pair.Server.Create();
	const Entity child = pair.Server.Create();
	uint64_t tick = pair.Now + 1;
	const auto receive = [&](const std::vector<std::byte> &message) {
		REQUIRE(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Ok);
	};
	const auto parent = [&](Entity entity, Entity under) {
		receive(replication_test::ParentPart(tick++, 0, true, entity, under));
	};
	receive(replication_test::Spawn(tick, model));
	receive(replication_test::Spawn(tick, child));

	// One part, and more parts than an arrival is held for.
	const uint16_t parts = GENERATE(as<uint16_t>{}, 1, 32);
	for (uint16_t part = 0; part < parts; part++) {
		const bool names = part == parts / 8;
		receive(
			replication_test::ParentPart(
				tick, part, part + 1 == parts, names ? child : Entity{}, names ? model : Entity{}
			)
		);
	}
	tick++;
	CHECK(pair.Replica_.Applied() == tick - 1);
	CHECK(pair.Client.ParentOf(child) == Entity{});
	CHECK(pair.Replica_.Stats().Waiting == 1);

	SECTION("and goes under it then") {
		parent(Entity{}, Entity{});
		CHECK(pair.Client.ParentOf(child) == Entity{});
		parent(model, room);
		CHECK(pair.Client.ParentOf(model) == room);
		CHECK(pair.Client.ParentOf(child) == model);
	}
	SECTION("unless it has been sent somewhere else since") {
		parent(child, room);
		CHECK(pair.Client.ParentOf(child) == room);
		parent(model, room);
		CHECK(pair.Client.ParentOf(child) == room);
	}
	SECTION("or one of the two is gone") {
		engine::replication::Structure structure;
		structure.Tick = tick;
		structure.Destroyed.push_back(GENERATE(true, false) ? model : child);
		engine::core::ByteWriter message;
		WriteMessage(message, structure);
		receive({message.Bytes().begin(), message.Bytes().end()});
	}
	CHECK(pair.Replica_.Stats().Waiting == 0);
	CHECK(pair.Replica_.Stats().Orphaned == 0);
}

TEST_CASE("an arrival moved before its tick is whole goes where it was moved", "[replication]") {
	Pair pair;
	const Entity first = pair.Server.Create();
	const Entity second = pair.Server.Create();
	for (const Entity entity : {first, second})
		pair.Server.Set<Spot>(entity, Spot{});
	REQUIRE(pair.Join());
	for (const Entity entity : {first, second})
		pair.Client.Set<engine::ecs::Hierarchy>(entity, engine::ecs::Hierarchy{});
	pair.Client.ObserveTree();

	const Entity child = pair.Server.Create();
	const uint64_t tick = pair.Now + 1;
	const Entity moved = GENERATE(true, false) ? second : Entity{};
	for (const std::vector<std::byte> &message :
		 {replication_test::Spawn(tick, child),
		  replication_test::ParentPart(tick, 0, false, child, first),
		  replication_test::ParentPart(tick + 1, 0, false, child, moved)})
		REQUIRE(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Ok);
	CHECK(pair.Client.ParentOf(child) == Entity{});
	REQUIRE(
		pair.Replica_.Receive(
			pair.Client, replication_test::ParentPart(tick + 1, 1, true, Entity{}, Entity{})
		) == ApplyStatus::Ok
	);
	CHECK(pair.Client.ParentOf(child) == moved);

	// Whoever watches the tree hears where it went, and nothing of the holding.
	std::vector<engine::ecs::TreeChange> heard;
	pair.Client.TakeTreeChanges(heard);
	REQUIRE(heard.size() == (moved == Entity{} ? 0 : 1));
	if (!heard.empty()) {
		CHECK(heard.front().From == Entity{});
		CHECK(heard.front().To == moved);
	}
}

TEST_CASE(
	"input consumption uses the client clock and is carried by complete updates", "[replication][input-clock]"
) {
	Pair pair;
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 0});
	REQUIRE(pair.Join());
	engine::core::ByteWriter input;
	WriteMessage(input, engine::replication::Input{900, {std::byte{1}}});
	REQUIRE(pair.Authority_.Receive(pair.Handle, input.Bytes()));
	pair.Tick();
	CHECK(pair.Replica_.ConsumedInput() == 0);
	pair.Authority_.ClearInputs(pair.Handle);
	CHECK(pair.Authority_.StatusOf(pair.Handle).ConsumedInput == 900);
	pair.Tick([](size_t) { return true; });
	CHECK(pair.Replica_.ConsumedInput() == 0);
	engine::core::ByteWriter snapshot;
	REQUIRE(pair.Server.Save(snapshot));
	engine::replication::SnapshotChunk chunk;
	chunk.Tick = ++pair.Now;
	chunk.Bytes = engine::replication::PackSnapshot(snapshot.Bytes());
	chunk.TotalBytes = static_cast<uint32_t>(chunk.Bytes.size());
	engine::core::ByteWriter replacement;
	WriteMessage(replacement, chunk);
	REQUIRE(pair.Replica_.Receive(pair.Client, replacement.Bytes()) == ApplyStatus::Ok);
	// This local fixture snapshot was never issued by the authority.
	CHECK_FALSE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	CHECK(pair.Replica_.ConsumedInput() == 0);
	pair.Tick();
	CHECK(pair.Replica_.ConsumedInput() == 900);
	CHECK(pair.Replica_.Applied() < 900);
	pair.Tick();
	CHECK(pair.Authority_.Outgoing(pair.Handle).empty());

	engine::replication::Delta first;
	first.Tick = pair.Now + 10;
	first.ConsumedInput = 905;
	first.Final = false;
	engine::core::ByteWriter message;
	WriteMessage(message, first);
	CHECK(pair.Replica_.Receive(pair.Client, message.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Replica_.ConsumedInput() == 900);
	auto final = first;
	final.Final = true;
	final.Part = 1;
	final.ConsumedInput = 999;
	engine::core::ByteWriter wrong;
	WriteMessage(wrong, final);
	CHECK(pair.Replica_.Receive(pair.Client, wrong.Bytes()) == ApplyStatus::Malformed);
	CHECK(pair.Replica_.ConsumedInput() == 900);
	final.ConsumedInput = 905;
	engine::core::ByteWriter last;
	WriteMessage(last, final);
	CHECK(pair.Replica_.Receive(pair.Client, last.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Replica_.ConsumedInput() == 905);
}

TEST_CASE("quiet signatures reuse source evidence and resume signing on writes", "[replication][signature]") {
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Spot"), ChangeDetection::Signature);
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 2});
	REQUIRE(pair.Join());
	pair.Tick();
	pair.Tick();
	CHECK(pair.Authority_.Stats().SignedRows == 0);
	CHECK(pair.Authority_.Stats().SignedBytes == 0);
	CHECK(pair.Authority_.Stats().ReusedSignatures > 0);
	pair.Server.Set(entity, Spot{3, 4});
	pair.Tick();
	CHECK(pair.Authority_.Stats().SignedRows == 1);
	CHECK(pair.Authority_.Stats().SignedBytes == sizeof(Spot));
	CHECK(pair.Client.Get<Spot>(entity)->X == 3);
	pair.Tick();
	CHECK(pair.Authority_.Stats().SignedRows == 0);
}

TEST_CASE(
	"publication sees retained and query writes after dirty history is cleared", "[replication][signature]"
) {
	const auto detection = GENERATE(ChangeDetection::Observed, ChangeDetection::Signature);
	const int exposure = GENERATE(0, 1, 2, 3);
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Spot"), detection);
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 2});
	Spot *retained = nullptr;
	if (exposure == 0) retained = pair.Server.GetMutable<Spot>(entity);
	REQUIRE(pair.Join());
	pair.Tick();
	pair.Server.ClearChanges();
	if (exposure == 0) retained->X = 7;
	if (exposure == 1) pair.Server.Each<Spot>([](Entity, Spot &value) { value.X = 7; });
	if (exposure == 2)
		pair.Server.EachBatch<Spot>([](size_t rows, Spot *values) {
			for (size_t row = 0; row < rows; ++row)
				values[row].X = 7;
		});
	if (exposure == 3) pair.Server.EachParallel<Spot>([](Entity, Spot &value) { value.X = 7; }, 1);
	pair.Tick();
	CHECK(pair.Client.Get<Spot>(entity)->X == 7);
	pair.Server.Set(entity, Spot{9, 2});
	pair.Server.ClearChanges();
	pair.Tick();
	CHECK(pair.Client.Get<Spot>(entity)->X == 9);
}

TEST_CASE(
	"a column somebody holds a pointer to sends the rows that moved, whatever becomes of its rows",
	"[replication][signature]"
) {
	const auto detection = GENERATE(ChangeDetection::Observed, ChangeDetection::Signature);
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Spot"), detection);
	pair.Authority_.Replicate(Name("replication_test.Marked"));
	std::vector<Entity> rows;
	const auto add = [&](float x) {
		rows.push_back(pair.Server.Create());
		pair.Server.Set(rows.back(), Spot{x, 0});
	};
	for (int row = 0; row < 300; ++row)
		add(float(row));
	// From here on a write may come without a word, so every row is read in every tick.
	pair.Server.Each<Spot>([](Entity, Spot &) {});
	REQUIRE(pair.Join());

	uint32_t turn = 1;
	const auto random = [&](size_t below) {
		turn = turn * 1664525u + 1013904223u;
		return size_t(turn >> 8) % below;
	};
	size_t moves = 0;
	for (int tick = 0; tick < 240; ++tick) {
		// Quiet ticks between the others, and now and then one where rows change places.
		const int kind = tick % 6;
		if (kind == 1 || kind == 2 || kind == 4) {
			const size_t from = random(rows.size()), step = 1 + random(40);
			size_t at = 0;
			pair.Server.Each<Spot>([&](Entity, Spot &spot) {
				if (at++ >= from && at % step == 0) spot.Y += 1;
			});
		}
		if (kind == 2) {
			// A row may go back to what it was two ticks ago.
			pair.Server.Set(rows[random(rows.size())], Spot{1, 0});
			pair.Server.Set(rows[random(rows.size())], Spot{1, 0});
		}
		if (kind == 4 && tick % 4 == 0) {
			// Changed and moved to another table in the same tick, with nothing said of the value.
			const Entity mover = rows[random(rows.size())];
			pair.Server.GetMutable<Spot>(mover)->X += 0.5f;
			if (pair.Server.Has<Marked>(mover))
				pair.Server.Remove<Marked>(mover);
			else
				pair.Server.Set(mover, Marked{uint8_t(tick)});
			++moves;
		}
		if (kind == 5 && tick % 4 == 1) {
			const size_t gone = random(rows.size());
			pair.Server.Destroy(rows[gone]);
			rows.erase(rows.begin() + ptrdiff_t(gone));
			add(float(tick));
			++moves;
		}
		pair.Tick();
		size_t wrong = 0;
		for (const Entity row : rows) {
			const Spot *here = pair.Server.Get<Spot>(row), *there = pair.Client.Get<Spot>(row);
			wrong += there == nullptr || here->X != there->X || here->Y != there->Y;
		}
		INFO("tick " << tick);
		REQUIRE(wrong == 0);
		if (kind == 0) CHECK(pair.Authority_.Stats().SignedRows == rows.size());
	}
	CHECK(moves > 20);
}

TEST_CASE("observed publication recovers writes cleared before survey", "[replication][observed]") {
	Pair pair;
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 2});
	REQUIRE(pair.Join());
	pair.Tick();
	pair.Server.Set(entity, Spot{8, 2});
	pair.Server.ClearChanges();
	pair.Tick();
	CHECK(pair.Client.Get<Spot>(entity)->X == 8);
}

TEST_CASE(
	"signature reuse invalidates on snapshot replacement and world switches", "[replication][signature]"
) {
	const bool apply = GENERATE(false, true);
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Spot"), ChangeDetection::Signature);
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 2});
	REQUIRE(pair.Join());
	pair.Tick();
	Store replacement("replacement");
	const Entity replacementEntity = replacement.Create();
	REQUIRE(entity == replacementEntity);
	replacement.Set(entity, Spot{11, 2});
	engine::core::ByteWriter image;
	REQUIRE(replacement.Save(image));
	engine::core::ByteReader reader(image.Bytes());
	REQUIRE(
		(apply ? pair.Server.Apply(reader, engine::ecs::ApplyMode::Authoritative) : pair.Server.Load(reader))
	);
	pair.Tick();
	CHECK(pair.Authority_.Stats().SignedRows == 1);
	CHECK(pair.Client.Get<Spot>(entity)->X == 11);
	pair.Tick();
	CHECK(pair.Authority_.Stats().SignedRows == 0);
	replacement.Set(entity, Spot{17, 2});
	pair.Authority_.Publish(replacement, ++pair.Now);
	CHECK(pair.Authority_.Stats().SignedRows == 1);
	for (const auto &message : pair.Authority_.Outgoing(pair.Handle))
		REQUIRE(pair.Replica_.Receive(pair.Client, message) != ApplyStatus::Malformed);
	CHECK(pair.Client.Get<Spot>(entity)->X == 17);
}

TEST_CASE("same-tick publications recover loss and ignore old acknowledgements", "[replication][same-tick]") {
	Pair pair;
	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1, 0});
	REQUIRE(pair.Join());
	const uint64_t tick = pair.Now;
	const auto deliver = [&] {
		for (const auto &message : pair.Authority_.Outgoing(pair.Handle))
			CHECK(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Ok);
	};
	pair.Server.Set<Spot>(entity, Spot{2, 0});
	pair.Authority_.Publish(pair.Server, tick);
	deliver();
	const auto oldAck = pair.Replica_.Acknowledge();
	const uint64_t oldRevision = pair.Replica_.PublicationRevision();
	pair.Server.ClearChanges();

	pair.Server.Set<Spot>(entity, Spot{3, 0});
	pair.Authority_.Publish(pair.Server, tick);
	const auto outgoing = pair.Authority_.Outgoing(pair.Handle);
	const std::vector<std::vector<std::byte>> lost(outgoing.begin(), outgoing.end());
	pair.Server.ClearChanges();
	REQUIRE(pair.Authority_.Receive(pair.Handle, oldAck));
	pair.Authority_.Publish(pair.Server, tick);
	REQUIRE_FALSE(pair.Authority_.Outgoing(pair.Handle).empty());
	deliver();
	REQUIRE(pair.Client.Get<Spot>(entity));
	CHECK(pair.Client.Get<Spot>(entity)->X == 3);
	CHECK(pair.Replica_.Applied() == tick);
	CHECK(pair.Replica_.PublicationRevision() > oldRevision);
	for (const auto &message : lost)
		CHECK(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Stale);
	CHECK(pair.Client.Get<Spot>(entity)->X == 3);
	REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	pair.Authority_.Publish(pair.Server, tick);
	CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
}

TEST_CASE("same-tick multipart publications keep separate part sets", "[replication][same-tick]") {
	Pair pair;
	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1, 0});
	REQUIRE(pair.Join());
	const uint64_t tick = pair.Replica_.Applied();
	const uint64_t revision = pair.Replica_.PublicationRevision();
	engine::replication::Delta first;
	first.Tick = tick;
	first.Revision = revision + 1;
	first.Final = false;
	engine::core::ByteWriter encoded;
	engine::replication::WriteMessage(encoded, first);
	CHECK(pair.Replica_.Receive(pair.Client, encoded.Bytes()) == ApplyStatus::Ok);
	first.Revision++;
	first.Part = 1;
	first.Final = true;
	encoded = engine::core::ByteWriter{};
	engine::replication::WriteMessage(encoded, first);
	CHECK(pair.Replica_.Receive(pair.Client, encoded.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Replica_.PublicationRevision() == revision);
	first.Part = 0;
	first.Final = false;
	encoded = engine::core::ByteWriter{};
	engine::replication::WriteMessage(encoded, first);
	CHECK(pair.Replica_.Receive(pair.Client, encoded.Bytes()) == ApplyStatus::Ok);
	CHECK(pair.Replica_.PublicationRevision() == revision + 2);
}

TEST_CASE(
	"component removals recover after loss without removing client-only rows",
	"[replication][same-tick][removal]"
) {
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Tag"), ChangeDetection::Signature);
	pair.Authority_.Replicate(Name("replication_test.Marked"), ChangeDetection::Signature);
	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1, 0});
	pair.Server.Set<Tag>(entity, Tag{});
	pair.Server.Set<Marked>(entity, Marked{4});
	REQUIRE(pair.Join());
	pair.Client.Set<Secret>(entity, Secret{99});
	pair.Server.Remove<Spot>(entity);
	pair.Server.Remove<Tag>(entity);
	pair.Authority_.Publish(pair.Server, pair.Now);
	pair.Server.ClearChanges();
	pair.Authority_.Publish(pair.Server, pair.Now);
	for (const auto &message : pair.Authority_.Outgoing(pair.Handle))
		CHECK(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Ok);
	CHECK_FALSE(pair.Client.Has<Spot>(entity));
	CHECK_FALSE(pair.Client.Has<Tag>(entity));
	REQUIRE(pair.Client.Get<Secret>(entity));
	CHECK(pair.Client.Get<Secret>(entity)->Value == 99);
	REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	pair.Authority_.Publish(pair.Server, pair.Now);
	CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
	pair.Server.Set<Spot>(entity, Spot{7, 0});
	pair.Authority_.Publish(pair.Server, pair.Now);
	for (const auto &message : pair.Authority_.Outgoing(pair.Handle))
		CHECK(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Ok);
	REQUIRE(pair.Client.Get<Spot>(entity));
	CHECK(pair.Client.Get<Spot>(entity)->X == 7);
}

TEST_CASE(
	"resource removals recover at one tick and refuse stale resurrection",
	"[replication][same-tick][resource]"
) {
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Secret"), ChangeDetection::Observed, true);
	const Entity entity = pair.Server.Create();
	pair.Server.Set<Spot>(entity, Spot{1, 0});
	pair.Server.SetResource(Secret{4});
	REQUIRE(pair.Join());
	pair.Client.SetResource(Marked{7});
	const uint64_t tick = pair.Now;
	const uint64_t oldRevision = pair.Replica_.PublicationRevision();
	const auto oldAck = pair.Replica_.Acknowledge();
	engine::core::ByteWriter snapshot;
	REQUIRE(pair.Server.Save(snapshot));
	engine::replication::SnapshotChunk preface;
	preface.Stage = engine::replication::SnapshotStage::Preface;
	preface.Tick = tick;
	preface.Revision = oldRevision;
	preface.Bytes = engine::replication::PackSnapshot(snapshot.Bytes());
	preface.TotalBytes = static_cast<uint32_t>(preface.Bytes.size());

	pair.Server.RemoveResource<Secret>();
	pair.Authority_.Publish(pair.Server, tick);
	const auto outgoing = pair.Authority_.Outgoing(pair.Handle);
	const std::vector<std::vector<std::byte>> lost(outgoing.begin(), outgoing.end());
	REQUIRE_FALSE(lost.empty());
	pair.Server.ClearChanges();
	REQUIRE(pair.Authority_.Receive(pair.Handle, oldAck));
	pair.Authority_.Publish(pair.Server, tick);
	for (const auto &message : pair.Authority_.Outgoing(pair.Handle))
		REQUIRE(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Ok);
	CHECK(pair.Client.Resource<Secret>() == nullptr);
	REQUIRE(pair.Client.Resource<Marked>());
	CHECK(pair.Client.Resource<Marked>()->Value == 7);

	engine::core::ByteWriter message;
	WriteMessage(message, preface);
	CHECK(pair.Replica_.Receive(pair.Client, message.Bytes()) == ApplyStatus::Stale);
	for (const auto &bytes : lost)
		CHECK(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Stale);
	CHECK(pair.Client.Resource<Secret>() == nullptr);
	REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	pair.Authority_.Publish(pair.Server, tick);
	CHECK(pair.Authority_.Outgoing(pair.Handle).empty());

	pair.Server.SetResource(Secret{9});
	pair.Authority_.Publish(pair.Server, tick);
	for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
		REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
	REQUIRE(pair.Client.Resource<Secret>());
	CHECK(pair.Client.Resource<Secret>()->Value == 9);
}

TEST_CASE(
	"same-world signing shares current bytes and keeps independent histories", "[replication][signature]"
) {
	Pair first;
	Pair second;
	first.Authority_.Replicate(Name("replication_test.Spot"), ChangeDetection::Signature);
	second.Authority_.Replicate(Name("replication_test.Spot"), ChangeDetection::Signature);
	const Entity entity = first.Server.Create();
	first.Server.Set(entity, Spot{1, 2});
	first.Server.Set(entity, Secret{5});
	REQUIRE(first.Join());
	uint64_t tick = first.Now;
	const auto deliver = [&](Pair &pair) {
		for (const auto &message : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, message) == ApplyStatus::Ok);
		const auto ack = pair.Replica_.Acknowledge();
		if (!ack.empty()) pair.Authority_.Receive(pair.Handle, ack);
	};
	for (int attempt = 0; attempt < 64 && !second.Replica_.Joined(); ++attempt) {
		second.Authority_.Publish(first.Server, ++tick);
		deliver(second);
	}
	REQUIRE(second.Replica_.Joined());
	first.Server.Set(entity, Spot{3, 2});
	first.Authority_.Publish(first.Server, ++tick);
	deliver(first);
	REQUIRE(first.Client.Get<Spot>(entity)->X == 3);
	REQUIRE(second.Client.Get<Spot>(entity)->X == 1);
	first.Server.ClearChanges();

	// The second observer moves existing rows. Both authorities must finish
	// observation setup before either borrows the signed column.
	second.Authority_.Replicate(Name("replication_test.Secret"), ChangeDetection::Observed);
	const auto publish = [&] {
		std::array<Authority::PublishRequest, 2> requests{
			Authority::PublishRequest{first.Authority_, first.Server, ++tick},
			Authority::PublishRequest{second.Authority_, first.Server, tick},
		};
		REQUIRE(Authority::PublishMany(requests) == 2);
		deliver(first);
		deliver(second);
	};
	publish();
	CHECK(first.Client.Get<Spot>(entity)->X == 3);
	CHECK(second.Client.Get<Spot>(entity)->X == 3);
	CHECK(first.Authority_.Stats().SignedRows + second.Authority_.Stats().SignedRows <= 1);
	first.Server.Set(entity, Spot{4, 2});
	publish();
	CHECK(first.Authority_.Stats().SignedRows + second.Authority_.Stats().SignedRows == 1);
	CHECK(first.Client.Get<Spot>(entity)->X == 4);
	CHECK(second.Client.Get<Spot>(entity)->X == 4);

	// The second one reads the column itself, then takes a value from the first, then reads
	// again what it had read before.
	Spot *const held = first.Server.GetMutable<Spot>(entity);
	const auto alone = [&](float x) {
		held->X = x;
		second.Authority_.Publish(first.Server, ++tick);
		deliver(second);
		CHECK(second.Client.Get<Spot>(entity)->X == x);
	};
	alone(5);
	alone(5);
	held->X = 6;
	publish();
	CHECK(second.Client.Get<Spot>(entity)->X == 6);
	alone(5);
}

TEST_CASE(
	"delayed oversized snapshots hold newer deltas until baseline acknowledgement",
	"[replication][snapshot-changes]"
) {
	AuthoritySettings settings;
	settings.ChunkBytes = 512;
	settings.ChunksPerTick = 1;
	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));
	pair.Authority_.Replicate(Name("replication_test.SnapshotPayload"));
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 0});
	pair.Server.Set(entity, SnapshotPayload{});
	REQUIRE(pair.Join());
	pair.Server.GetMutable<SnapshotPayload>(entity)->Bytes[0] = 'b';
	pair.Tick();

	std::vector<std::vector<std::byte>> delayed;
	std::vector<std::byte> refused;
	for (size_t attempt = 0; attempt < 64; ++attempt) {
		pair.Authority_.Publish(pair.Server, pair.Now);
		const auto outgoing = pair.Authority_.Outgoing(pair.Handle);
		if (attempt == 0) {
			REQUIRE(outgoing.size() == 1);
			refused = outgoing.front();
			pair.Authority_.Unsent(pair.Handle, 0);
			pair.Server.ClearChanges();
			continue;
		}
		if (attempt == 1) {
			REQUIRE(outgoing.size() == 1);
			CHECK(outgoing.front() == refused);
		}
		for (const auto &bytes : outgoing) {
			engine::core::ByteReader reader(bytes);
			engine::replication::Message message;
			REQUIRE(engine::replication::ReadMessage(reader, message));
			CHECK(message.Kind == engine::replication::MessageKind::SnapshotChunk);
			delayed.push_back(bytes);
		}
		pair.Server.ClearChanges();
		if (pair.Authority_.StatusOf(pair.Handle).SnapshotRemaining == 0) break;
	}
	REQUIRE_FALSE(delayed.empty());
	pair.Server.Set(entity, Spot{3, 0});
	for (size_t attempt = 0; attempt < 3; ++attempt) {
		pair.Authority_.Publish(pair.Server, pair.Now);
		CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
		pair.Server.ClearChanges();
	}
	CHECK(pair.Client.Get<Spot>(entity)->X == 1);
	for (const auto &bytes : delayed)
		REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
	REQUIRE(pair.Client.Get<SnapshotPayload>(entity));
	CHECK(pair.Client.Get<SnapshotPayload>(entity)->Bytes[0] == 'b');
	REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	pair.Authority_.Publish(pair.Server, pair.Now);
	for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
		REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
	CHECK(pair.Client.Get<Spot>(entity)->X == 3);
}

TEST_CASE(
	"world resources compare once while quiet joins and retained writes still deliver",
	"[replication][resource]"
) {
	Pair first;
	Pair second;
	first.Authority_.Replicate(Name("replication_test.CountedResource"), ChangeDetection::Observed, true);
	second.Authority_.Replicate(Name("replication_test.CountedResource"), ChangeDetection::Observed, true);
	first.Server.SetResource(CountedResource{1});
	const Entity entity = first.Server.Create();
	first.Server.Set(entity, Spot{1, 0});
	REQUIRE(first.Join());
	uint64_t tick = first.Now;
	const auto deliver = [&](Pair &pair) {
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
		const auto ack = pair.Replica_.Acknowledge();
		if (!ack.empty()) REQUIRE(pair.Authority_.Receive(pair.Handle, ack));
	};
	for (int attempt = 0; attempt < 64 && !second.Replica_.Joined(); ++attempt) {
		second.Authority_.Publish(first.Server, ++tick);
		deliver(second);
	}
	REQUIRE(second.Replica_.Joined());
	const auto publish = [&] {
		std::array<Authority::PublishRequest, 2> requests{
			Authority::PublishRequest{first.Authority_, first.Server, ++tick},
			Authority::PublishRequest{second.Authority_, first.Server, tick},
		};
		REQUIRE(Authority::PublishMany(requests) == 2);
	};
	publish();
	deliver(first);
	deliver(second);
	ResourceWrites = 0;
	publish();
	CHECK(ResourceWrites == 1);
	CHECK(first.Authority_.Outgoing(first.Handle).empty());
	CHECK(second.Authority_.Outgoing(second.Handle).empty());

	auto *retained = first.Server.ResourceMutable<CountedResource>();
	REQUIRE(retained);
	for (const uint32_t value : {7u, 9u}) {
		retained->Value = value;
		first.Server.ClearChanges();
		ResourceWrites = 0;
		publish();
		CHECK(ResourceWrites == 1);
		deliver(first);
		deliver(second);
		REQUIRE(first.Client.Resource<CountedResource>());
		REQUIRE(second.Client.Resource<CountedResource>());
		CHECK(first.Client.Resource<CountedResource>()->Value == value);
		CHECK(second.Client.Resource<CountedResource>()->Value == value);
	}
	publish();
	CHECK(first.Authority_.Outgoing(first.Handle).empty());
	CHECK(second.Authority_.Outgoing(second.Handle).empty());

	Store lateWorld("late-resource-client");
	Replica late;
	const ClientId lateHandle = first.Authority_.Admit();
	for (int attempt = 0; attempt < 64 && !late.Joined(); ++attempt) {
		publish();
		deliver(first);
		deliver(second);
		for (const auto &bytes : first.Authority_.Outgoing(lateHandle))
			REQUIRE(late.Receive(lateWorld, bytes) == ApplyStatus::Ok);
		const auto ack = late.Acknowledge();
		if (!ack.empty()) REQUIRE(first.Authority_.Receive(lateHandle, ack));
	}
	REQUIRE(late.Joined());
	REQUIRE(lateWorld.Resource<CountedResource>());
	CHECK(lateWorld.Resource<CountedResource>()->Value == 9);
}

TEST_CASE("rows tagged for the world's own use are not surveyed again", "[replication][survey]") {
	Pair pair;
	std::vector<Entity> spots;
	for (int at = 0; at < 40; at++) {
		spots.push_back(pair.Server.Create());
		pair.Server.Set(spots.back(), Spot{static_cast<float>(at), 0});
	}
	REQUIRE(pair.Join());
	pair.Tick();

	// `Secret` is nobody's business here, so rows that move between tables over
	// it are the rows of last time, and what they hold still goes out.
	for (int round = 1; round <= 3; round++) {
		const uint64_t layout = pair.Server.LayoutRevision();
		for (size_t at = 0; at < spots.size(); at += 2) {
			if (round % 2 != 0)
				pair.Server.Set(spots[at], Secret{round});
			else
				pair.Server.Remove<Secret>(spots[at]);
		}
		pair.Server.Set(spots[1], Spot{100.0f + static_cast<float>(round), 0});
		REQUIRE(pair.Server.LayoutRevision() != layout);
		pair.Tick();
		CHECK(pair.Authority_.Stats().BearingRows == 0);
		REQUIRE(pair.Client.Get<Spot>(spots[1]) != nullptr);
		CHECK(pair.Client.Get<Spot>(spots[1])->X == 100.0f + static_cast<float>(round));
	}

	// A row that comes, one that goes and one that stops carrying it are seen.
	const Entity late = pair.Server.Create();
	pair.Server.Set(late, Spot{7, 0});
	pair.Tick();
	CHECK(pair.Authority_.Stats().BearingRows == 41);
	CHECK(pair.Client.Get<Spot>(late) != nullptr);
	pair.Server.Destroy(late);
	pair.Tick();
	CHECK(pair.Authority_.Stats().BearingRows == 40);
	CHECK_FALSE(pair.Client.Alive(late));
	pair.Server.Remove<Spot>(spots[0]);
	pair.Tick();
	CHECK(pair.Authority_.Stats().BearingRows == 39);
	CHECK(pair.Authority_.Stats().Forgotten == 1);
	pair.Server.Set(spots[3], engine::ecs::ClientLocal{});
	pair.Tick();
	CHECK(pair.Authority_.Stats().BearingRows == 39);
	CHECK(pair.Authority_.Stats().Forgotten == 1);
}

TEST_CASE(
	"same-world surveys collect once across different component lists and orders", "[replication][survey]"
) {
	Pair first;
	Pair second;
	Pair third;
	first.Authority_.Replicate(Name("replication_test.Tag"), ChangeDetection::Signature);
	second.Authority_ = Authority{};
	second.Handle = second.Authority_.Admit();
	second.Authority_.Replicate(Name("replication_test.Tag"), ChangeDetection::Signature);
	second.Authority_.Replicate(Name("replication_test.Spot"));
	third.Authority_ = Authority{};
	third.Handle = third.Authority_.Admit();
	third.Authority_.Replicate(Name("replication_test.Secret"));
	const Entity spot = first.Server.Create();
	const Entity secret = first.Server.Create();
	first.Server.Set(spot, Spot{2, 0});
	first.Server.Set(spot, Tag{});
	first.Server.Set(secret, Secret{11});
	size_t selected = 0;
	second.Authority_.SetInterestBatch(
		[&](ClientId, const Store &, std::span<const Entity> candidates, std::span<uint8_t> accepted) {
			CHECK(candidates.size() == 1);
			if (!candidates.empty()) CHECK(candidates.front() == spot);
			++selected;
			std::fill(accepted.begin(), accepted.end(), uint8_t{1});
		}
	);
	uint64_t tick = 0;
	for (int attempt = 0; attempt < 64; ++attempt) {
		std::array<Authority::PublishRequest, 3> requests{
			Authority::PublishRequest{first.Authority_, first.Server, ++tick},
			Authority::PublishRequest{second.Authority_, first.Server, tick},
			Authority::PublishRequest{third.Authority_, first.Server, tick},
		};
		REQUIRE(Authority::PublishMany(requests) == 3);
		CHECK(first.Authority_.Stats().BearingScans == 1);
		CHECK(second.Authority_.Stats().BearingScans == 0);
		CHECK(third.Authority_.Stats().BearingScans == 0);
		for (Pair *pair : {&first, &second, &third}) {
			for (const auto &bytes : pair->Authority_.Outgoing(pair->Handle))
				REQUIRE(pair->Replica_.Receive(pair->Client, bytes) == ApplyStatus::Ok);
			const auto ack = pair->Replica_.Acknowledge();
			if (!ack.empty()) REQUIRE(pair->Authority_.Receive(pair->Handle, ack));
		}
		if (first.Replica_.Joined() && second.Replica_.Joined() && third.Replica_.Joined()) break;
	}
	REQUIRE(first.Replica_.Joined());
	REQUIRE(second.Replica_.Joined());
	REQUIRE(third.Replica_.Joined());
	CHECK(selected > 0);
	REQUIRE(second.Client.Get<Spot>(spot));
	CHECK(second.Client.Get<Spot>(spot)->X == 2);
	CHECK_FALSE(second.Client.Alive(secret));
	REQUIRE(third.Client.Get<Secret>(secret));
	CHECK(third.Client.Get<Secret>(secret)->Value == 11);
	CHECK_FALSE(third.Client.Alive(spot));
}

TEST_CASE(
	"switching a shared signature follower to observation releases the old source", "[replication][signature]"
) {
	Pair follower;
	follower.Authority_.Replicate(Name("replication_test.Spot"), ChangeDetection::Signature);
	const Entity entity = follower.Server.Create();
	follower.Server.Set(entity, Spot{1, 0});
	REQUIRE(follower.Join());
	{
		Authority source;
		source.Replicate(Name("replication_test.Spot"), ChangeDetection::Signature);
		(void)source.Admit();
		follower.Server.Set(entity, Spot{2, 0});
		std::array<Authority::PublishRequest, 2> requests{
			Authority::PublishRequest{source, follower.Server, ++follower.Now},
			Authority::PublishRequest{follower.Authority_, follower.Server, follower.Now},
		};
		REQUIRE(Authority::PublishMany(requests) == 2);
	}
	follower.Authority_.Replicate(Name("replication_test.Spot"), ChangeDetection::Observed);
	follower.Server.Set(entity, Spot{3, 0});
	Pair other;
	std::array<Authority::PublishRequest, 2> requests{
		Authority::PublishRequest{follower.Authority_, follower.Server, ++follower.Now},
		Authority::PublishRequest{other.Authority_, other.Server, follower.Now},
	};
	REQUIRE(Authority::PublishMany(requests) == 2);
	for (const auto &bytes : follower.Authority_.Outgoing(follower.Handle))
		REQUIRE(follower.Replica_.Receive(follower.Client, bytes) == ApplyStatus::Ok);
	REQUIRE(follower.Client.Get<Spot>(entity));
	CHECK(follower.Client.Get<Spot>(entity)->X == 3);
}

TEST_CASE(
	"observed publications quiesce after acknowledgement without clearing dirty rows",
	"[replication][observed][same-tick]"
) {
	const bool escaped = GENERATE(false, true);
	Pair pair;
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 0});
	REQUIRE(pair.Join());
	Spot *retained = escaped ? pair.Server.GetMutable<Spot>(entity) : nullptr;
	for (const float value : {3.0f, 7.0f}) {
		if (retained)
			retained->X = value;
		else
			pair.Server.Set(entity, Spot{value, 0});
		pair.Authority_.Publish(pair.Server, pair.Now);
		REQUIRE_FALSE(pair.Authority_.Outgoing(pair.Handle).empty());
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
		REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
		REQUIRE(pair.Client.Get<Spot>(entity));
		CHECK(pair.Client.Get<Spot>(entity)->X == value);
		for (int quiet = 0; quiet < 3; ++quiet) {
			pair.Authority_.Publish(pair.Server, pair.Now);
			CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
		}
	}
}

TEST_CASE(
	"nontrivial observed retained writes compare content and become quiet",
	"[replication][observed][same-tick]"
) {
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.SnapshotPayload"));
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, SnapshotPayload{"initial"});
	REQUIRE(pair.Join());
	auto *retained = pair.Server.GetMutable<SnapshotPayload>(entity);
	REQUIRE(retained);
	for (const std::string &value : {std::string("changed"), std::string(96, 'r')}) {
		retained->Bytes = value;
		pair.Authority_.Publish(pair.Server, pair.Now);
		CHECK(pair.Authority_.Stats().SignedRows == 1);
		CHECK(pair.Authority_.Stats().SignedBytes == sizeof(uint32_t) + value.size());
		REQUIRE_FALSE(pair.Authority_.Outgoing(pair.Handle).empty());
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
		REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
		REQUIRE(pair.Client.Get<SnapshotPayload>(entity));
		CHECK(pair.Client.Get<SnapshotPayload>(entity)->Bytes == value);
		for (int quiet = 0; quiet < 3; ++quiet) {
			pair.Authority_.Publish(pair.Server, pair.Now);
			CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
		}
	}
}

TEST_CASE(
	"a content revision signs rows without encoding them and still sends edits",
	"[replication][observed][same-tick]"
) {
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.RevisedPayload"));
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, RevisedPayload{});
	REQUIRE(pair.Join());
	auto *retained = pair.Server.GetMutable<RevisedPayload>(entity);
	REQUIRE(retained);
	for (const std::string &value : {std::string("changed"), std::string(96, 'r')}) {
		retained->Bytes = value;
		retained->Revision++;
		pair.Authority_.Publish(pair.Server, pair.Now);
		// The moved revision alone says the row changed; it is encoded only
		// to be sent.
		CHECK(pair.Authority_.Stats().SignedBytes == 0);
		REQUIRE_FALSE(pair.Authority_.Outgoing(pair.Handle).empty());
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
		REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
		REQUIRE(pair.Client.Get<RevisedPayload>(entity));
		CHECK(pair.Client.Get<RevisedPayload>(entity)->Bytes == value);
		// The pointer is still escaped, but the revision repeats: nothing is
		// encoded again and nothing is sent.
		for (int quiet = 0; quiet < 3; ++quiet) {
			pair.Authority_.Publish(pair.Server, pair.Now);
			CHECK(pair.Authority_.Stats().SignedBytes == 0);
			CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
		}
	}
}

TEST_CASE(
	"paused oversized snapshot retries recover lost chunks and acknowledgements",
	"[replication][snapshot-changes][same-tick]"
) {
	const bool loseAcknowledgement = GENERATE(false, true);
	AuthoritySettings settings;
	settings.ChunkBytes = 512;
	settings.ChunksPerTick = 1;
	settings.ResnapshotAfterTicks = 3;
	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	pair.Authority_.Replicate(Name("replication_test.Spot"));
	pair.Authority_.Replicate(Name("replication_test.SnapshotPayload"));
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 0});
	pair.Server.Set(entity, SnapshotPayload{});
	REQUIRE(pair.Join());
	pair.Server.GetMutable<SnapshotPayload>(entity)->Bytes[0] = 'b';
	pair.Tick();
	const uint64_t pausedTick = pair.Now;
	bool droppedChunk = false;
	bool wroteAfterCapture = false;
	bool retriedCompleted = false;
	std::vector<std::byte> appliedChunk;
	for (size_t attempt = 0; attempt < 96; ++attempt) {
		pair.Authority_.Publish(pair.Server, pausedTick);
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle)) {
			if (engine::replication::PeekMessageKind(bytes) !=
				engine::replication::MessageKind::SnapshotChunk)
				continue;
			if (!wroteAfterCapture) {
				pair.Server.Set(entity, Spot{7, 0});
				wroteAfterCapture = true;
			}
			if (!loseAcknowledgement && !droppedChunk) {
				droppedChunk = true;
				continue;
			}
			const auto status = pair.Replica_.Receive(pair.Client, bytes);
			CHECK((status == ApplyStatus::Ok || status == ApplyStatus::Stale));
			if (pair.Replica_.Stats().Overlays != 0) appliedChunk = bytes;
			if (status == ApplyStatus::Stale) retriedCompleted = true;
		}
		pair.Server.ClearChanges();
		if (pair.Replica_.Stats().Overlays == 0 || (loseAcknowledgement && !retriedCompleted)) continue;
		REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
		break;
	}
	REQUIRE(wroteAfterCapture);
	REQUIRE(pair.Replica_.Stats().Overlays == 1);
	CHECK(pair.Client.Get<SnapshotPayload>(entity)->Bytes[0] == 'b');
	REQUIRE_FALSE(appliedChunk.empty());
	CHECK(pair.Replica_.Receive(pair.Client, appliedChunk) == ApplyStatus::Stale);
	CHECK(pair.Replica_.Stats().Overlays == 1);
	pair.Authority_.Publish(pair.Server, pausedTick);
	for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
		CHECK(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
	CHECK(pair.Client.Get<Spot>(entity)->X == 7);
	CHECK(pair.Replica_.Applied() == pausedTick);
}

TEST_CASE(
	"shared observed gathering preserves different publication cursors", "[replication][observed][same-tick]"
) {
	Pair first;
	Pair second;
	const Entity entity = first.Server.Create();
	first.Server.Set(entity, Spot{1, 0});
	REQUIRE(first.Join());
	uint64_t tick = first.Now;
	const auto deliver = [&](Pair &pair) {
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
		const auto ack = pair.Replica_.Acknowledge();
		if (!ack.empty()) REQUIRE(pair.Authority_.Receive(pair.Handle, ack));
	};
	for (int attempt = 0; attempt < 64 && !second.Replica_.Joined(); ++attempt) {
		second.Authority_.Publish(first.Server, ++tick);
		deliver(second);
	}
	REQUIRE(second.Replica_.Joined());
	first.Server.Set(entity, Spot{5, 0});
	first.Authority_.Publish(first.Server, ++tick);
	deliver(first);
	REQUIRE(first.Client.Get<Spot>(entity)->X == 5);
	REQUIRE(second.Client.Get<Spot>(entity)->X == 1);
	std::array<Authority::PublishRequest, 2> requests{
		Authority::PublishRequest{first.Authority_, first.Server, ++tick},
		Authority::PublishRequest{second.Authority_, first.Server, tick},
	};
	REQUIRE(Authority::PublishMany(requests) == 2);
	CHECK(first.Authority_.Outgoing(first.Handle).empty());
	deliver(second);
	CHECK(second.Client.Get<Spot>(entity)->X == 5);
}

TEST_CASE(
	"unsupported nontrivial signatures cannot supply observed comparison state",
	"[replication][observed][signature]"
) {
	Pair first;
	Pair second;
	first.Authority_.Replicate(Name("replication_test.SnapshotPayload"));
	second.Authority_.Replicate(Name("replication_test.SnapshotPayload"));
	const Entity entity = first.Server.Create();
	first.Server.Set(entity, SnapshotPayload{"before"});
	REQUIRE(first.Join());
	uint64_t tick = first.Now;
	const auto deliver = [&](Pair &pair) {
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
			REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
		const auto ack = pair.Replica_.Acknowledge();
		if (!ack.empty()) REQUIRE(pair.Authority_.Receive(pair.Handle, ack));
	};
	for (int attempt = 0; attempt < 64 && !second.Replica_.Joined(); ++attempt) {
		second.Authority_.Publish(first.Server, ++tick);
		deliver(second);
	}
	REQUIRE(second.Replica_.Joined());
	auto *retained = first.Server.GetMutable<SnapshotPayload>(entity);
	REQUIRE(retained);
	const auto publish = [&] {
		std::array<Authority::PublishRequest, 2> requests{
			Authority::PublishRequest{first.Authority_, first.Server, ++tick},
			Authority::PublishRequest{second.Authority_, first.Server, tick},
		};
		REQUIRE(Authority::PublishMany(requests) == 2);
		deliver(first);
		deliver(second);
	};
	publish();
	first.Authority_.Replicate(Name("replication_test.SnapshotPayload"), ChangeDetection::Signature);
	retained->Bytes = "after";
	publish();
	REQUIRE(second.Client.Get<SnapshotPayload>(entity));
	CHECK(second.Client.Get<SnapshotPayload>(entity)->Bytes == "after");
	publish();
	CHECK(second.Authority_.Outgoing(second.Handle).empty());
}

TEST_CASE(
	"signature tags added to known entities recover loss and become quiet",
	"[replication][signature][same-tick]"
) {
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Tag"), ChangeDetection::Signature);
	const Entity entity = pair.Server.Create();
	pair.Server.Set(entity, Spot{1, 0});
	REQUIRE(pair.Join());
	CHECK_FALSE(pair.Client.Has<Tag>(entity));
	pair.Server.Set(entity, Tag{});
	pair.Authority_.Publish(pair.Server, pair.Now);
	REQUIRE_FALSE(pair.Authority_.Outgoing(pair.Handle).empty());
	CHECK_FALSE(pair.Client.Has<Tag>(entity));
	pair.Server.ClearChanges();
	pair.Authority_.Publish(pair.Server, pair.Now);
	REQUIRE_FALSE(pair.Authority_.Outgoing(pair.Handle).empty());
	for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle))
		REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
	CHECK(pair.Client.Has<Tag>(entity));
	REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	pair.Authority_.Publish(pair.Server, pair.Now);
	CHECK(pair.Authority_.Outgoing(pair.Handle).empty());
}

TEST_CASE("new entities do not owe tombstones for components they never carried", "[replication][removal]") {
	AuthoritySettings settings;
	settings.MessagesPerTick = 2;
	settings.ChunkBytes = 256;
	Pair pair;
	pair.Authority_ = Authority(settings);
	pair.Handle = pair.Authority_.Admit();
	for (const char *name :
		 {"replication_test.Spot",
		  "replication_test.Tag",
		  "replication_test.Secret",
		  "replication_test.Marked",
		  "replication_test.SnapshotPayload",
		  "replication_test.CountedResource",
		  "ecs.Hierarchy",
		  "ecs.InstanceName",
		  "ecs.InstanceClass"})
		pair.Authority_.Replicate(Name(name));
	const Entity first = pair.Server.Create();
	pair.Server.Set(first, Spot{1, 0});
	REQUIRE(pair.Join());
	const Entity late = pair.Server.Create();
	pair.Server.Set(late, Spot{2, 0});
	size_t valueMessages = 0;
	for (size_t attempt = 0; attempt < 4; ++attempt) {
		pair.Authority_.Publish(pair.Server, ++pair.Now);
		for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle)) {
			engine::core::ByteReader reader(bytes);
			engine::replication::Message message;
			REQUIRE(engine::replication::ReadMessage(reader, message));
			if (message.Kind == engine::replication::MessageKind::Delta) {
				++valueMessages;
				for (const auto &component : message.Delta.Components) {
					CHECK(component.Component == Name("replication_test.Spot"));
					CHECK(component.Removed.empty());
				}
			}
			REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
			if (message.Kind == engine::replication::MessageKind::Structure) pair.Client.Set(late, Tag{});
		}
		pair.Server.ClearChanges();
		REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	}
	CHECK(valueMessages == 1);
	REQUIRE(pair.Client.Get<Spot>(late));
	CHECK(pair.Client.Get<Spot>(late)->X == 2);
	CHECK(pair.Client.Has<Tag>(late));
}

TEST_CASE(
	"tagged entities spawned after joining retry their initial derived value", "[replication][recovery]"
) {
	const auto detection = GENERATE(ChangeDetection::Observed, ChangeDetection::Signature);
	Pair pair;
	pair.Authority_.Replicate(Name("replication_test.Spot"), detection);
	pair.Authority_.Replicate(Name("replication_test.Marked"));
	pair.Authority_.SuppressWhenTagged(Name("replication_test.Spot"), Name("replication_test.Marked"));
	const Entity root = pair.Server.Create();
	pair.Server.Set(root, Spot{1, 0});
	REQUIRE(pair.Join());
	const Entity limb = pair.Server.Create();
	pair.Server.Set(limb, Spot{2, 0});
	pair.Server.Set(limb, Marked{1});
	pair.Authority_.Publish(pair.Server, ++pair.Now);
	bool droppedInitial = false;
	for (const auto &bytes : pair.Authority_.Outgoing(pair.Handle)) {
		engine::core::ByteReader reader(bytes);
		engine::replication::Message message;
		REQUIRE(engine::replication::ReadMessage(reader, message));
		const bool carriesInitial =
			message.Kind == engine::replication::MessageKind::Delta &&
			std::any_of(
				message.Delta.Components.begin(), message.Delta.Components.end(), [](const auto &component) {
					return component.Component == Name("replication_test.Spot");
				}
			);
		if (carriesInitial) {
			droppedInitial = true;
			continue;
		}
		REQUIRE(pair.Replica_.Receive(pair.Client, bytes) == ApplyStatus::Ok);
	}
	REQUIRE(droppedInitial);
	REQUIRE(pair.Client.Alive(limb));
	CHECK(pair.Client.Get<Spot>(limb) == nullptr);
	pair.Server.ClearChanges();
	REQUIRE(pair.Authority_.Receive(pair.Handle, pair.Replica_.Acknowledge()));
	pair.Tick();
	REQUIRE(pair.Client.Get<Spot>(limb));
	CHECK(pair.Client.Get<Spot>(limb)->X == 2);
	REQUIRE(pair.Client.Get<Marked>(limb));

	pair.Server.Set(limb, Spot{22, 0});
	pair.Server.Set(limb, Marked{2});
	for (int attempt = 0; attempt < 3; ++attempt)
		pair.Tick();
	CHECK(pair.Client.Get<Spot>(limb)->X == 2);
	CHECK(pair.Client.Get<Marked>(limb)->Value == 2);
	pair.Server.Remove<Spot>(limb);
	pair.Tick();
	REQUIRE(pair.Client.Get<Spot>(limb));
	CHECK(pair.Client.Get<Spot>(limb)->X == 2);
}
