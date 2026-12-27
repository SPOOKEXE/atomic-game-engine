#include "GrownPlants.hpp"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace engine::vegetation {

	namespace {
		struct Place {
			// Held while it grows.
			std::mutex Growing;
			std::weak_ptr<const FoliageMeshes> Plant;
		};

		std::shared_ptr<Place> PlaceFor(uint64_t key) {
			static std::mutex guard;
			static std::unordered_map<uint64_t, std::shared_ptr<Place>> places;
			// Once there are this many, those of plants that are gone are dropped.
			static size_t sweep = 256;
			const std::lock_guard lock(guard);
			if (places.size() >= sweep) {
				std::erase_if(places, [](const auto &entry) {
					return entry.second.use_count() == 1 && entry.second->Plant.expired();
				});
				sweep = std::max<size_t>(256, places.size() * 2);
			}
			std::shared_ptr<Place> &place = places[key];
			if (place == nullptr) place = std::make_shared<Place>();
			return place;
		}
	}

	std::shared_ptr<const FoliageMeshes>
	GrowOnce(uint64_t key, const std::function<FoliageMeshes()> &grow) {
		const std::shared_ptr<Place> place = PlaceFor(key);
		const std::lock_guard lock(place->Growing);
		std::shared_ptr<const FoliageMeshes> plant = place->Plant.lock();
		if (plant == nullptr) {
			plant = std::make_shared<const FoliageMeshes>(grow());
			place->Plant = plant;
		}
		return plant;
	}
}
