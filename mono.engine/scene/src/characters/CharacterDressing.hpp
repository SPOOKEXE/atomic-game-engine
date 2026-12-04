#pragma once

// How `MakeCharacter` dresses a freshly built rig. Private to `scene`: a second
// call would add a second accessory, so the only caller is the factory.

#include <engine/ecs/Entity.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct OutfitPreset;

	// Colours the six limbs of `model`, builds and equips the preset's
	// accessory, and writes the model's `CharacterOutfit`.
	void DressCharacter(ecs::Store &store, ecs::Entity model, const OutfitPreset &preset);
}
