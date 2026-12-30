#pragma once

// The local lights of one world, resolved and kept from picture to picture.
//
// An imported place can have 6,000 lamps that stand still. So the store is asked what was
// written, and only the lamps that read it are resolved again.

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/render/SceneLight.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace engine::render {

	// What only a light that is drawn has to be asked. The order does not depend on it, and a
	// hall has far more lamps than are drawn.
	struct LightOrigin {
		// Whose factory id the light carries, or null.
		ecs::Entity Named;
		// The part that may house it, or null.
		ecs::Entity House;
	};

	// A world resource, never saved: a load resolves the lamps again.
	struct WorldLamps {
		static constexpr uint32_t UNLIT = 0xFFFF'FFFFu;

		// One `scene::Light`, in the order of the store's rows.
		struct Lamp {
			ecs::Entity Entity;
			SceneLight Light;
			LightOrigin From;
			ecs::Entity Parent;
			// Its parent, or what carries the attachment it is under.
			ecs::Entity Part;
			// Its place in `Lights`, or `UNLIT`.
			uint32_t At = UNLIT;
			bool Lit = false;
			// Something moves or lights it without a write to a row: a part between two ticks,
			// a pose, an effect. Looked at for every picture, and in `Loose`.
			bool Follows = false;
			bool Touched = false;
		};

		std::vector<Lamp> Lamps;
		// The lit ones, in their order. A picture puts flashes and light fields behind them.
		std::vector<SceneLight> Lights;
		std::vector<LightOrigin> Origins;
		size_t Lit = 0;

		// Which lamps read an entity: the lamp itself, its parent and the part it hangs from.
		// Sorted.
		std::vector<std::pair<uint64_t, uint32_t>> Reads;
		std::vector<uint32_t> Loose;

		// Unique in the process, and another one whenever one of the first `Lit` lights changed.
		uint64_t Revision = 0;

		// How many lamps the last look resolved.
		size_t Looked = 0;

		// The world as it was looked at.
		struct Look {
			uint64_t Identity = 0;
			uint64_t Layout = 0;
			uint64_t Lights = 0;
			uint64_t Attachments = 0;
			uint64_t Transforms = 0;
			uint64_t Previous = 0;
			ecs::Entity PosedRoot;
			bool AdoptOnly = false;
			bool Valid = false;

			bool operator==(const Look &) const = default;
		};
		Look Seen;
	};
}
