#pragma once

// What a client that only looks in is sent of a world that does not stream: the
// ground around the wormholes that lead to it from other worlds.
//
//     region.Survey(store);
//     region.Narrow(candidates, accepted);
//
// A streamed world bounds its viewers by cells instead (`CellInterest`).

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace server {
	class ViewerRegion {
	  public:
		// How far from a mouth a viewer is sent what stands there, in metres, and
		// how far away it is still kept, so nothing flickers at the edge.
		static constexpr float RANGE = 128.0f;
		static constexpr float KEPT_RANGE = 160.0f;

		// Finds everything that is too far from every mouth to another world. A
		// character is near as a whole; any other model goes part by part, and a
		// folder goes with the last thing in it.
		//
		// In a world with no such mouth nothing is near, and nothing is cut.
		void Survey(const engine::ecs::Store &store);

		// Whether anything was too far.
		bool Cut() const {
			return !Far.empty();
		}

		// Takes back what `accepted` allows of the far entities. Only reads, so
		// every publishing lane may ask at once.
		//
		// @param candidates Entities in rising order.
		void Narrow(std::span<const engine::ecs::Entity> candidates, std::span<uint8_t> accepted) const;

	  private:
		enum class Place : uint8_t { Nowhere, Near, Far };
		Place Visit(const engine::ecs::Store &store, engine::ecs::Entity instance);
		bool IsNear(const engine::ecs::Store &store, engine::ecs::Entity part) const;

		std::vector<engine::core::Vector3> Mouths;
		// Sorted ids, as the last survey left them and as this one finds them.
		std::vector<uint64_t> Far;
		std::vector<uint64_t> Found;
		bool Surveyed = false;
	};
}
