// A split world changes the host that serves this client when its player walks from
// one shard to the next. The replica, its scripts and its content stay, and only the
// connection under them is another one. `game/ShardFollow.hpp` draws the exchange.

#include "RouteEndpoint.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <client/Client.hpp>
#include <client/Replicated.hpp>

namespace client {
	using namespace engine;

	bool Client::PumpShards(double nowSeconds) {
		if (Settings.PresentationSession != 0 || Connection == nullptr) return false;
		if (Shards.Overdue(nowSeconds)) {
			ENGINE_WARN("client: '{}' did not give this client its player", Shards.Crossed());
			ReleaseSession();
			PlanRedial(nowSeconds);
			return true;
		}
		if (Connection->Admitted() && !Connection->Live() && !Shards.HostLost(nowSeconds)) return false;
		const auto &near = Shards.Shards(nowSeconds);
		if (near.empty() && ShardsBeside.empty()) return !Shards.Crossed().empty();
		ENGINE_PROFILE_CAT("client shards", core::ProfileCategory::Network);

		std::erase_if(ShardsBeside, [&](const ShardBeside &beside) {
			return beside.Connection->Failed() ||
				   std::ranges::none_of(near, [&](const auto &each) { return each.Route == beside.Route; });
		});
		for (const auto &each : near) {
			const bool open = std::ranges::any_of(ShardsBeside, [&](const ShardBeside &beside) {
				return beside.Route == each.Route;
			});
			if (!open && !OpenShard(each.Route, nowSeconds)) return false;
		}
		for (ShardBeside &beside : ShardsBeside) {
			const std::string &world = beside.Route.World;
			if (beside.Claimed)
				Universe_->Enter(Replicated, [&](ecs::Store &store) {
					beside.Connection->Pump(nowSeconds, &store);
				});
			else
				beside.Connection->Pump(nowSeconds);
			for (auto &message : beside.Connection->Take()) {
				const auto answer = Shards.Answer(message);
				if (!answer) {
					beside.Heard.push_back(std::move(message));
					continue;
				}
				if (answer->Kind == game::ShardFollowKind::Claimed) {
					AdoptShard(beside, *answer, nowSeconds);
				} else {
					ENGINE_WARN("client: '{}' has no player for this client", world);
					ReleaseSession();
					PlanRedial(nowSeconds);
				}
				return true;
			}
			if (!beside.Connection->Ready() || beside.Claimed) continue;
			if (Shards.Crossed() == world) {
				beside.Claimed = beside.Connection->Send(Shards.Claim(), nowSeconds);
			} else if (const auto ready = Shards.ReadyFor(world);
					   !ready.empty() && Connection->SendUser(ready, nowSeconds)) {
				Shards.MarkTold(world);
			}
		}
		return !Shards.Crossed().empty();
	}

	bool Client::OpenShard(const game::ShardFollowMessage &route, double nowSeconds) {
		auto socket = OpenSocket(3);
		if (socket == nullptr || !ClientIdentity) return false;
		replication::ConnectorSettings connecting;
		connecting.ClientIdentity = &*ClientIdentity;
		connecting.ServerIdentity = route.Identity;
		connecting.Quic.BytesPerTick = connecting.Session.Link.BytesPerTick;
		game::ShardFollowMessage greeting = route;
		greeting.Kind = game::ShardFollowKind::Standby;
		ShardBeside beside;
		beside.Route = route;
		beside.Endpoint = RouteEndpoint(ConnectedServer, route.Address, route.Port);
		beside.Connection = std::make_unique<replication::Standby>(
			std::move(socket),
			beside.Endpoint,
			nowSeconds,
			connecting,
			game::EncodeShardFollow(greeting),
			game::SHARD_REPEAT_SECONDS
		);
		ShardsBeside.push_back(std::move(beside));
		return true;
	}

	void Client::AdoptShard(ShardBeside &beside, const game::ShardFollowMessage &answer, double nowSeconds) {
		auto opened = beside.Connection->Release();
		std::vector<replication::Input> carried;
		for (const replication::Input &input : Connection->Unconfirmed())
			if (input.Tick > answer.InputThrough) carried.push_back(input);
		if (!opened.Link->ResumeInputs(carried, answer.InputThrough))
			ENGINE_WARN("client: {} inputs were lost at the border", carried.size());

		// What sends over the old connection goes before it does.
		const bool delivered = ContentState->Client != nullptr && !ContentState->PackagedOnly;
		ContentState->Client.reset();
		ContentState->Relay.reset();
		Discovery.reset();
		// Said by that host for a world this client does not hold all of yet. The
		// next host's copy of the world has it, so they wait for that one.
		auto held = Connection->TakeHeld();
		Connection->Disconnect(nowSeconds);
		Connection = std::move(opened.Link);
		Socket = std::move(opened.Wire);
		Connection->OnTiming(scene::SynchronizeWeatherClocks);
		Connection->OnUserState(scene::AcceptWeatherClockUpdate);
		Connection->OnUserMessage([this](std::span<const std::byte> message) {
			ReceiveServerMessage(message);
		});
		ConnectedServer = beside.Endpoint;
		Settings.ConnectAddress = beside.Endpoint.Text();
		Settings.ServerKey = beside.Route.Identity.ToHex();
		ContentState->RelayName = Settings.ConnectAddress;
		ContentState->Relay =
			std::make_unique<ContentLink>([connection =
											   Connection.get()](std::span<const std::byte> payload) {
				return connection->SendUser(payload, core::Clock::Seconds());
			});
		ResetPlayPresentation();
		LinkRecord.Clear();
		ShardLanding = true;

		Universe_->Enter(Replicated, [&](ecs::Store &store) {
			store.SetResource(scene::LocalPlayer{answer.Player});
			if (const auto *replica = store.Resource<world::Replica>()) {
				auto identity = *replica;
				identity.Of = core::Name(answer.World);
				store.SetResource(identity);
			}
			// The next shard counts its own ticks.
			if (auto *prediction = store.ResourceMutable<LocalPlayerPrediction>())
				prediction->AuthorityTick = 0;
			if (store.HasResource<NativePlayerPrediction>()) store.SetResource(NativePlayerPrediction{});
		});

		// What that host said while this client only waited there.
		const auto heard = std::move(beside.Heard);
		ShardsBeside.clear();
		Shards.Arrived();
		if (!Connection->Joined()) {
			Connection->Resume(std::move(held), nowSeconds);
		} else {
			for (const auto &message : held)
				ReceiveServerMessage(message);
		}
		for (const auto &message : heard)
			ReceiveServerMessage(message);
		if (delivered && ContentState->Client == nullptr) (void)BuildContentClient(*ContentState);
		core::Metrics::Count("client.shard.crossings", 1.0);
		ENGINE_INFO("client: now served '{}' by {}", answer.World, Settings.ConnectAddress);
	}

	void Client::LandInShard(ecs::Store &store) {
		if (!ShardLanding || Connection->Applied() == 0) return;
		ShardLanding = false;
		// What it interpolated was on the clock of the shard it left.
		if (auto *buffer = store.ResourceMutable<replication::SnapshotBuffer>()) buffer->Clear();
	}
}
