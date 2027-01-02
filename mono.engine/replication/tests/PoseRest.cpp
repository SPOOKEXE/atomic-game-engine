// What stands still is the same number at both ends, and what moves stays cheap.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

TEST_SUITE_ID("engine.replication.poserest")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::replication::Authority;
using engine::replication::AuthoritySettings;
using engine::replication::ChangeDetection;
using engine::replication::ClientId;
using engine::replication::Replica;

namespace pose_rest_test {

	struct Pose {
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
		float Turn = 0.0f;
		bool operator==(const Pose &) const = default;
	};

	constexpr const char *POSE = "pose_rest_test.Pose";
	constexpr float GRID = 16.0f;
	constexpr float TURNS = 1024.0f;

	int16_t Step(float value) {
		return static_cast<int16_t>(std::lround(value * GRID));
	}

	// The turn does not encode its own decoding to the same bytes, as the real rotation word at
	// times does not: half of the codes decode to the one beside them.
	uint32_t Turned(float turn) {
		return static_cast<uint32_t>(std::lround(turn * TURNS));
	}

	void WriteCompact(ByteWriter &writer, const void *source, size_t count) {
		const auto *poses = static_cast<const Pose *>(source);
		for (size_t index = 0; index < count; index++) {
			writer.WriteInt16(Step(poses[index].X));
			writer.WriteInt16(Step(poses[index].Y));
			writer.WriteInt16(Step(poses[index].Z));
			writer.WriteUInt32(Turned(poses[index].Turn));
		}
	}

	void WriteExact(ByteWriter &writer, const void *source, size_t count) {
		const auto *poses = static_cast<const Pose *>(source);
		for (size_t index = 0; index < count; index++) {
			writer.WriteInt16(INT16_MIN);
			writer.WriteFloat(poses[index].X);
			writer.WriteFloat(poses[index].Y);
			writer.WriteFloat(poses[index].Z);
			writer.WriteFloat(poses[index].Turn);
		}
	}

	void Read(ByteReader &reader, void *destination, size_t count) {
		auto *poses = static_cast<Pose *>(destination);
		for (size_t index = 0; index < count; index++) {
			Pose &pose = poses[index];
			const int16_t first = reader.ReadInt16();
			if (first == INT16_MIN) {
				pose.X = reader.ReadFloat();
				pose.Y = reader.ReadFloat();
				pose.Z = reader.ReadFloat();
				pose.Turn = reader.ReadFloat();
				continue;
			}
			pose.X = static_cast<float>(first) / GRID;
			pose.Y = static_cast<float>(reader.ReadInt16()) / GRID;
			pose.Z = static_cast<float>(reader.ReadInt16()) / GRID;
			const uint32_t turn = reader.ReadUInt32();
			pose.Turn = static_cast<float>(turn + (turn % 4 == 1 ? 1 : 0)) / TURNS;
		}
	}

	struct Served {
		struct Peer {
			explicit Peer(ClientId handle) : World("client"), Handle(handle) {}
			Store World;
			Replica Replica_;
			ClientId Handle;
			size_t Bytes = 0;
		};

		static AuthoritySettings Settings() {
			AuthoritySettings settings;
			settings.PoseComponent = Name(POSE);
			settings.Audit.Enabled = true;
			return settings;
		}

		Served() : World("server"), Authority_(Settings()) {
			static const bool once = [] {
				engine::ecs::Components::Register<Pose>(
					POSE, engine::ecs::WireFormat{WriteCompact, Read, 10, WriteExact}
				);
				return true;
			}();
			(void)once;
			Authority_.Replicate(Name(POSE), ChangeDetection::Observed);
			World.Observe<Pose>();
		}

		Peer &Admit() {
			Peers.push_back(std::make_unique<Peer>(Authority_.Admit()));
			Peer &peer = *Peers.back();
			for (int attempt = 0; attempt < 64 && !peer.Replica_.Joined(); attempt++)
				Tick();
			REQUIRE(peer.Replica_.Joined());
			return peer;
		}

		// `drop` loses this tick's messages to every client.
		void Tick(bool drop = false) {
			Authority_.Publish(World, ++Now);
			for (const auto &peer : Peers) {
				for (const std::vector<std::byte> &message : Authority_.Outgoing(peer->Handle)) {
					peer->Bytes += message.size();
					if (!drop) peer->Replica_.Receive(peer->World, message);
				}
			}
			World.ClearChanges();
			for (const auto &peer : Peers) {
				for (const std::vector<std::byte> &answer :
					 {peer->Replica_.Acknowledge(), peer->Replica_.Dispute()})
					if (!answer.empty()) Authority_.Receive(peer->Handle, answer);
			}
		}

