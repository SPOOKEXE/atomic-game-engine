#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <string_view>
#include <vector>

namespace engine::game {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;

		// FNV-1a, over handles in index order and the class each names.
		struct Digest {
			uint64_t Value = 14'695'981'039'346'656'037ull;

			void Add(uint8_t byte) {
				Value = (Value ^ byte) * 1'099'511'628'211ull;
			}
			void Add(uint64_t word) {
				for (int at = 0; at < 8; at++)
					Add(static_cast<uint8_t>(word >> (at * 8)));
			}
			void Add(std::string_view text) {
				for (const char letter : text)
					Add(static_cast<uint8_t>(letter));
				Add(uint8_t{0});
			}
		};

		uint64_t DigestOf(ecs::Store &store) {
			Digest digest;
			store.EachEntity([&](Entity entity) {
				if (ecs::Store::IsPredicted(entity)) return;
				digest.Add(entity.Id);
				const ecs::ClassId kind = store.ClassOf(entity);
				digest.Add(kind.IsValid() ? ecs::Classes::Describe(kind).Name.Text() : std::string_view{});
			});
			return digest.Value;
		}

		// The joint or weld that would hold two shards together, or null.
		Entity
		CrossingJoint(ecs::Store &store, const world::CellTable &table, const world::CellSpace &space) {
			Entity found;
			// What is in no cell is the home shard's.
			const auto shardOf = [&](Entity part) {
				const auto *member = store.Get<scene::CellMember>(scene::CellRootOf(store, part));
				return member == nullptr ? 0u : table.OwnerOf(member->Home, space).Shard;
			};
			const auto look = [&](Entity joint, Entity a, Entity b) {
				if (found != NULL_ENTITY || !store.Alive(a) || !store.Alive(b)) return;
				// Two parts that never move need nothing from each other.
				if (!store.Has<scene::Motion>(a) && !store.Has<scene::Motion>(b)) return;
				if (shardOf(a) != shardOf(b)) found = joint;
			};
			store.Each<const scene::Constraint>([&](Entity row, const scene::Constraint &joint) {
				Entity a, b;
				if (scene::JointBodies(store, joint, a, b)) look(row, a, b);
			});
			store.Each<const scene::WeldConstraint>([&](Entity row, const scene::WeldConstraint &weld) {
				look(row, weld.Part0, weld.Part1);
			});
			store.Each<const scene::JointInstance>([&](Entity row, const scene::JointInstance &weld) {
				look(row, weld.Part0, weld.Part1);
			});
			return found;
		}
	}

	std::optional<uint64_t>
	OpenWorldShard(ecs::Store &store, const world::CellTable &table, uint32_t shard, std::string &error) {
		error.clear();
		if (shard >= table.ShardCount()) {
			error = "the cell table has no such shard";
			return std::nullopt;
		}
		if (const auto *open = store.Resource<scene::WorldShard>()) {
			if (open->Shard != shard || open->Table.World() != table.World() ||
				open->Table.ShardCount() != table.ShardCount()) {
				error = "the world is a shard of another split already";
				return std::nullopt;
			}
			const uint64_t authored = open->Authored;
			store.SetResource(scene::WorldShard{table, shard, authored});
			return authored;
		}

		if (!scene::StreamingSettingsOf(store).Enabled) {
			error = "only a streamed world can be split, so turn on WorldStreamingService.Enabled";
			return std::nullopt;
		}
		const auto *origin = store.Resource<world::WorldOrigin>();
		if (scene::StreamingSettingsOf(store).OriginDistance > 0.0f ||
			(origin != nullptr && origin->RebaseDistance > 0.0f)) {
			error = "the origin of a split world may not move, so its OriginDistance has to be zero";
			return std::nullopt;
		}
		const world::CellSpace space = scene::StreamingSpaceOf(store);
		if (const Entity joint = CrossingJoint(store, table, space); joint != NULL_ENTITY) {
			error = "'" + std::string(store.InstanceNameOf(joint).Text()) +
					"' joins parts in cells of two shards, so move a part or the cut";
			return std::nullopt;
		}

		const uint64_t authored = DigestOf(store);
		// Every block past the first is one shard's. The first holds what all loaded.
		if (!store.SplitHandles(shard + 1)) {
			error = "the world has more instances than a split world may load";
			return std::nullopt;
		}

		std::vector<Entity> leaving;
		store.Each<const scene::CellMember>([&](Entity root, const scene::CellMember &member) {
			if (table.OwnerOf(member.Home, space).Shard != shard) leaving.push_back(root);
		});
		for (const Entity root : leaving)
			store.DestroyInstance(root);

		if (shard != 0) {
			// The same class the home shard starts, so a module or a client script
			// keeps its place here for what is in the cells.
			std::vector<Entity> elsewhere;
			store.Each<const script::LuaSourceContainer>([&](Entity row, const script::LuaSourceContainer &) {
				if (store.ClassOf(row) == script::ScriptClass() &&
					scene::CellRootOf(store, row) == NULL_ENTITY)
					elsewhere.push_back(row);
			});
			for (const Entity row : elsewhere)
				store.Set(row, script::Disabled{});
		}
		store.SetResource(scene::WorldShard{table, shard, authored});
		// Stands the copies still before anything can move them.
		scene::StepCellSimulation(store, {});
		return authored;
	}
}
