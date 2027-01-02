#include "Births.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using Stage = ShardBirth::Stage;

		bool IsAt(const ecs::Store &store, Entity player, Stage stage) {
			const auto *birth = store.Get<ShardBirth>(player);
			return birth != nullptr && birth->At == stage;
		}
	}

	void WantCharacter(ecs::Store &store, Entity player) {
		if (IsHere(store, player) && store.IsA(player, PlayerClass())) store.Set(player, ShardBirth{});
	}

	bool LeaveForBirth(ecs::Store &store, Entity player) {
		const auto *shard = store.Resource<WorldShard>();
		if (shard == nullptr || shard->IsHome() || !IsHere(store, player) || IsAt(store, player, Stage::Here))
			return false;
		(void)RemoveCharacter(store, player);
		if (store.Has<PlayerRespawn>(player)) store.Remove<PlayerRespawn>(player);
		store.Set(player, ShardBirth{});
		return true;
	}

	bool IsBornHere(const ecs::Store &store, Entity player) {
		const auto *shard = store.Resource<WorldShard>();
		return IsAt(store, player, Stage::Here) ||
			   (IsAt(store, player, Stage::Wanted) && (shard == nullptr || shard->IsHome()));
	}

	void WasBorn(ecs::Store &store, Entity player, Entity model) {
		const auto *shard = store.Resource<WorldShard>();
		if (shard == nullptr) return;
		const bool came = IsAt(store, player, Stage::Wanted);
		const auto *rig = store.Get<Character>(model);
		const auto *root = rig == nullptr ? nullptr : store.Get<Transform>(rig->Root);
		const world::CellSpace space = StreamingSpaceOf(store);
		const auto cell = root == nullptr ? std::nullopt : space.OwnerOf(root->Frame.Position);
		if (!shard->IsHome() || !cell || shard->Owns(*cell, space)) {
			if (store.Has<ShardBirth>(player)) store.Remove<ShardBirth>(player);
			return;
		}
		store.Set(player, ShardBirth{came ? Stage::Passing : Stage::Waiting});
		// Its ground is in the other shard.
		store.Set(model, Suspended{});
		std::vector<Entity> rows;
		store.EachDescendant(model, [&](Entity row) { rows.push_back(row); });
		for (const Entity row : rows)
			store.Set(row, Suspended{});
	}

	void EndBirth(ecs::Store &store, Entity player) {
		if (!store.Has<ShardBirth>(player)) return;
		store.Remove<ShardBirth>(player);
		const auto *shard = store.Resource<WorldShard>();
		const Entity model = CharacterOf(store, player);
		if (model != NULL_ENTITY && shard != nullptr && !shard->IsHome())
			NoteCharacterAdded(store, player, model);
	}

	void TakeUnborn(const ecs::Store &store, size_t most, std::vector<LeavingSet> &out) {
		const auto *shard = store.Resource<WorldShard>();
		if (shard == nullptr || shard->IsHome()) return;
		store.EachChild(PlayersOf(store), [&](Entity player) {
			// One with a body was asked for by a script, and loses it in the next tick.
			if (out.size() < most && IsHere(store, player) && IsAt(store, player, Stage::Wanted) &&
				CharacterOf(store, player) == NULL_ENTITY)
				out.push_back({0, {player}});
		});
	}

	void KeepsBirths(ecs::Store &store, const LeavingSet &set) {
		for (const Entity player : set.Roots) {
			if (!store.Has<ShardBirth>(player)) continue;
			if (IsAt(store, player, Stage::Wanted))
				store.Set(player, ShardBirth{Stage::Here});
			else
				EndBirth(store, player);
		}
	}

	bool IsBeingBorn(const ecs::Store &store, Entity player) {
		const auto *ghost = store.Get<ShardGhost>(player);
		return ghost != nullptr && ghost->Owner == 0 && store.Has<ShardBirth>(player);
	}

	bool WaitsForBirth(const ecs::Store &store, Entity instance) {
		bool waits = false;
		const_cast<ecs::Store &>(store).Each<const ShardBirth>([&](Entity player, const ShardBirth &) {
			const Entity body = CharacterOf(store, player);
			waits = waits || store.IsDescendantOf(instance, player) ||
					(body != NULL_ENTITY && store.IsDescendantOf(instance, body));
		});
		return waits;
	}

	void RegisterShardBirthComponent() {
		ecs::Components::Register<ShardBirth>("scene.ShardBirth");
	}
}
