// The pose lane against the generic path it replaces for one component.
//
// Parity is the received component, bit for bit: one authority serves two
// replicas of one world, one decoding pose entries and one refusing them, and
// every case compares the two replicas' rows after each tick or once the
// world has gone still.

#include <engine/core/Bytes.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Poses.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.replication.poselane")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::ecs::WireFormat;
using engine::replication::Authority;
using engine::replication::AuthoritySettings;
using engine::replication::ChangeDetection;
using engine::replication::ClientId;
using engine::replication::PoseCode;
using engine::replication::PoseSlots;
using engine::replication::Replica;

namespace pose_lane_test {

	// A position and a packed rotation, crossing as three int16 axes and the
	// rotation word: the layout `Poses.hpp` names.
	struct Pose {
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
		uint32_t Rotation = 0;
	};

	constexpr float GRID = 64.0f;

	int16_t Quantise(float value) {
		return static_cast<int16_t>(std::lround(std::clamp(value * GRID, -32767.0f, 32767.0f)));
	}

	void WritePoses(ByteWriter &writer, const void *source, size_t count) {
		const auto *poses = static_cast<const Pose *>(source);
		for (size_t index = 0; index < count; index++) {
			writer.WriteInt16(Quantise(poses[index].X));
			writer.WriteInt16(Quantise(poses[index].Y));
			writer.WriteInt16(Quantise(poses[index].Z));
			writer.WriteUInt32(poses[index].Rotation);
		}
	}

	void ReadPoses(ByteReader &reader, void *destination, size_t count) {
		auto *poses = static_cast<Pose *>(destination);
		for (size_t index = 0; index < count; index++) {
			poses[index].X = static_cast<float>(reader.ReadInt16()) / GRID;
			poses[index].Y = static_cast<float>(reader.ReadInt16()) / GRID;
			poses[index].Z = static_cast<float>(reader.ReadInt16()) / GRID;
			poses[index].Rotation = reader.ReadUInt32();
		}
	}

	constexpr const char *POSE = "pose_lane_test.Pose";

	void RegisterTypes() {
		static const bool once = [] {
			Components::Register<Pose>(POSE, WireFormat{WritePoses, ReadPoses, 10});
			return true;
		}();
		(void)once;
	}

	AuthoritySettings LaneSettings() {
		AuthoritySettings settings;
		settings.PoseComponent = Name(POSE);
		return settings;
	}

	// One authority, a replica on the pose lane and one on the generic path.
	struct Served {
		struct Peer {
			explicit Peer(const char *name) : World(name) {}
			Store World;
			Replica Replica_;
			ClientId Handle;
			size_t Bytes = 0;
			// Delta messages held back a tick, to arrive after newer ones.
			std::vector<std::vector<std::byte>> Late;
		};

		explicit Served(const AuthoritySettings &settings = LaneSettings())
			: World("authority"), Authority_(settings) {
			RegisterTypes();
			Authority_.Replicate(Name(POSE), ChangeDetection::Observed);
			World.Observe<Pose>();
			Lane = Admit("lane");
			Generic = Admit("generic");
			Generic->Replica_.SetAcceptPoses(false);
		}

		Peer *Admit(const char *name) {
			Peers.push_back(std::make_unique<Peer>(name));
			Peers.back()->Handle = Authority_.Admit();
			return Peers.back().get();
		}

		// One tick. `drop` and `delay` are percentages of the lane replica's
		// delta messages that are lost or arrive a tick late.
		void Tick(int drop = 0, int delay = 0) {
			Now++;
			Authority_.Publish(World, Now);
			for (const auto &peer : Peers) {
				std::vector<std::vector<std::byte>> late = std::move(peer->Late);
				peer->Late.clear();
				for (const std::vector<std::byte> &message : Authority_.Outgoing(peer->Handle)) {
					peer->Bytes += message.size();
					const bool delta = engine::replication::PeekMessageKind(message) ==
									   engine::replication::MessageKind::Delta;
					if (peer.get() == Lane && delta && Random() % 100 < static_cast<uint32_t>(drop)) continue;
					if (peer.get() == Lane && delta && Random() % 100 < static_cast<uint32_t>(delay)) {
						peer->Late.push_back(message);
						continue;
					}
					peer->Replica_.Receive(peer->World, message);
				}
				for (const std::vector<std::byte> &message : late)
					peer->Replica_.Receive(peer->World, message);
			}
			World.ClearChanges();
			for (const auto &peer : Peers) {
				const std::vector<std::byte> acknowledgement = peer->Replica_.Acknowledge();
				if (!acknowledgement.empty()) Authority_.Receive(peer->Handle, acknowledgement);
			}
		}

