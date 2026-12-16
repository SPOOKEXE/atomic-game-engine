#pragma once

// The Materials the editor makes for parts, and where it keeps them.
//
// @tier L12 · client

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <string>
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

	// Finds a Material under ReplicatedStorage whose document is `document`, or
	// rebuilds it into `PartMaterials`. A part moved from another world binds to
	// the result, so moving many parts leaves one Material.
	//
	// @param document A Material written by `game::WriteInstanceDocument`.
	// @return The Material, or a null entity when it could not be rebuilt.
	engine::ecs::Entity AdmitMaterial(engine::ecs::Store &store, const std::string &document);
}
