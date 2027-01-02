// Two worlds talk over the bus. Nothing crosses as a pointer.
// Pattern: mono.engine/world/tests/Universe.cpp (Universe::Create, Enter) and
// mono.engine/world/include/engine/world/Postbox.hpp.

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>

#include <cstddef>
#include <span>

namespace example {

	// Returns how many messages the second world received.
	size_t SendOneMessage() {
		engine::world::Universe universe;
		const engine::world::WorldId town = universe.Create({.Name = engine::core::Name("town")});
		const engine::world::WorldId mine = universe.Create({.Name = engine::core::Name("mine")});

		universe.Enter(mine, [](engine::ecs::Store &store) {
			engine::world::Postbox(store).Subscribe("bell");
		});
		universe.Tick(1.0f / 60.0f);

		universe.Enter(town, [](engine::ecs::Store &store) {
			const std::byte rung{1};
			engine::world::Postbox(store).Publish("bell", std::span(&rung, 1));
		});
		// Posts are routed at the barrier of a driver tick.
		universe.Tick(1.0f / 60.0f);

		size_t heard = 0;
		universe.Enter(mine, [&heard](engine::ecs::Store &store) {
			for (const engine::world::Delivery &delivery : engine::world::Postbox(store).Deliveries()) {
				if (delivery.Key == engine::core::Name("bell")) heard++;
			}
		});
		return heard;
	}
}