		void Join() {
			for (int attempt = 0; attempt < 256; attempt++) {
				if (Lane->Replica_.Joined() && Generic->Replica_.Joined()) return;
				Tick();
			}
			FAIL("the replicas did not join");
		}

		// Every row the authority holds, compared as bytes across both replicas.
		void RequireParity(const std::vector<Entity> &entities) const {
			for (const Entity entity : entities) {
				const Pose *lane = Lane->World.Get<Pose>(entity);
				const Pose *generic = Generic->World.Get<Pose>(entity);
				REQUIRE(lane != nullptr);
				REQUIRE(generic != nullptr);
				REQUIRE(std::memcmp(lane, generic, sizeof(Pose)) == 0);
			}
		}

		Store World;
		Authority Authority_;
		std::vector<std::unique_ptr<Peer>> Peers;
		Peer *Lane = nullptr;
		Peer *Generic = nullptr;
		uint64_t Now = 0;
		std::mt19937 Random{7};
	};

	// Moves every entity: mostly small steps, some long jumps and some turns.
	void Move(Served &served, const std::vector<Entity> &entities) {
		for (const Entity entity : entities) {
			Pose pose = *served.World.Get<Pose>(entity);
			const uint32_t roll = static_cast<uint32_t>(served.Random() % 100);
			if (roll < 60) {
				pose.X += 0.05f;
				pose.Z -= 0.03f;
			} else if (roll < 70) {
				pose.X = -pose.X + 300.0f * (roll % 2 == 0 ? 1.0f : -1.0f);
			} else if (roll < 85) {
				pose.Rotation = static_cast<uint32_t>(served.Random());
				pose.Y += 1.0f;
			} else if (roll < 95) {
				continue;
			}
			served.World.Set<Pose>(entity, pose);
		}
	}

	std::vector<Entity> Populate(Served &served, size_t count) {
		std::vector<Entity> entities;
		for (size_t index = 0; index < count; index++) {
			const Entity entity = served.World.Create();
			served.World.Set<Pose>(entity, Pose{static_cast<float>(index) * 0.5f, 1.0f, 0.0f, 7});
			entities.push_back(entity);
		}
		return entities;
	}
}

using namespace pose_lane_test;

TEST_CASE("pose lane rows match the generic path bit for bit every tick", "[replication][pose-lane]") {
	Served served;
	std::vector<Entity> entities = Populate(served, 300);
	served.Join();
	served.Tick();

	const size_t laneBefore = served.Lane->Bytes;
	const size_t genericBefore = served.Generic->Bytes;
	for (int tick = 0; tick < 120; tick++) {
		Move(served, entities);
		served.Tick();
		served.RequireParity(entities);
	}

	CHECK(served.Lane->Replica_.Stats().Poses > 0);
	CHECK(served.Lane->Replica_.Stats().PoseMisses == 0);
	CHECK(served.Generic->Replica_.Stats().Poses == 0);
	// Small steps cost a few bytes where a generic row costs eighteen.
	CHECK(served.Lane->Bytes - laneBefore < (served.Generic->Bytes - genericBefore) * 2 / 3);
}