		void Run(int ticks) {
			for (int index = 0; index < ticks; index++)
				Tick();
		}

		bool Same(Entity entity) const {
			return std::ranges::all_of(Peers, [&](const auto &peer) {
				const Pose *held = peer->World.template Get<Pose>(entity);
				return held != nullptr && *held == *World.Get<Pose>(entity);
			});
		}

		Store World;
		Authority Authority_;
		std::vector<std::unique_ptr<Peer>> Peers;
		uint64_t Now = 0;
	};

	Pose Odd(float seed) {
		return {1.0f / 3.0f + seed, std::sqrt(2.0f) * seed, -0.7071f - seed, 0.3337f + 0.001f * seed};
	}
}

using namespace pose_rest_test;

TEST_CASE("what stands still is on a client exactly where it is", "[replication][pose-lane]") {
	Served served;
	const auto add = [&served](float seed) {
		const Entity entity = served.World.Create();
		served.World.Set<Pose>(entity, Odd(seed));
		return entity;
	};
	std::vector<Entity> still;
	for (int index = 0; index < 40; index++)
		still.push_back(add(static_cast<float>(index)));
	const Entity mover = add(50.0f);

	// In the snapshot, and one put there or moved once later, on the tick it is.
	Served::Peer &first = served.Admit();
	for (const Entity entity : still)
		REQUIRE(served.Same(entity));
	still.push_back(add(41.0f));
	served.Tick();
	REQUIRE(served.Same(still.back()));
	served.Run(20);
	served.World.Set<Pose>(still[3], Odd(60.5f));
	served.Tick();
	REQUIRE(served.Same(still[3]));

	// One that moves is sent in steps of the grid, and costs a step.
	const auto drive = [&](int ticks) {
		size_t whole = 0;
		for (int tick = 0; tick < ticks; tick++) {
			Pose pose = *served.World.Get<Pose>(mover);
			pose.X += 0.0137f;
			pose.Turn += 0.0021f;
			served.World.Set<Pose>(mover, pose);
			served.Tick();
			const Pose held = *first.World.Get<Pose>(mover);
			CHECK(std::abs(held.X - pose.X) <= 0.5f / GRID);
			whole += held == pose;
		}
		return whole;
	};
	CHECK(drive(100) <= 1);

	// A client that joins while it moves, and one after, hold what the first does.
	served.Admit();
	CHECK(drive(30) <= 1);
	served.Run(48);
	REQUIRE(served.Same(mover));
	served.Admit();
	served.Run(64);

	// The last value may be lost on its way.
	drive(10);
	for (int tick = 0; tick < 40; tick++)
		served.Tick(tick % 3 != 0);
	served.Run(16);
	still.push_back(mover);
	for (const Entity entity : still)
		REQUIRE(served.Same(entity));

	// Nothing more is said of a world at rest, and no audit found a difference.
	const size_t before = first.Bytes;
	served.Run(100);
	CHECK(first.Bytes - before < 100 * 120);
	for (const auto &peer : served.Peers) {
		CHECK(peer->Replica_.Stats().Audits > 2);
		CHECK(peer->Replica_.Stats().Mismatched == 0);
	}

	// One that is gone while it moved leaves nothing to say.
	drive(4);
	served.World.Destroy(mover);
	served.Run(40);
	for (const auto &peer : served.Peers)
		CHECK_FALSE(peer->World.Alive(mover));
}

TEST_CASE("a crowd that starts at once is made exact when it stands", "[replication][pose-lane]") {
	Served served;
	std::vector<Entity> crowd;
	for (int index = 0; index < 6000; index++) {
		crowd.push_back(served.World.Create());
		served.World.Set<Pose>(crowd.back(), Odd(static_cast<float>(index) * 0.01f));
	}
	served.Admit();
	served.Run(24);
	for (const Entity entity : crowd) {
		Pose pose = *served.World.Get<Pose>(entity);
		pose.Z += 0.31f;
		served.World.Set<Pose>(entity, pose);
	}
	served.Tick();
	// Six thousand rows at once go in the short form.
	CHECK(std::ranges::count_if(crowd, [&](Entity entity) { return served.Same(entity); }) < 100);
	served.Run(200);
	CHECK(std::ranges::all_of(crowd, [&](Entity entity) { return served.Same(entity); }));
	CHECK(served.Peers.front()->Replica_.Stats().Mismatched == 0);
}
