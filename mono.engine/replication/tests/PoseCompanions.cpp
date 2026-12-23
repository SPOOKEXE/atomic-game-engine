// A pose and the row that says how to read it.
//
// A body inside a doorway has the coordinates of the door it entered, and
// `scene.WormholeRiding` says so. A client that has the one without the other holds
// the body on the wrong side, which can be another island. So whatever a network
// loses, delays or has no room for, no client may ever hold one alone.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <memory>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.posecompanions")
TEST_DEPENDS("engine.replication.poselane")

using namespace engine;

namespace pose_companions_test {

	// Inside a doorway a body stands at a negative X.
	struct Place {
		float X = 0.0f;
		float Y = 0.0f;
	};
	struct Inside {
		uint32_t Way = 0;
	};

	constexpr const char *PLACE = "pose_companions_test.Place";
	constexpr const char *INSIDE = "pose_companions_test.Inside";
	constexpr float GRID = 64.0f;

	void WritePlaces(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *places = static_cast<const Place *>(source);
		for (size_t index = 0; index < count; index++) {
			writer.WriteInt16(static_cast<int16_t>(std::lround(places[index].X * GRID)));
			writer.WriteInt16(static_cast<int16_t>(std::lround(places[index].Y * GRID)));
			writer.WriteInt16(0);
			writer.WriteUInt32(0);
		}
	}
	void ReadPlaces(core::ByteReader &reader, void *destination, size_t count) {
		auto *places = static_cast<Place *>(destination);
		for (size_t index = 0; index < count; index++) {
			places[index].X = static_cast<float>(reader.ReadInt16()) / GRID;
			places[index].Y = static_cast<float>(reader.ReadInt16()) / GRID;
			reader.ReadInt16();
			reader.ReadUInt32();
		}
	}

	void RegisterTypes() {
		static const bool once = [] {
			ecs::Components::Register<Place>(PLACE, ecs::WireFormat{WritePlaces, ReadPlaces, 10});
			ecs::Components::Register<Inside>(INSIDE);
			return true;
		}();
		(void)once;
	}

	struct Peer {
		ecs::Store World{"replica"};
		replication::Replica Replica;
		replication::ClientId Handle;
		std::vector<std::vector<std::byte>> Late;
		size_t Bytes = 0;
		size_t InDoors = 0;
	};

	// One world and clients whose messages are lost, late, or refused by the link,
	// each by its own chance in a hundred.
	struct Served {
		explicit Served(replication::AuthoritySettings settings, bool paired = true) : World("authority") {
			RegisterTypes();
			settings.PoseComponent = core::Name(PLACE);
			settings.StreamedComponents = {core::Name(PLACE)};
			settings.PoseCompanions.clear();
			if (paired) settings.PoseCompanions.push_back(core::Name(INSIDE));
			Authority = std::make_unique<replication::Authority>(settings);
			Authority->Replicate(core::Name(PLACE), replication::ChangeDetection::Observed);
			Authority->Replicate(core::Name(INSIDE), replication::ChangeDetection::Observed);
			World.Observe<Place>();
			World.Observe<Inside>();
			// What a client sees comes and goes.
			Authority->SetInterest([this](replication::ClientId, ecs::Entity entity, const ecs::Store &) {
				return !Hides || (entity.Id + Now / 16) % 7 != 0;
			});
		}

		Peer &Admit(bool lane) {
			Peers.push_back(std::make_unique<Peer>());
			Peers.back()->Handle = Authority->Admit();
			Peers.back()->Replica.SetAcceptPoses(lane);
			return *Peers.back();
		}

		// No client frame may show a body on the far side without its row, or
		// the row with a body that is out.
		void Look(Peer &peer) {
			for (const ecs::Entity entity : Bodies) {
				if (!peer.World.Alive(entity)) continue;
				const auto *place = peer.World.Get<Place>(entity);
				if (place == nullptr) continue;
				const bool inside = peer.World.Has<Inside>(entity);
				if ((place->X < 0.0f) != inside) Alone++;
				peer.InDoors += inside ? 1 : 0;
			}
		}

		void Tick(uint32_t lost, uint32_t late, uint32_t refused) {
			Now++;
			Authority->Publish(World, Now);
			World.ClearChanges();
			for (const auto &peer : Peers) {
				const std::vector<std::vector<std::byte>> waited = std::move(peer->Late);
				peer->Late.clear();
				const auto messages = Authority->Outgoing(peer->Handle);
				const std::vector<std::vector<std::byte>> sent(messages.begin(), messages.end());
				for (size_t index = 0; index < sent.size(); index++) {
					const bool delta =
						replication::PeekMessageKind(sent[index]) == replication::MessageKind::Delta;
					if (delta && Random() % 100 < refused) {
						Authority->Unsent(peer->Handle, index);
						continue;
					}
					peer->Bytes += sent[index].size();
					if (delta && Random() % 100 < lost) continue;
					if (delta && Random() % 100 < late) {
						peer->Late.push_back(sent[index]);
						continue;
					}
					peer->Replica.Receive(peer->World, sent[index]);
					Look(*peer);
				}
				for (const auto &message : waited) {
					peer->Replica.Receive(peer->World, message);
					Look(*peer);
				}
				if (const auto answer = peer->Replica.Acknowledge();
					!answer.empty() && Random() % 100 >= lost)
					Authority->Receive(peer->Handle, answer);
			}
		}