TEST_CASE("pose lane slots bind again when entities come and go", "[replication][pose-lane]") {
	Served served;
	std::vector<Entity> entities = Populate(served, 120);
	served.Join();

	for (int tick = 0; tick < 90; tick++) {
		// Freed slots are reused by the newcomers.
		if (tick % 10 == 3) {
			for (size_t index = 0; index < entities.size(); index += 3)
				served.World.Destroy(entities[index]);
			std::erase_if(entities, [&](Entity entity) { return !served.World.Alive(entity); });
			for (size_t index = 0; index < 40; index++) {
				const Entity entity = served.World.Create();
				served.World.Set<Pose>(entity, Pose{-static_cast<float>(index), 2.0f, 3.0f, 11});
				entities.push_back(entity);
			}
		}
		Move(served, entities);
		served.Tick();
		served.RequireParity(entities);
	}
	CHECK(served.Lane->Replica_.Stats().PoseMisses == 0);
}

// A shard mints from a block of its own, and a handle from another machine can be the last of one.
TEST_CASE("a pose slot costs the same for any entity index", "[replication][pose-lane]") {
	using engine::core::HeapProfile;
	Served served;
	REQUIRE(served.World.SplitHandles(1));
	std::vector<Entity> entities;
	for (const uint64_t index : {uint64_t{0x05FF'FFFF}, uint64_t{0x0700'0000}, uint64_t{0x7FFF'FFFF}}) {
		const Entity entity{(uint64_t{1} << 32) | index};
		REQUIRE(served.World.CreateAt(entity));
		served.World.Set<Pose>(entity, Pose{4.0f, 1.0f, 0.0f, 7});
		entities.push_back(entity);
	}

	served.Join();
	// The stores of both ends have their records up to the last index by then.
	for (int tick = 0; tick < 20; tick++)
		served.Tick();
	const int64_t before = HeapProfile::Totals().LiveBytes;
	for (int tick = 0; tick < 20; tick++) {
		Move(served, entities);
		served.Tick();
		served.RequireParity(entities);
	}
	CHECK(served.Lane->Replica_.Stats().Poses > 0);
	// One list up to the index was 64 MB for each client.
	if (HeapProfile::IsCompiledIn()) CHECK(HeapProfile::Totals().LiveBytes - before < 8 << 20);

	served.World.Destroy(entities.back());
	const Entity again{(uint64_t{2} << 32) | 0x7FFF'FFFF};
	REQUIRE(served.World.CreateAt(again));
	served.World.Set<Pose>(again, Pose{9.0f, 1.0f, 0.0f, 3});
	entities.back() = again;
	for (int tick = 0; tick < 20; tick++) {
		Move(served, entities);
		served.Tick();
	}
	served.RequireParity(entities);
}

TEST_CASE("pose lane converges to the generic path through loss and reordering", "[replication][pose-lane]") {
	Served served;
	std::vector<Entity> entities = Populate(served, 200);
	served.Join();

	for (int tick = 0; tick < 150; tick++) {
		Move(served, entities);
		served.Tick(30, 20);
	}
	// Still: every outstanding row is resent until acknowledged.
	for (int tick = 0; tick < 120; tick++)
		served.Tick();
	served.RequireParity(entities);
	CHECK(served.Lane->Replica_.Stats().Poses > 0);
}

TEST_CASE("pose lane is off for a component other than the pose component", "[replication][pose-lane]") {
	AuthoritySettings settings;
	settings.PoseComponent = Name("pose_lane_test.Elsewhere");
	Served served(settings);
	std::vector<Entity> entities = Populate(served, 50);
	served.Join();
	for (int tick = 0; tick < 10; tick++) {
		Move(served, entities);
		served.Tick();
		served.RequireParity(entities);
	}
	CHECK(served.Lane->Replica_.Stats().Poses == 0);
}

TEST_CASE("pose entries from a client are refused", "[replication][pose-lane]") {
	Served served;
	served.Authority_.SetOwnership([](ClientId, Entity, const Store &) { return true; });
	engine::replication::Delta delta;
	delta.Tick = 1;
	engine::replication::ComponentDelta component;
	component.Component = Name(POSE);
	component.PoseCount = 1;
	component.Poses = {std::byte{0}, std::byte{3}};
	delta.Components.push_back(component);
	ByteWriter writer;
	engine::replication::WriteMessage(writer, delta);
	CHECK_FALSE(served.Authority_.Receive(served.Lane->Handle, writer.Bytes()));
}

TEST_CASE("pose slots refuse malformed entries and skip unresolved ones", "[replication][pose-lane]") {
	PoseCode code{};
	code[0] = std::byte{5};
	std::vector<Entity> entities;
	std::vector<std::byte> codes;
	size_t missed = 0;

	SECTION("a delta against a slot nobody bound is skipped") {
		ByteWriter writer;
		const PoseCode baseline{};
		engine::replication::WritePose(writer, 2, code, &baseline, 1, Entity{});
		PoseSlots slots;
		REQUIRE(slots.Read(writer.Bytes(), 1, 10, entities, codes, missed));
		CHECK(entities.empty());
		CHECK(missed == 1);
	}

	SECTION("a binding, then a delta against it, then a stale binding") {
		PoseSlots slots;
		ByteWriter bind;
		engine::replication::WritePose(bind, 0, code, nullptr, 0, Entity{42});
		REQUIRE(slots.Read(bind.Bytes(), 1, 10, entities, codes, missed));
		PoseCode moved = code;
		moved[2] = std::byte{9};
		ByteWriter step;
		engine::replication::WritePose(step, 0, moved, &code, 1, Entity{});
		REQUIRE(slots.Read(step.Bytes(), 1, 11, entities, codes, missed));
		REQUIRE(entities.size() == 2);
		CHECK(std::memcmp(codes.data() + 10, moved.data(), moved.size()) == 0);

		ByteWriter stale;
		engine::replication::WritePose(stale, 0, code, nullptr, 0, Entity{43});
		REQUIRE(slots.Read(stale.Bytes(), 1, 9, entities, codes, missed));
		CHECK(entities.size() == 2);
		CHECK(missed == 1);
	}

	SECTION("a slot past the growth bound is refused") {
		ByteWriter writer;
		engine::replication::WritePose(writer, 100000, code, nullptr, 0, Entity{42});
		PoseSlots slots;
		CHECK_FALSE(slots.Read(writer.Bytes(), 1, 10, entities, codes, missed));
	}

	SECTION("a delta that leaves the code range is refused") {
		PoseSlots slots;
		PoseCode high{};
		high[0] = std::byte{0xFF};
		high[1] = std::byte{0x7F};
		ByteWriter bind;
		engine::replication::WritePose(bind, 0, high, nullptr, 0, Entity{42});
		REQUIRE(slots.Read(bind.Bytes(), 1, 10, entities, codes, missed));
		// Header: delta, age 1, narrow; then +100 on the first axis.
		const std::byte entry[] = {std::byte{0}, std::byte{0x10}, std::byte{100}, std::byte{0}, std::byte{0}};
		CHECK_FALSE(slots.Read(entry, 1, 11, entities, codes, missed));
	}

	SECTION("the mark of a longer wire form is refused, sent whole or reached by a step") {
		PoseSlots slots;
		ByteWriter whole;
		engine::replication::WritePose(whole, 0, engine::replication::NO_POSE_CODE, nullptr, 0, Entity{42});
		CHECK_FALSE(slots.Read(whole.Bytes(), 1, 10, entities, codes, missed));
		PoseCode low{};
		low[0] = std::byte{0x01};
		low[1] = std::byte{0x80};
		REQUIRE(engine::replication::HasPoseCode(low));
		ByteWriter bind;
		engine::replication::WritePose(bind, 0, low, nullptr, 0, Entity{42});
		REQUIRE(slots.Read(bind.Bytes(), 1, 10, entities, codes, missed));
		const std::byte entry[] = {
			std::byte{0}, std::byte{0x10}, std::byte{0xFF}, std::byte{0}, std::byte{0}
		};
		CHECK_FALSE(slots.Read(entry, 1, 11, entities, codes, missed));
		CHECK(entities.size() == 1);
	}

	SECTION("trailing bytes are refused") {
		ByteWriter writer;
		engine::replication::WritePose(writer, 0, code, nullptr, 0, Entity{42});
		writer.WriteUInt8(0);
		PoseSlots slots;
		CHECK_FALSE(slots.Read(writer.Bytes(), 1, 10, entities, codes, missed));
	}
}
