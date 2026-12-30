// The clients of a shard whose players come from, or go to, another one. The exchange
// is drawn in `game/ShardFollow.hpp`.

#include "CellInterest.hpp"
#include "ShardClients.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/ShardFollow.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/WorldShard.hpp>

#include <algorithm>
#include <network/SessionKey.hpp>
#include <server/Server.hpp>

namespace server {

	namespace {
		using namespace engine;

		constexpr std::string_view CHANNEL = "shard-follow";
		// How often another host is asked for its address while somebody is near.
		constexpr double ASK_SECONDS = 2.0;
		// An address nobody confirmed for this long is not given out.
		constexpr double ROUTE_SECONDS = 8.0;
		constexpr size_t MAXIMUM_CLAIMS = 256;
		// How often it is asked where somebody without a body will spawn, which looks at
		// every pad, and how long that is good for once they have one.
		constexpr double SPAWN_ASK_SECONDS = 1.0;
		constexpr double SPAWN_KEEP_SECONDS = 2.0;
	}

	bool Server::OpenShardClients() {
		if (!IsShard(Worlds().NameOf(PrimaryWorld)) || Worlds().IsRemote(PrimaryWorld)) return true;
		const auto endpoint = Worlds().OpenPresentation(PrimaryWorld, core::Name(CHANNEL));
		if (endpoint.Status != world::PresentationStatus::Ok) return false;
		Following = std::make_unique<ShardClients>();
		Following->Endpoint = endpoint.Address;
		Replication->SetWithheld([this](replication::ClientId client) {
			const auto found = Following->Travellers.find(client.Index);
			return found != Following->Travellers.end() && found->second.Client == client &&
				   (found->second.Passing || found->second.LeftAt != 0.0);
		});
		return true;
	}

	void Server::ReceiveShardRoutes(double nowSeconds) {
		const core::Name mine = Worlds().NameOf(PrimaryWorld);
		for (const auto &message : Worlds().TakePresentation(Following->Endpoint)) {
			game::ShardFollowMessage asked;
			if (message.To != Following->Endpoint || message.From.Channel != CHANNEL ||
				!game::DecodeShardFollow(message.Payload, asked) || !Split->ShardNamed(message.From.World))
				continue;
			if (asked.Kind == game::ShardFollowKind::Ask && asked.World == mine.Text()) {
				asked.Kind = game::ShardFollowKind::Route;
				asked.Port = ListeningOn().Port;
				asked.Address = PublicAddress;
				if (!Identity || asked.Port == 0) continue;
				asked.Identity = Identity->Public();
				(void)Worlds().SendPresentation(
					PrimaryWorld,
					Following->Endpoint,
					message.From,
					message.Correlation,
					game::EncodeShardFollow(asked)
				);
				continue;
			}
			// Only a shard itself says where it is.
			if (asked.Kind != game::ShardFollowKind::Route || asked.World != message.From.World) continue;
			asked.Address = ForwardedAddress(asked.Address);
			ShardClients::Route &route = Following->Routes[asked.World];
			route.Message = std::move(asked);
			route.HeardAt = nowSeconds;
		}
	}

	bool Server::AskForRoute(const std::string &world, double nowSeconds) {
		const world::WorldId there = Worlds().Find(core::Name(world));
		const auto endpoint = Worlds().LookupPresentation(there, CHANNEL);
		ShardClients::Route &route = Following->Routes[world];
		// Its host is gone, or it runs under another one by now.
		if (endpoint.Generation == 0 || endpoint != route.Asked) {
			route = {};
			if (endpoint.Generation == 0) return false;
		}
		if (nowSeconds >= route.AskAt) {
			game::ShardFollowMessage ask;
			ask.World = world;
			if (Worlds().SendPresentation(
					PrimaryWorld, Following->Endpoint, endpoint, 0, game::EncodeShardFollow(ask)
				) == world::PresentationStatus::Ok) {
				route.Asked = endpoint;
				route.AskAt = nowSeconds + ASK_SECONDS;
			}
		}
		return route.HeardAt != 0.0 && nowSeconds - route.HeardAt < ROUTE_SECONDS;
	}

