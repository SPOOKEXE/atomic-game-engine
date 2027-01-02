#include "ShardSets.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/ShardPiles.hpp>

#include <utility>

namespace engine::scene {
	void OfferPile(ecs::Store &store, std::vector<ecs::Entity> roots, uint32_t to, uint64_t holds) {
		if (!store.HasResource<OfferedPiles>()) store.SetResource(OfferedPiles{});
		store.ResourceMutable<OfferedPiles>()->Piles.push_back({to, std::move(roots), holds});
	}

	void RegisterShardPileComponents() {
		ecs::Components::Register<ShardGuest>("scene.ShardGuest");
		ecs::Components::Register<OfferedPiles>(
			"scene.OfferedPiles",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<OfferedPiles *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
	}
}
