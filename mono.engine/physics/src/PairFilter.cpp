#include "PairFilterInternal.hpp"
#include "RigidSolverState.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>

#include <algorithm>
#include <span>

namespace engine::physics {

	namespace {
		constexpr std::string_view PAIR_EXCLUSIONS_COMPONENT = "physics.PairExclusions";

		constexpr ecs::ComponentDoc PAIR_FILTER_COMPONENT_DOCS[] = {
			{PAIR_EXCLUSIONS_COMPONENT,
			 "Resource: pairs of parts that never collide with each other, such as a projectile and whoever "
			 "fired it. Sorted, bounded, in snapshots and not in world documents.",
			 true},
		};

		void WritePairExclusions(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *tables = static_cast<const PairExclusions *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt32(static_cast<uint32_t>(tables[index].Pairs.size()));
				for (const PairExclusion &pair : tables[index].Pairs) {
					writer.WriteUInt64(pair.A.Id);
					writer.WriteUInt64(pair.B.Id);
				}
			}
		}

		void ReadPairExclusions(core::ByteReader &reader, void *destination, size_t count) {
			auto *tables = static_cast<PairExclusions *>(destination);
			for (size_t index = 0; index < count; index++) {
				PairExclusions table;
				const uint32_t pairs = reader.ReadUInt32();
				if (pairs > MAXIMUM_PAIR_EXCLUSIONS) reader.Fail();
				for (uint32_t at = 0; at < pairs && !reader.Failed(); at++) {
					const ecs::Entity first{reader.ReadUInt64()};
					const PairExclusion pair{first, ecs::Entity{reader.ReadUInt64()}};
					if (pair.A.Id >= pair.B.Id || (at != 0 && !(table.Pairs.back() < pair))) reader.Fail();
					table.Pairs.push_back(pair);
				}
				if (reader.Failed()) return;
				tables[index] = std::move(table);
			}
		}

		// The world's exclusions, or `nullptr` when nothing registered any. A
		// typed lookup would register the type under the compiler's own name.
		const PairExclusions *ExclusionsOf(const ecs::Store &store) {
			if (!ecs::Components::Find(core::Name(PAIR_EXCLUSIONS_COMPONENT)).IsValid()) return nullptr;
			return store.Resource<PairExclusions>();
		}