	void Server::PumpShardClients(double nowSeconds) {
		if (!Following) return;
		ENGINE_PROFILE_CAT("Server::PumpShardClients", core::ProfileCategory::Network);
		ReceiveShardRoutes(nowSeconds);

		ENGINE_DELTA("server.shards.clients.pump");
		std::vector<uint32_t> gone;
		std::vector<ecs::Entity> abandoned;
		Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
			const auto *shard = store.Resource<scene::WorldShard>();
			if (shard == nullptr) return;
			for (auto &[index, occupant] : Players) {
				const replication::ClientId client{index, occupant.Generation};
				ShardClients::Traveller &traveller = Following->Travellers[index];
				if (traveller.Client != client) {
					traveller = {};
					traveller.Client = client;
				}
				if (!scene::IsHere(store, occupant.Instance)) {
					// One that is neither here nor on its way is there. A script that destroyed
					// it instead is found out when the claim is refused. One who is at the home
					// shard for a character may well be back.
					const auto *copy = store.Get<scene::ShardGhost>(occupant.Instance);
					if (scene::IsSealed(store, occupant.Instance) ||
						scene::IsBeingBorn(store, occupant.Instance)) {
						traveller.Passing = true;
					} else if (copy != nullptr || traveller.Passing || traveller.ReadyFor != 0) {
						traveller.Passing = true;
						traveller.GoneTo = copy != nullptr			 ? copy->Owner
										   : traveller.ReadyFor == 0 ? 0
																	 : traveller.ReadyFor - 1;
						gone.push_back(index);
					}
					continue;
				}
				traveller.Passing = false;
				const auto *held = store.Get<scene::ShardPassenger>(occupant.Instance);
				scene::ShardPassenger passenger = held == nullptr ? scene::ShardPassenger{} : *held;
				if (passenger.Token == game::ShardFollowToken{}) {
					const auto secret = network::SessionKey::Draw();
					const auto key = Replication->IdentityOf(client);
					if (!secret || !key) continue;
					passenger.Token = secret->Tag({});
					passenger.Identity = key->Value;
				}
				traveller.Token = passenger.Token;

				core::Vector3 at;
				std::vector<uint32_t> near;
				if (ViewpointOf(client, at))
					near = scene::ShardsNear(store, at, game::SHARD_APPROACH_DISTANCE);
				// The client gets ready for the shard of its next body in the time it waits
				// for one.
				if (store.Has<scene::PlayerRespawn>(occupant.Instance)) {
					traveller.SpawnUntil = nowSeconds + SPAWN_KEEP_SECONDS;
					if (nowSeconds >= traveller.SpawnAskAt) {
						traveller.SpawnAskAt = nowSeconds + SPAWN_ASK_SECONDS;
						traveller.SpawnsIn =
							shard->Table.ShardOf(scene::SpawnShardOf(store, occupant.Instance));
					}
				}
				if (traveller.SpawnsIn && nowSeconds < traveller.SpawnUntil &&
					std::ranges::find(near, *traveller.SpawnsIn) == near.end())
					near.push_back(*traveller.SpawnsIn);
				if (passenger.ReadyFor != 0 && std::ranges::find(near, passenger.ReadyFor - 1) == near.end())
					passenger.ReadyFor = 0;
				std::erase_if(traveller.ToldAt, [&](const auto &told) {
					return std::ranges::find(near, told.first) == near.end();
				});
				for (const uint32_t other : near) {
					const std::string name(shard->Table.NameOf(other).Text());
					if (!AskForRoute(name, nowSeconds)) {
						if (passenger.ReadyFor == other + 1) passenger.ReadyFor = 0;
						continue;
					}
					double &told =
						traveller.ToldAt.try_emplace(other, -game::SHARD_REPEAT_SECONDS).first->second;
					if (nowSeconds - told < game::SHARD_REPEAT_SECONDS) continue;
					game::ShardFollowMessage route = Following->Routes[name].Message;
					route.Token = passenger.Token;
					if (Replication->SendTo(client, game::EncodeShardFollow(route), nowSeconds))
						told = nowSeconds;
				}
				traveller.ReadyFor = passenger.ReadyFor;
				if (held == nullptr || !(*held == passenger)) store.Set(occupant.Instance, passenger);
			}

			// Who came over the border and was never asked for, as when its client died.
			std::erase_if(Following->Arrivals, [&](const auto &arrival) {
				return !scene::IsHere(store, ecs::Entity{arrival.first});
			});
			store.EachChild(scene::PlayersOf(store), [&](ecs::Entity player) {
				if (!store.Has<scene::ShardPassenger>(player)) return;
				const bool owned = std::ranges::any_of(Players, [player](const auto &entry) {
					return entry.second.Instance == player;
				});
				if (owned) {
					Following->Arrivals.erase(player.Id);
					return;
				}
				const auto since = Following->Arrivals.try_emplace(player.Id, nowSeconds).first;
				if (nowSeconds - since->second >= game::SHARD_CLAIM_SECONDS) abandoned.push_back(player);
			});
			for (const ecs::Entity player : abandoned) {
				ENGINE_WARN(
					"server: nobody claimed '{}', who came over the border",
					store.InstanceNameOf(player).Text()
				);
				(void)scene::RemoveCharacter(store, player);
				store.DestroyInstance(player);
				Following->Arrivals.erase(player.Id);
			}
		});

		for (const uint32_t index : gone) {
			ShardClients::Traveller &traveller = Following->Travellers[index];
			const std::string world(Split->NameOf(traveller.GoneTo).Text());
			// It may have to go where it was never told of, as when its team changed while it
			// waited for a body. It is told the way first then.
			if (AskForRoute(world, nowSeconds)) {
				game::ShardFollowMessage route = Following->Routes[world].Message;
				route.Token = traveller.Token;
				if (!Replication->SendTo(traveller.Client, game::EncodeShardFollow(route), nowSeconds))
					continue;
			} else if (!traveller.ToldAt.contains(traveller.GoneTo)) {
				continue;
			}
			game::ShardFollowMessage crossed;
			crossed.Kind = game::ShardFollowKind::Crossed;
			crossed.World = world;
			crossed.Token = traveller.Token;
			// The player is over there with all it had, so nothing is destroyed here.
			if (!Replication->SendTo(traveller.Client, game::EncodeShardFollow(crossed), nowSeconds))
				continue;
			Players.erase(index);
			ForgetClientViewpoint(traveller.Client);
			traveller.Passing = false;
			traveller.LeftAt = nowSeconds;
			core::Metrics::Count("server.shard.players_out", 1.0);
		}

		std::erase_if(Following->Claims, [&](const ShardClients::Claim &claim) {
			if (GivePassenger(claim.Client, claim.Request)) return true;
			if (nowSeconds < claim.Until) return false;
			game::ShardFollowMessage refusal = claim.Request;
			refusal.Kind = game::ShardFollowKind::Refused;
			(void)Replication->SendTo(claim.Client, game::EncodeShardFollow(refusal), nowSeconds);
			ENGINE_WARN(
				"server: client {} claimed a player who did not come over the border", claim.Client.Index
			);
			return true;
		});

		// The client closes this connection itself, once it stands on the other one.
		std::vector<replication::ClientId> done;
		for (const auto &[index, traveller] : Following->Travellers)
			if (traveller.LeftAt != 0.0 && nowSeconds - traveller.LeftAt >= game::SHARD_CLAIM_SECONDS)
				done.push_back(traveller.Client);
		for (const replication::ClientId client : done) {
			Following->Travellers.erase(client.Index);
			Replication->Disconnect(client, nowSeconds);
		}
	}

	bool Server::ReceiveShardFollow(replication::ClientId client, std::span<const std::byte> payload) {
		game::ShardFollowMessage message;
		if (!game::DecodeShardFollow(payload, message)) return false;
		if (!Following) return true;
		if (message.Kind == game::ShardFollowKind::Standby) {
			// Nobody is waited for any longer than somebody says they still wait.
			if (Players.contains(client.Index)) return true;
			AwaitingPlayer.insert_or_assign(
				client.Index, PlayerWait{client.Generation, PollNow + game::SHARD_STANDBY_SECONDS}
			);
			return true;
		}
		if (message.Kind == game::ShardFollowKind::Ready) {
			const auto found = Players.find(client.Index);
			const auto to = Split->ShardNamed(message.World);
			if (found == Players.end() || found->second.Generation != client.Generation || !to) return true;
			Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
				const auto *held = store.Get<scene::ShardPassenger>(found->second.Instance);
				if (held == nullptr || held->Token != message.Token) return;
				scene::ShardPassenger passenger = *held;
				passenger.ReadyFor = *to + 1;
				store.Set(found->second.Instance, passenger);
				Following->Travellers[client.Index].ReadyFor = passenger.ReadyFor;
			});
			return true;
		}
		if (message.Kind != game::ShardFollowKind::Claim) return true;
		AwaitingPlayer.insert_or_assign(
			client.Index, PlayerWait{client.Generation, PollNow + game::SHARD_CLAIM_SECONDS}
		);
		ShardClients::Claim claim{client, std::move(message), PollNow + game::SHARD_CLAIM_SECONDS};
		const bool waits = std::ranges::any_of(Following->Claims, [&](const ShardClients::Claim &other) {
			return other.Client == client;
		});
		if (!waits && !GivePassenger(claim.Client, claim.Request) &&
			Following->Claims.size() < MAXIMUM_CLAIMS)
			Following->Claims.push_back(std::move(claim));
		return true;
	}

	bool Server::GivePassenger(replication::ClientId client, const game::ShardFollowMessage &request) {
		const auto key = Replication->IdentityOf(client);
		if (!key || Players.contains(client.Index)) return true;
		game::ShardFollowMessage answer = request;
		answer.Kind = game::ShardFollowKind::Claimed;
		answer.World = Worlds().NameOf(PrimaryWorld).Text();
		Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
			const ecs::Entity player = scene::PassengerOf(store, request.Token, key->Value);
			const bool taken = std::ranges::any_of(Players, [player](const auto &entry) {
				return entry.second.Instance == player;
			});
			if (player == ecs::NULL_ENTITY || taken) return;
			scene::ShardPassenger passenger = *store.Get<scene::ShardPassenger>(player);
			passenger.ReadyFor = 0;
			store.Set(player, passenger);
			answer.Player = player;
			answer.InputThrough = passenger.InputThrough;
			Players[client.Index] = Occupant{player, client.Generation};
			CellInterest::Welcome(store, player);
			Following->Arrivals.erase(player.Id);
		});
		if (answer.Player == ecs::NULL_ENTITY) return false;
		ReplyToAdmission(client, game::EncodeShardFollow(answer));
		AwaitingPlayer.insert_or_assign(client.Index, PlayerWait{client.Generation, 0.0});
		core::Metrics::Count("server.shard.players_in", 1.0);
		return true;
	}

	bool Server::TakesInput(ecs::Store &store, ecs::Entity player, uint64_t tick) {
		const auto *held = store.Get<scene::ShardPassenger>(player);
		if (held == nullptr) return true;
		// The shard before this one had it, or it came twice.
		if (tick <= held->InputThrough) return false;
		scene::ShardPassenger passenger = *held;
		passenger.InputThrough = tick;
		passenger.InputsTaken++;
		store.Set(player, passenger);
		return true;
	}
}
