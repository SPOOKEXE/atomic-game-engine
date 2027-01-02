// What a slow link that loses packets does to a player walking through cells.
//
// One client crosses a town of 64 m cells at 8 m a second, on foot, or 30, in a
// car, over the engine's datagram session with 40 ms each way. The link carries
// no more than its allowance and loses the share of datagrams the row says. Each
// cell has sixteen rows of 128 bytes, and one row in sixty-four changes ten times
// a second, so what is new competes with what moves. A change is sent again each
// tick until the client has answered, which at this distance is five times.
//
// The time is the simulated clock's, so every run of a row is the same one. The
// `detail` lines are the measurement: which cells the client had not all of when
// they came within 192 m and how much longer they took, and how often it stood
// within 64 m of one it did not have. A cell is asked for a second and a half
// ahead, so on a good link none is late. The timing rows say what one simulated
// second costs both ends together.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/Handshake.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/replication/Session.hpp>
#include <engine/replication/SpatialInterest.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.replication.bench.cellsoverlink")

namespace cells_over_link_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;

	constexpr int SIDE = 48;
	constexpr int PER_CELL = 16;
	constexpr float CELL = 64.0f;
	constexpr float NEAR = 64.0f;
	constexpr float ENTER = 192.0f;
	constexpr float LEAVE = 256.0f;
	constexpr double TICK = 1.0 / 60.0;
	constexpr int SECONDS = 60;

	struct LinkThing {
		int32_t Cell = 0;
		float Field[31] = {};
	};

	double Clock = 0.0;

	[[noreturn]] void Refuse(const char *why) {
		std::cerr << "cells over link bench: " << why << '\n';
		std::abort();
	}

	struct Crossing {
		ecs::Store Server{"bench.link.server"};
		ecs::Store Client{"bench.link.client"};
		std::vector<Entity> Things;
		replication::SpatialInterest Interest;
		std::unique_ptr<net::LossyTransport> ServerEnd;
		std::unique_ptr<net::LossyTransport> ClientEnd;
		std::unique_ptr<replication::Session> ServerSide;
		std::unique_ptr<replication::Session> ClientSide;
		replication::Authority Authority;
		replication::Replica Replica;
		replication::ClientId Handle;
		float Speed;
		uint64_t Published = 0;
		// Since the walk began.
		uint64_t Ticks = 0;

		// The cells in range the client has not all of and since when, and how long
		// those that came late took.
		std::map<int32_t, double> Waiting;
		std::vector<double> Took;
		uint64_t NearCells = 0;
		uint64_t NearMissing = 0;
		float Smallest = 1.0f;
		uint64_t Sent = 0;

		Crossing(uint32_t bytesPerSecond, float loss, float speed) : Speed(speed) {
			static const bool once = [] {
				ecs::Components::Register<LinkThing>("engine.bench.link.Thing");
				return true;
			}();
			(void)once;
			Clock = 0.0;
			Server.Observe<LinkThing>();
			std::vector<replication::SpatialGroup> groups;
			std::vector<replication::SpatialRow> rows;
			for (int x = 0; x < SIDE; x++)
				for (int z = 0; z < SIDE; z++) {
					const world::CellCoordinate at{x, 0, z};
					for (int index = 0; index < PER_CELL; index++) {
						Things.push_back(Server.Create());
						Server.Set<LinkThing>(Things.back(), {x * SIDE + z});
						rows.push_back({Things.back().Id, static_cast<uint32_t>(groups.size())});
					}
					groups.push_back({at, {at, at}, false});
				}
			Interest.Regroup(world::CellGrid{{CELL, CELL, CELL}}, std::move(groups), std::move(rows));

			auto ends = net::MakeLoopbackTransport(2);
			net::LossSettings worse;
			worse.Inbound.LossChance = loss;
			worse.Inbound.LatencySeconds = 0.04;
			worse.Now = [] { return Clock; };
			worse.Seed = 11;
			ServerEnd = std::make_unique<net::LossyTransport>(std::move(ends[0]), worse);
			worse.Seed = 12;
			ClientEnd = std::make_unique<net::LossyTransport>(std::move(ends[1]), worse);
			replication::SessionSettings carrying;
			carrying.Link.BytesPerTick = bytesPerSecond / 60;
			ServerSide = std::make_unique<replication::Session>(
				*ServerEnd, ClientEnd->Local(), net::ConnectionId{1, 1}, Clock, carrying
			);
			ClientSide = std::make_unique<replication::Session>(
				*ClientEnd, ServerEnd->Local(), net::ConnectionId{2, 1}, Clock, carrying
			);
			auto responder = net::Handshake::Begin(net::HandshakeRole::Responder);
			auto initiator = net::Handshake::Begin(net::HandshakeRole::Initiator);
			if (!ServerSide->Link().CompleteHandshake(Clock) ||
				!ClientSide->Link().CompleteHandshake(Clock) || !responder || !initiator ||
				!responder->Consume(initiator->Message()) || !initiator->Consume(responder->Message()))
				Refuse("no handshake");
			auto serving = responder->TakeKeys();
			auto replying = initiator->TakeKeys();
			if (!serving || !replying || !ServerSide->AdoptKeys(std::move(*serving)) ||
				!ClientSide->AdoptKeys(std::move(*replying)))
				Refuse("no keys");

			Authority.Replicate(Name("engine.bench.link.Thing"));
			Authority.SetInterestBatch([this](
										   replication::ClientId client,
										   const ecs::Store &,
										   std::span<const Entity> candidates,
										   std::span<uint8_t> accepted
									   ) {
				std::fill(accepted.begin(), accepted.end(), uint8_t{1});
				Interest.Narrow(client, candidates, accepted);
			});
			Handle = Authority.Admit();
			// Ten seconds standing still, so the join is over.
			const float asked = std::exchange(Speed, 0.0f);
			for (int tick = 0; tick < 600; tick++)
				Step();
			if (!Replica.Joined()) Refuse("the client never joined");
			Speed = asked;
			Ticks = 0;
			Took.clear();
			NearCells = NearMissing = Sent = 0;
			Smallest = 1.0f;
		}

		Vector3 Place() const {
			return {
				ENTER + CELL + static_cast<float>(static_cast<double>(Ticks) * TICK) * Speed,
				0.5f * CELL,
				0.5f * CELL * SIDE
			};
		}

		void Step() {
			Clock += TICK;
			Ticks++;
			if (Ticks % 6 == 0)
				for (size_t at = (Ticks / 6) % 64; at < Things.size(); at += 64)
					Server.GetMutable<LinkThing>(Things[at])->Field[0] = static_cast<float>(Ticks);

			world::InterestSource source;
			source.Name = Name("character");
			source.Needs = world::CellNeed::Replication;
			source.Class = world::CellPriority::Gameplay;
			source.Position = Place();
			source.Velocity = {Speed, 0.0f, 0.0f};
			source.HorizonSeconds = 1.5f;
			source.NearRange = NEAR;
			source.EnterRange = ENTER;
			source.LeaveRange = LEAVE;
			Interest.Observe(Handle, {&source, 1}, Authority.StatusOf(Handle).Behind != 0);
			Interest.Freeze(Published + 1);
			Smallest = std::min(Smallest, Interest.ScaleOf(Handle));

			Authority.Publish(Server, ++Published);
			const auto messages = Authority.Outgoing(Handle);
			for (size_t index = 0; index < messages.size(); index++) {
				if (ServerSide->Send(messages[index], Clock))
					Sent += messages[index].size();
				else
					Authority.Unsent(Handle, index);
			}
			Server.ClearChanges();
			ServerSide->Flush(Clock);
			Carry(*ClientEnd, *ClientSide);
			for (const auto &message : ClientSide->Inbound())
				Replica.Receive(Client, message);
			ClientSide->ClearInbound();
			for (const Entity gone : Replica.Forgotten())
				if (Client.Alive(gone)) Client.Destroy(gone);
			Replica.ClearForgotten();
			if (const auto answer = Replica.Acknowledge(); !answer.empty()) ClientSide->Send(answer, Clock);
			ClientSide->Flush(Clock);
			Carry(*ServerEnd, *ServerSide);
			for (const auto &message : ServerSide->Inbound())
				Authority.Receive(Handle, message);
			ServerSide->ClearInbound();
			ServerSide->Advance(Clock);
			ClientSide->Advance(Clock);
			Authority.SetAllowance(Handle, ServerSide->SendAllowanceBytes());
			Look();
		}

		static void Carry(net::Transport &transport, replication::Session &into) {
			std::vector<std::byte> datagram;
			while (transport.Receive(datagram).Status == net::TransportStatus::Ok)
				(void)into.Receive(datagram, Clock);
		}

		// What the client has of every cell in range of where it stands.
		void Look() {
			std::map<int32_t, int> has;
			Client.Each<const LinkThing>([&](Entity, const LinkThing &thing) { has[thing.Cell]++; });
			const world::CellGrid grid{{CELL, CELL, CELL}};
			const Vector3 at = Place();
			std::map<int32_t, double> waiting;
			for (int x = 0; x < SIDE; x++)
				for (int z = 0; z < SIDE; z++) {
					const float far = std::sqrt(world::DistanceSquaredTo(grid.BoundsOf({x, 0, z}), at));
					if (far > ENTER) continue;
					const int32_t cell = x * SIDE + z;
					const bool whole = has[cell] == PER_CELL;
					if (far <= NEAR) {
						NearCells++;
						if (!whole) NearMissing++;
					}
					const auto was = Waiting.find(cell);
					const double since = was == Waiting.end() ? Clock : was->second;
					if (!whole)
						waiting.emplace(cell, since);
					else if (was != Waiting.end())
						Took.push_back(Clock - since);
				}
			Waiting = std::move(waiting);
		}
	};

	void Cross(uint32_t kilobits, int loss, float speed) {
		Crossing crossing(kilobits * 125, static_cast<float>(loss) / 100.0f, speed);
		for (int tick = 0; tick < SECONDS * 60; tick++)
			crossing.Step();
		static std::map<std::string, bool> said;
		const std::string row = "kilobits=" + std::to_string(kilobits) +
								"\tloss_percent=" + std::to_string(loss) +
								"\tmetres_a_second=" + std::to_string(static_cast<int>(speed));
		if (std::exchange(said[row], true)) return;
		std::sort(crossing.Took.begin(), crossing.Took.end());
		const auto part = [&](double share) {
			return crossing.Took.empty() ? 0.0
										 : 1'000.0 * crossing.Took[static_cast<size_t>(
														 share * static_cast<double>(crossing.Took.size() - 1)
													 )];
		};
		std::cout << "detail\tcells-over-link\t" << row << "\tcells_late=" << crossing.Took.size()
				  << "\tmedian_ms=" << part(0.5) << "\tlate_ms=" << part(0.95) << "\tworst_ms=" << part(1.0)
				  << "\tnever=" << crossing.Waiting.size() << "\tnear_missing_percent="
				  << 100.0 * static_cast<double>(crossing.NearMissing) /
						 static_cast<double>(std::max<uint64_t>(crossing.NearCells, 1))
				  << "\tkilobits_used=" << crossing.Sent * 8 / 1'000 / SECONDS
				  << "\tsmallest_range=" << crossing.Smallest << '\n';
	}
}

using namespace cells_over_link_bench;

#define LINK_ROW(kilobits, loss, speed)                                                                      \
	BENCH("Cells over a link · " #kilobits " kbit/s · " #loss " percent lost · " #speed " m/s", SECONDS) {   \
		Cross(kilobits, loss, speed);                                                                        \
	}

LINK_ROW(4000, 0, 8)
LINK_ROW(4000, 2, 8)
LINK_ROW(4000, 10, 8)
LINK_ROW(4000, 30, 8)
LINK_ROW(1000, 0, 8)
LINK_ROW(1000, 2, 8)
LINK_ROW(1000, 10, 8)
LINK_ROW(1000, 30, 8)
LINK_ROW(4000, 2, 30)
LINK_ROW(1000, 2, 30)
LINK_ROW(1000, 10, 30)
