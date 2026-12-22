#pragma once

// Finds an entity's place in a list of distinct entities.
//
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::physics {

	// An open hash table of places in a list the caller keeps and passes to every
	// call. It is filled on workers, so which slot an entity lands in is not fixed,
	// but what `Find` answers is. Any number of threads may read it once built.
	struct OwnerIndex {
		static constexpr uint32_t NONE = std::numeric_limits<uint32_t>::max();

		std::vector<uint32_t> Slots;

		// Replaces the table with one for `owners`, which must not repeat an entity.
		void Build(std::span<const ecs::Entity> owners) {
			Slots.resize(owners.empty() ? 0 : std::bit_ceil(owners.size() * 2));
			std::fill(Slots.begin(), Slots.end(), NONE);
			parallel::Jobs::For(
				owners.size(),
				GRAIN,
				[&](size_t begin, size_t end) {
					const size_t mask = Slots.size() - 1;
					for (size_t at = begin; at < end; at++) {
						for (size_t slot = First(owners[at]) & mask;; slot = (slot + 1) & mask) {
							uint32_t empty = NONE;
							if (std::atomic_ref<uint32_t>(Slots[slot])
									.compare_exchange_strong(
										empty, static_cast<uint32_t>(at), std::memory_order_relaxed
									))
								break;
						}
					}
				},
				GRAIN * 2
			);
		}

		// Where `owner` is in the list this was built for, or `NONE`.
		uint32_t Find(std::span<const ecs::Entity> owners, ecs::Entity owner) const {
			if (Slots.empty()) return NONE;
			const size_t mask = Slots.size() - 1;
			for (size_t slot = First(owner) & mask;; slot = (slot + 1) & mask) {
				const uint32_t at = Slots[slot];
				if (at == NONE || owners[at] == owner) return at;
			}
		}

	  private:
		static constexpr size_t GRAIN = 2048;

		// Entities made one after another sit beside each other, so a walk over
		// neighbours stays in the cache.
		static size_t First(ecs::Entity owner) {
			return static_cast<size_t>(owner.Id + (owner.Id >> 32) * 0x9E3779B9u);
		}
	};
}
