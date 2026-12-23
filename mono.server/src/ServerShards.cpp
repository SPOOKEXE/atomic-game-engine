// One world run as several, each on its own thread or host: what `--split-world`
// asks for, which worlds it makes, and how one becomes a shard.

#include "ProjectWorlds.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/streaming/ShardCommons.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/script/Teleport.hpp>

#include <algorithm>
#include <server/Server.hpp>
#include <vector>

namespace server {
	using namespace engine;

	bool Server::CheckSplitOption() {
		Split.reset();
		if (Settings.SplitWorld.empty()) return true;
		const size_t equals = Settings.SplitWorld.rfind('=');
		if (equals != std::string::npos && equals != 0) {
			const std::string_view whole(Settings.SplitWorld);
			if (const auto cuts = world::ParseCellSplit(whole.substr(equals + 1)))
				Split = world::CellTable::Create(core::Name(whole.substr(0, equals)), *cuts);
		}
		if (!Split) {
			ENGINE_ERROR(
				"--split-world '{}' is not a world and where to cut it, such as Town=x:0 or Town=z:-4,12",
				Settings.SplitWorld
			);
			return false;
		}
		if (!Settings.RecordPath.empty() || !Settings.ReplayPath.empty() || Settings.DataFactory ||
			Settings.Worlds != 1) {
			ENGINE_ERROR("--split-world excludes --record, --replay, --data-factory and --worlds");
			return false;
		}
		for (uint32_t shard = 1; Settings.Listening && !IsHost() && shard < Split->ShardCount(); shard++) {
			const std::string_view name = Split->NameOf(shard).Text();
			if (std::ranges::find(Settings.RemoteWorlds, name) != Settings.RemoteWorlds.end()) continue;
			ENGINE_ERROR(
				"a server that listens serves one world, so --split-world with --listen needs "
				"--remote-world {}",
				name
			);
			return false;
		}
		if (!IsProject(Settings.GamePath)) {
			ENGINE_ERROR("--split-world needs a saved game, because a scene script has no cells to split");
			return false;
		}
		return true;
	}

	bool Server::IsShard(core::Name world) const {
		return Split && Split->ShardOf(world).has_value();
	}

	std::string Server::PlaceOf(core::Name world) const {
		if (IsShard(world)) return std::string(Split->World().Text());
		return std::string(script::SplitInstanceName(world.Text()).Place);
	}

	bool Server::MakeShardWorlds() {
		if (!Split) return true;
		const world::WorldId whole = Worlds().Find(Split->World());
		std::string error;
		// Every shard is read from the same document, so each gives an instance
		// the same handle. The world as the project opened it may not.
		SplitDocument = whole.IsValid() ? game::WriteWorldDocument(Worlds(), whole, error) : std::string();
		if (SplitDocument.empty()) {
			ENGINE_ERROR("--split-world: '{}' is not a world of the game. {}", Split->World().Text(), error);
			return false;
		}
		const std::vector<std::string> &named = IsHost() ? Settings.HostWorlds : Settings.RemoteWorlds;
		for (uint32_t shard = 0; shard < Split->ShardCount(); shard++) {
			const core::Name name = Split->NameOf(shard);
			const world::WorldId taken = Worlds().Find(name);
			if (shard != 0 && taken.IsValid()) {
				ENGINE_ERROR("--split-world needs the name '{}', which a world has", name.Text());
				return false;
			}
			// A host has the shards it was granted, a driver those it did not give away.
			if ((std::ranges::find(named, name.Text()) != named.end()) != IsHost()) continue;
			if (taken.IsValid()) (void)Worlds().Destroy(taken);
			if (!game::ReadWorldDocument(Worlds(), SplitDocument, name, error).IsValid()) {
				ENGINE_ERROR("shard '{}' could not be built: {}", name.Text(), error);
				return false;
			}
		}
		return true;
	}

