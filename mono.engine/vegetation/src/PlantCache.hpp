#pragma once

// The grown ground cover of one layer, shared by every job that merges it.

#include <engine/vegetation/Placement.hpp>

#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace engine::vegetation {

	// Grows each individual once, on whichever thread asks first. Trees are not
	// kept here: each is meshed once and its geometry belongs to the world.
	//
	// The recipes never change; a layer whose recipes do makes another cache.
	class PlantCache {
	  public:
		PlantCache(std::vector<SpeciesRecipe> species, uint64_t seed, float season);

		std::span<const SpeciesRecipe> Species() const {
			return Recipes;
		}

		// The individual, grown now when nothing has yet. Another thread asking for
		// the same one waits for it.
		//
		// @threadsafe
		const Plant &Get(uint16_t species, uint8_t variant) const;

		// Host bytes of everything grown so far.
		//
		// @threadsafe
		size_t Bytes() const {
			return Grown.load(std::memory_order_relaxed);
		}

	  private:
		struct Entry {
			std::once_flag Once;
			Plant Individual;
		};
		std::vector<SpeciesRecipe> Recipes;
		uint64_t Seed;
		float Season;
		// `species * PLANT_VARIANTS + variant`.
		std::unique_ptr<Entry[]> Entries;
		mutable std::atomic<size_t> Grown{0};
	};
}
