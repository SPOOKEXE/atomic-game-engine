#pragma once

// The Materials the editor makes for parts, and where it keeps them.
//
// @tier L12 · client

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <string_view>

namespace studio {

	// Whether a property is one of the texture maps a `Material` holds, such as
	// `ColorMap` or `NormalMap`.
	bool IsMaterialMap(std::string_view property);

	// Whether an instance wears a Material: a part or a `ClothLattice`.
	bool WearsMaterial(const engine::ecs::Store &store, engine::ecs::Entity instance);

	// The `PartMaterials` folder in ReplicatedStorage, so a client receives each
	// shared Material.
	struct PartMaterialsFolder {
		engine::ecs::Entity Folder;
		// True when this call made it.
		bool Created = false;
	};
	// Finds the folder, or makes it.
	PartMaterialsFolder EnsurePartMaterialsFolder(engine::ecs::Store &store);
}