	bool Server::DistributeShards() {
		if (!Split || IsHost()) return true;
		std::vector<world::WorldId> here;
		for (const world::WorldId id : Worlds().Worlds())
			if (!Worlds().IsRemote(id) && IsShard(Worlds().NameOf(id))) here.push_back(id);
		// With every shard on a host, one is built here to look at and dropped.
		const bool trial = here.empty();
		if (trial) {
			std::string error;
			here.push_back(game::ReadWorldDocument(Worlds(), SplitDocument, Split->World(), error));
			if (!here.front().IsValid() || !OpenCells(here.front())) {
				ENGINE_ERROR("shard '{}' could not be built: {}", Split->World().Text(), error);
				return false;
			}
			PrepareProjectWorld(here.front());
		}
		// All of them were read from one document, so any one has every group.
		std::vector<world::LoadedInstance> loaded;
		(void)Worlds().Enter(here.front(), [&](ecs::Store &store) {
			(void)Split->PlaceGroups(scene::StreamingSpaceOf(store));
			loaded = game::LoadedInCells(store, *Split);
		});
		// Told now and once, where a host would be started again for it forever.
		const bool opened = std::ranges::all_of(here, [this](const world::WorldId id) {
			// `Driver::Distribute` keeps the first blocks for this, one for each shard.
			const uint32_t shard = Split->ShardOf(Worlds().NameOf(id)).value_or(0);
			return OpenShard(id, *Split, shard + 1).has_value();
		});
		if (trial && Worlds().Destroy(here.front()) != world::WorldStatus::Ok) return false;
		Driver_->SetShardTransfers(scene::ShardTransfers());
		return opened && Driver_->Distribute(*Split, ShardOpening(), std::move(loaded));
	}

	std::optional<uint64_t>
	Server::OpenShard(world::WorldId world, const world::CellTable &table, uint32_t block) {
		const core::Name name = Worlds().NameOf(world);
		const auto shard = table.ShardOf(name);
		std::optional<uint64_t> authored;
		std::string error = "the table has no such shard";
		if (shard)
			(void)Worlds().Enter(world, [&](ecs::Store &store) {
				authored = game::OpenWorldShard(store, table, *shard, block, error);
			});
		if (!authored) ENGINE_ERROR("world '{}' cannot be split: {}", name.Text(), error);
		return authored;
	}

	void Server::SendPlayersToSpawn(double nowSeconds) {
		if (!Split || nowSeconds < SpawnRetryAt) return;
		Worlds().Enter(PrimaryWorld, [&](ecs::Store &store) {
			const auto *settings = store.Get<scene::PlayersServiceComponent>(scene::PlayersOf(store));
			if (!store.HasResource<scene::WorldShard>() || (settings != nullptr && !settings->CharacterAutoLoads))
				return;
			for (const auto &[index, occupant] : Players) {
				const ecs::Entity player = occupant.Instance;
				if (!scene::IsHere(store, player) || script::IsTeleporting(store, player)) continue;
				// The spawn is here since they came.
				if (scene::IsHeldForSpawn(store, player) && !scene::SpawnShardOf(store, player).IsValid())
					scene::ReleaseHeld(store, player);
				// Nobody has loaded one yet, or the time to wait for the next is over.
				const auto *waiting = store.Get<scene::PlayerRespawn>(player);
				if (scene::CharacterOf(store, player) != ecs::NULL_ENTITY &&
					(waiting == nullptr || store.Time().Tick < waiting->DueTick))
					continue;
				script::TeleportRefusal refusal;
				if (!scene::SpawnShardOf(store, player).IsValid() ||
					script::SendToSpawnShard(store, player, refusal))
					continue;
				// Its host may be starting. Asking every tick would only fill the log.
				SpawnRetryAt = nowSeconds + 1.0;
				ENGINE_WARN("server: a player waits for the shard their spawn is in: {}", refusal.Message);
			}
		});
	}

	bool Server::StopServingWithoutDriver(double nowSeconds) {
		constexpr double SILENCE_SECONDS = 2.0;
		if (!Split || Replication == nullptr || nowSeconds - BegunAt < SILENCE_SECONDS) return false;
		// Whoever asks to come in is not answered either: only a tick polls.
		if (Replication->Count() == 0) return false;
		ENGINE_WARN(
			"host '{}' has heard no tick for {} seconds and stops serving {} client(s)",
			Settings.HostName,
			SILENCE_SECONDS,
			Replication->Count()
		);
		// A driver that stopped inside a tick finds it cancelled.
		HostExchange->Disconnect();
		Replication->DisconnectAll(nowSeconds);
		return true;
	}

	world::ShardOpener Server::ShardOpening() {
		return [this](world::WorldId world, const world::CellTable &table, uint32_t, uint32_t block) {
			std::optional<uint64_t> authored = OpenShard(world, table, block);
			const bool runs =
				std::ranges::any_of(Runtimes, [world](const auto &entry) { return entry.first == world; });
			// Only now is it known which scripts are this shard's to run.
			if (authored && !runs && !StartScriptsOf(world)) authored.reset();
			return authored;
		};
	}
}
