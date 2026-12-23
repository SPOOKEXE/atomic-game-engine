#include "Births.hpp"
#include "CommonRows.hpp"
#include "ShardSets.hpp"
#include "ShardTables.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;

		std::vector<Entity> EntitiesOf(const std::vector<uint64_t> &handles) {
			std::vector<Entity> entities;
			entities.reserve(handles.size());
			for (const uint64_t handle : handles)
				entities.push_back(Entity{handle});
			return entities;
		}

		void
		Admitted(ecs::Store &store, const std::vector<Entity> &handles, const std::vector<Entity> &roots) {
			const world::CellSpace space = StreamingSpaceOf(store);
			for (const Entity handle : handles)
				if (store.Has<Suspended>(handle)) store.Remove<Suspended>(handle);
			for (const Entity root : roots) {
				if (store.ParentOf(root) == NULL_ENTITY) (void)store.SetParent(root, WorkspaceOf(store));
				// A player, and a joint that is straight under Workspace, are in no cell.
				if (StreamedRootOf(store, root) != root) continue;
				const core::Vector3 at = StreamingPivotOf(store, root);
				(void)ReadyCellAt(store, at);
				if (!store.Has<CellMember>(root)) continue;
				if (const auto cell = space.OwnerOf(at))
					store.Set(root, CellMember{*cell});
				else
					store.Remove<CellMember>(root);
				if (store.Has<CellCoverage>(root)) store.Remove<CellCoverage>(root);
			}
		}
	}

	namespace {
		// A player who comes without the body this shard has a copy of has lost it. It goes while
		// the old row still says whose it is, or nobody hears `CharacterRemoving`.
		void DropLeftBodies(ecs::Store &store, const std::vector<Entity> &handles) {
			for (const Entity handle : handles) {
				if (!store.Has<ShardGhost>(handle) || !store.IsA(handle, PlayerClass())) continue;
				const Entity body = CharacterOf(store, handle);
				if (store.Has<ShardGhost>(body) && std::ranges::find(handles, body) == handles.end())
					DropCopy(store, body);
			}
		}
	}

	// Gives up handles that have no row here any more. Those this store mints stay
	// taken, or it would give the index of a body that lives elsewhere to a new one.
	void ForgetInstances(ecs::Store &store, const std::vector<Entity> &handles) {
		std::vector<Entity> free;
		for (const Entity handle : handles)
			if (ecs::Store::HandleBlockOf(handle) != store.HandleBlock()) free.push_back(handle);
		store.DiscardShelved(free);
	}

	// Takes out whatever of a set is live here, which a shard that went back in time
	// still has.
	void WithdrawInstances(ecs::Store &store, const std::vector<Entity> &handles) {
		std::unordered_set<uint64_t> named;
		for (const Entity handle : handles)
			named.insert(handle.Id);
		std::vector<Entity> roots;
		for (const Entity handle : handles)
			if (store.Alive(handle) && store.ClassOf(handle).IsValid() &&
				!named.contains(store.ParentOf(handle).Id))
				roots.push_back(handle);
		for (const Entity root : roots) {
			// Alive no more when it was below another one of them.
			if (!store.Alive(root) || !store.ClassOf(root).IsValid()) continue;
			core::ByteWriter unread;
			if (!store.Shelve({&root, 1}, unread)) store.DestroyInstance(root);
		}
	}

	void ExpectInstances(ecs::Store &store, const std::vector<Entity> &handles) {
		std::vector<Entity> missing;
		for (const Entity handle : handles) {
			// Its own handles were kept for it, and whatever wrote on one meanwhile meant
			// a body that was not here.
			if (store.Alive(handle) && !store.ComponentsOf(handle).empty()) {
				ENGINE_WARN_EVERY(
					10.0,
					"shard: '{}' was written on a body that was in another shard",
					ecs::Components::Describe(store.ComponentsOf(handle).front()).Name.Text()
				);
				store.Destroy(handle);
			}
			if (!store.Alive(handle)) missing.push_back(handle);
		}
		store.CreateAt(missing);
	}

	void SealLeavingSets(ecs::Store &store, size_t bytes, std::vector<world::ShardOffer> &out) {
		namespace crossing_limits = world::shard_transfer_limits;
		if (!store.HasResource<WorldShard>()) return;
		std::vector<LeavingSet> sets;
		TakeUnborn(store, crossing_limits::OFFERS, sets);
		TakeLeavingSets(store, crossing_limits::OFFERS, sets);
		if (sets.empty()) return;
		ENGINE_PROFILE_CAT("scene.SealLeavingSets", core::ProfileCategory::ECS);
		size_t used = 0;
		for (const LeavingSet &set : sets) {
			// One that does not fit is found again some ticks later.
			if (used + crossing_limits::BYTES > bytes) return;
			world::ShardOffer offer;
			offer.To = set.To;
			for (const Entity root : set.Roots) {
				offer.Handles.push_back(root.Id);
				store.EachDescendant(root, [&](Entity below) { offer.Handles.push_back(below.Id); });
			}
			NotePassing(store, set.Roots, true);
			const HandingOver passes(store);
			std::vector<KeptCopy> copies;
			std::vector<KeptPlayer> players;
			for (const Entity root : set.Roots) {
				if (KeptCopy copy; CopyForGhost(store, root, copy)) copies.push_back(std::move(copy));
				if (KeptPlayer copy; CopyPlayer(store, root, set.To, copy))
					players.push_back(std::move(copy));
			}
			core::ByteWriter writer;
			const bool sealed =
				offer.Handles.size() <= crossing_limits::HANDLES && ShelveNamed(store, set.Roots, writer);
			if (sealed && writer.Size() <= crossing_limits::BYTES) {
				offer.Payload = writer.TakeBytes();
				used += offer.Payload.size() + offer.Handles.size() * sizeof(uint64_t);
				store.ResourceMutable<WorldShard>()->Sealed.push_back({offer.Handles, offer.Payload});
				for (const KeptCopy &copy : copies)
					LeaveGhost(store, copy, set.To);
				for (const KeptPlayer &copy : players)
					LeavePlayer(store, copy);
				out.push_back(std::move(offer));
				continue;
			}
			if (sealed) {
				core::ByteReader reader(writer.Bytes());
				std::vector<Entity> roots;
				if (!UnshelveNamed(store, reader, roots)) ENGINE_ERROR("shard: a set was lost at the border");
			}
			KeepsBirths(store, set);
			core::Metrics::Count("shard.crossings.refused", 1.0);
			ENGINE_WARN_EVERY(
				10.0,
				"'{}' is too large to change shard, or holds what cannot be saved, so it stops at the border",
				store.InstanceNameOf(set.Roots.front()).Text()
			);
		}
	}

	void ReleaseSealedSets(ecs::Store &store) {
		const auto *shard = store.Resource<WorldShard>();
		if (shard == nullptr || shard->Sealed.empty()) return;
		const HandingOver passes(store);
		for (const SealedSet &set : std::exchange(store.ResourceMutable<WorldShard>()->Sealed, {})) {
			// The ghosts it left.
			WithdrawInstances(store, EntitiesOf(set.Handles));
			core::ByteReader reader(set.Bytes);
			std::vector<Entity> roots;
			if (!UnshelveNamed(store, reader, roots)) ENGINE_ERROR("shard: a set was lost at the border");
		}
	}

	bool TakeShardTransfer(ecs::Store &store, const world::ShardTransfer &transfer) {
		if (!store.HasResource<WorldShard>()) return false;
		ENGINE_PROFILE_CAT("scene.TakeShardTransfer", core::ProfileCategory::ECS);
		if (transfer.Cell) return TakeShardCell(store, transfer);
		std::vector<Entity> handles = EntitiesOf(transfer.Handles);
		// What has left stays to be seen from here.
		if (!transfer.Arriving)
			std::erase_if(handles, [&](Entity handle) { return store.Has<ShardGhost>(handle); });
		if (transfer.Arriving) DropLeftBodies(store, handles);
		const KeptStates states = StatesOf(store, handles);
		// Whatever is live here is from before this entry, whichever way it went.
		{
			NotePassing(store, handles, !transfer.Arriving);
			const HandingOver passes(store);
			WithdrawInstances(store, handles);
		}
		if (transfer.Arriving) {
			ExpectInstances(store, handles);
			core::ByteReader reader(transfer.Payload);
			std::vector<Entity> roots;
			if (!UnshelveNamed(store, reader, roots)) {
				ForgetInstances(store, handles);
				return false;
			}
			Admitted(store, handles, roots);
			NotePassing(store, roots, false);
			ShowAgain(store, handles);
			NoteStates(store, states);
			core::Metrics::Count("shard.crossings.in", 1.0);
		} else {
			auto &sealed = store.ResourceMutable<WorldShard>()->Sealed;
			std::erase_if(sealed, [&](const SealedSet &set) { return set.Handles == transfer.Handles; });
			ForgetInstances(store, handles);
			if (transfer.Sequence != 0) core::Metrics::Count("shard.crossings.out", 1.0);
		}
		if (transfer.Sequence != 0) store.ResourceMutable<WorldShard>()->Applied = transfer.Sequence;
		return true;
	}

	namespace {
		bool IsSoundMotion(const Motion &motion) {
			return IsFiniteVector(motion.Linear) && IsFiniteVector(motion.Angular);
		}
	}

	bool IsSlotOfOwn(const ecs::Store &store, Entity handle) {
		const Entity live = store.LiveAt(static_cast<uint32_t>(handle.Id));
		return live != NULL_ENTITY && live != handle && store.ClassOf(live).IsValid() &&
			   !store.Has<ShardGhost>(live);
	}

	bool HasSoundBodies(ecs::Store &store) {
		bool sound = true;
		store.Each<const Transform>([&](Entity, const Transform &placed) {
			sound = sound && IsSoundFrame(placed.Frame);
		});
		store.Each<const Motion>([&](Entity, const Motion &motion) {
			sound = sound && IsSoundMotion(motion);
		});
		return sound;
	}

	bool HasSoundBodies(const ecs::Store &store, std::span<const Entity> rows) {
		return std::ranges::all_of(rows, [&](Entity row) {
			const auto *placed = store.Get<Transform>(row);
			const auto *motion = store.Get<Motion>(row);
			return (placed == nullptr || IsSoundFrame(placed->Frame)) &&
				   (motion == nullptr || IsSoundMotion(*motion));
		});
	}

	bool CheckShardOffer(const world::ShardOffer &offer) {
		if (offer.Handles.empty() || offer.Handles.size() > world::shard_transfer_limits::HANDLES)
			return false;
		// Read into a world of its own, so what is wrong with it shows here.
		ecs::Store scratch("shard-offer");
		(void)scratch.SplitHandles(1);
		const std::vector<Entity> handles = EntitiesOf(offer.Handles);
		if (std::any_of(handles.begin(), handles.end(), [](Entity handle) {
				return handle == NULL_ENTITY || ecs::Store::IsPredicted(handle);
			}))
			return false;
		scratch.CreateAt(handles);
		core::ByteReader reader(offer.Payload);
		std::vector<Entity> roots;
		if (!scratch.Unshelve(reader, roots)) return false;
		const auto names = ReadBitNames(reader);
		if (!names || !names->Known || !reader.AtEnd()) return false;
		if (!std::all_of(handles.begin(), handles.end(), [&](Entity handle) {
				return scratch.ClassOf(handle).IsValid();
			}))
			return false;
		return HasSoundBodies(scratch);
	}

	world::ShardTransferCallbacks ShardTransfers() {
		world::ShardTransferCallbacks callbacks;
		callbacks.Offer = SealLeavingSets;
		callbacks.Release = ReleaseSealedSets;
		callbacks.Take = TakeShardTransfer;
		callbacks.Applied = [](const ecs::Store &store) {
			const auto *shard = store.Resource<WorldShard>();
			return shard == nullptr ? 0 : shard->Applied;
		};
		callbacks.Check = CheckShardOffer;
		callbacks.SealCell = SealShardCell;
		callbacks.ReleaseCell = ReleaseShardCell;
		callbacks.CheckCell = CheckShardCell;
		callbacks.ListCell = ListShardCell;
		callbacks.Load = MeasureShardCells;
		return callbacks;
	}
}
