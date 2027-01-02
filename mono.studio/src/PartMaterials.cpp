#include "PartMaterials.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/Materials.hpp>

#include <algorithm>

namespace studio {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;

	bool IsMaterialMap(std::string_view property) {
		for (const std::string_view map :
			 {"ColorMap",
			  "NormalMap",
			  "RoughnessMap",
			  "MetalnessMap",
			  "OcclusionMap",
			  "HeightMap",
			  "EmissiveMap",
			  "PackedPbrMap",
			  "ScatterMap"})
			if (property == map) return true;
		return false;
	}

	bool WearsMaterial(const engine::ecs::Store &store, Entity instance) {
		const auto properties = store.PropertiesOf(instance);
		return std::any_of(properties.begin(), properties.end(), [](const auto &property) {
			return property.Spelling == "MaterialInstance";
		});
	}

	PartMaterialsFolder EnsurePartMaterialsFolder(engine::ecs::Store &store) {
		const Entity storage = store.FindFirstRoot("ReplicatedStorage");
		const Entity found = storage != NULL_ENTITY ? store.FindFirstChild(storage, "PartMaterials")
													: store.FindFirstRoot("PartMaterials");
		if (found != NULL_ENTITY) return {found, false};
		const Entity folder =
			store.CreateInstance(engine::ecs::Classes::Find(Name("Folder")), "PartMaterials");
		if (folder != NULL_ENTITY && storage != NULL_ENTITY) store.SetParent(folder, storage);
		return {folder, folder != NULL_ENTITY};
	}

	Entity AdmitMaterial(engine::ecs::Store &store, const std::string &document) {
		const PartMaterialsFolder folder = EnsurePartMaterialsFolder(store);
		const Entity storage = store.FindFirstRoot("ReplicatedStorage");
		Entity found = NULL_ENTITY;
		store.EachDescendant(storage != NULL_ENTITY ? storage : folder.Folder, [&](Entity entity) {
			if (found == NULL_ENTITY && store.IsA(entity, engine::scene::MaterialClass()) &&
				engine::game::WriteInstanceDocument(store, entity) == document)
				found = entity;
		});
		if (found != NULL_ENTITY) return found;
		std::string error;
		return engine::game::ReadInstanceDocument(store, document, folder.Folder, error);
	}
}