		bool Gone(const ecs::Store &store, const PairExclusion &pair) {
			return !store.Alive(pair.A) || !store.Alive(pair.B);
		}
	}

	std::string_view Describe(PairExclusionStatus status) {
		switch (status) {
		case PairExclusionStatus::Ok:
			return "ok";
		case PairExclusionStatus::InvalidPart:
			return "two different parts in this world are needed";
		case PairExclusionStatus::Full:
			return "this world already keeps the most pairs apart that it can";
		}
		return "unknown";
	}

	PairExclusionStatus
	SetPairExcluded(ecs::Store &store, ecs::Entity first, ecs::Entity second, bool excluded) {
		const auto part = [&](ecs::Entity entity) {
			return store.Alive(entity) && store.Has<scene::Collider>(entity);
		};
		if (first == second || (excluded && (!part(first) || !part(second))))
			return PairExclusionStatus::InvalidPart;
		const PairExclusion pair = OrderedPair(first, second);
		const bool held = PairExcluded(store, first, second);
		if (held == excluded) return PairExclusionStatus::Ok;
		RegisterPairFilterComponents();
		if (!store.HasResource<PairExclusions>()) store.SetResource(PairExclusions{});
		std::vector<PairExclusion> &pairs = store.ResourceMutable<PairExclusions>()->Pairs;
		if (!excluded) {
			std::erase(pairs, pair);
			// They may overlap, asleep, with no contact to wake them.
			for (const ecs::Entity entity : {first, second})
				if (store.Alive(entity) && Sleeping(store, entity)) SetSleeping(store, entity, false);
			return PairExclusionStatus::Ok;
		}
		if (pairs.size() >= MAXIMUM_PAIR_EXCLUSIONS) {
			// Pairs whose part is gone leave when a step runs, which may not
			// have happened yet.
			std::erase_if(pairs, [&](const PairExclusion &row) { return Gone(store, row); });
			if (pairs.size() >= MAXIMUM_PAIR_EXCLUSIONS) return PairExclusionStatus::Full;
		}
		pairs.insert(std::lower_bound(pairs.begin(), pairs.end(), pair), pair);
		return PairExclusionStatus::Ok;
	}

	bool PairExcluded(const ecs::Store &store, ecs::Entity first, ecs::Entity second) {
		const PairExclusions *table = ExclusionsOf(store);
		return table != nullptr && Names(table->Pairs, first, second);
	}

	std::string_view Describe(PairVerdict verdict) {
		switch (verdict) {
		case PairVerdict::Admitted:
			return "the pair collides";
		case PairVerdict::NotACollider:
			return "one of them is gone or has no collider";
		case PairVerdict::SameAssembly:
			return "both are in one welded assembly";
		case PairVerdict::Excluded:
			return "the pair is excluded directly";
		case PairVerdict::GroupsApart:
			return "their collision groups do not collide";
		case PairVerdict::MasksApart:
			return "a collider's own mask leaves the other out";
		}
		return "unknown";
	}

	PairVerdict DiagnosePair(const ecs::Store &store, ecs::Entity first, ecs::Entity second) {
		const auto colliderOf = [&](ecs::Entity entity) {
			return store.Alive(entity) ? store.Get<scene::Collider>(entity) : nullptr;
		};
		const scene::Collider *a = colliderOf(first);
		const scene::Collider *b = colliderOf(second);
		if (a == nullptr || b == nullptr || first == second) return PairVerdict::NotACollider;
		const PhysicsWorld *world = WorldOfBody(store, first);
		if (world != nullptr && world->RigidlyConnected(first, second)) return PairVerdict::SameAssembly;
		if (PairExcluded(store, first, second)) return PairVerdict::Excluded;
		const core::Name groupA = scene::CollisionGroupOf(store, *a);
		const core::Name groupB = scene::CollisionGroupOf(store, *b);
		if (groupA.IsValid() && groupB.IsValid() &&
			!scene::CollisionGroupsOf(store).Collidable(groupA, groupB))
			return PairVerdict::GroupsApart;
		if (!a->Mask.Overlaps(b->Layer) || !b->Mask.Overlaps(a->Layer)) return PairVerdict::MasksApart;
		return PairVerdict::Admitted;
	}

	void RefreshPairExclusions(ecs::Store &store, const PhysicsScope &scope) {
		const PairExclusions *table = ExclusionsOf(store);
		if (table != nullptr && std::any_of(table->Pairs.begin(), table->Pairs.end(), [&](const auto &pair) {
				return Gone(store, pair);
			})) {
			std::erase_if(store.ResourceMutable<PairExclusions>()->Pairs, [&](const PairExclusion &pair) {
				return Gone(store, pair);
			});
			table = ExclusionsOf(store);
		}
		const std::span<const PairExclusion> wanted =
			table == nullptr ? std::span<const PairExclusion>{} : std::span{table->Pairs};
		std::vector<PairExclusion> &held = PipelineInternals::Exclusions(*scope.World);
		if (std::equal(wanted.begin(), wanted.end(), held.begin(), held.end())) return;
		ENGINE_DELTA("physics.pairs.exclusions");
		// Both are sorted. A pair named only now may be resting together.
		std::vector<ecs::Entity> &released = PipelineInternals::Solver(*scope.World).Rest.Released;
		for (const PairExclusion &pair : wanted)
			if (!std::binary_search(held.begin(), held.end(), pair)) released.push_back(pair.A);
		held.assign(wanted.begin(), wanted.end());
		PipelineInternals::RecheckTouching(*scope.World) = true;
	}

	void RegisterPairFilterComponents() {
		ecs::Components::Document(PAIR_FILTER_COMPONENT_DOCS);
		ecs::Components::Register<PairExclusions>(
			PAIR_EXCLUSIONS_COMPONENT, WritePairExclusions, ReadPairExclusions
		);
	}
}