		// Bodies walk, stand still, and go in and out of doorways.
		void Move(bool doors) {
			for (size_t index = 0; index < Bodies.size(); index++) {
				const ecs::Entity entity = Bodies[index];
				const uint32_t roll = static_cast<uint32_t>(Random() % 100);
				Place place = *World.Get<Place>(entity);
				if (doors && roll < 4) {
					place.X = -place.X;
					if (place.X < 0.0f)
						World.Set(entity, Inside{1});
					else
						World.Remove<Inside>(entity);
				} else if (index % 3 == 0) {
					continue;
				} else {
					place.Y = std::fmod(place.Y + 0.25f, 200.0f);
					// Mostly it is the same doorway, and only the place is new.
					if (place.X < 0.0f && roll < 20)
						World.Set(entity, Inside{World.Get<Inside>(entity)->Way + 1});
				}
				World.Set(entity, place);
			}
		}

		void Populate(size_t count) {
			for (size_t index = 0; index < count; index++) {
				const ecs::Entity entity = World.Create();
				World.Set(entity, Place{1.0f + static_cast<float>(index), 0.0f});
				Bodies.push_back(entity);
			}
		}

		ecs::Store World;
		std::unique_ptr<replication::Authority> Authority;
		std::vector<std::unique_ptr<Peer>> Peers;
		std::vector<ecs::Entity> Bodies;
		uint64_t Now = 0;
		size_t Alone = 0;
		bool Hides = false;
		std::mt19937 Random{11};
	};
}

using namespace pose_companions_test;

TEST_CASE(
	"no client ever holds a body's place without the row that says it is in a doorway",
	"[replication][pose-companions]"
) {
	// As it ships, a link with room for part of a tick, and a recovery walk that
	// gets to a few rows of many.
	const std::string_view link = GENERATE("roomy", "narrow", "short walk");
	CAPTURE(link);
	replication::AuthoritySettings settings;
	settings.ChunkBytes = 400;
	if (link == "narrow") settings.MessagesPerTick = 2;
	if (link == "short walk") settings.RecoveryRowsPerTick = 8;
	Served served(settings);
	served.Populate(120);
	served.Admit(true);
	served.Admit(false);
	for (int tick = 0; tick < 60; tick++) {
		served.Move(true);
		served.Tick(0, 0, 0);
	}
	served.Hides = true;
	for (int tick = 0; tick < 600; tick++) {
		// One joins while bodies are in doorways.
		if (tick == 200) served.Admit(true);
		served.Move(true);
		served.Tick(20, 10, 10);
	}
	CHECK(served.Alone == 0);

	// Nothing waits for ever: with the network well again all of it arrives.
	served.Hides = false;
	for (int tick = 0; tick < 400; tick++)
		served.Tick(0, 0, 0);
	CHECK(served.Alone == 0);
	for (const auto &peer : served.Peers) {
		CHECK(peer->InDoors > 0);
		size_t wrong = 0;
		for (const ecs::Entity entity : served.Bodies) {
			const auto *place = peer->World.Get<Place>(entity);
			const auto *inside = peer->World.Get<Inside>(entity);
			const auto *truth = served.World.Get<Inside>(entity);
			if (place == nullptr || std::abs(place->X - served.World.Get<Place>(entity)->X) > 0.05f ||
				std::abs(place->Y - served.World.Get<Place>(entity)->Y) > 0.05f ||
				(inside == nullptr) != (truth == nullptr) || (truth != nullptr && inside->Way != truth->Way))
				wrong++;
		}
		CHECK(wrong == 0);
	}
}

TEST_CASE("a body in no doorway costs nothing for it", "[replication][pose-companions]") {
	const auto bytes = [](bool paired) {
		replication::AuthoritySettings settings;
		settings.ChunkBytes = 400;
		Served served(settings, paired);
		served.Populate(120);
		served.Admit(true);
		served.Admit(false);
		for (int tick = 0; tick < 200; tick++) {
			served.Move(false);
			served.Tick(10, 5, 5);
		}
		return std::vector<size_t>{served.Peers[0]->Bytes, served.Peers[1]->Bytes};
	};
	const auto with = bytes(true);
	CHECK(with[0] > 0);
	CHECK(with == bytes(false));
}
