#include "StyledMaterials.hpp"

#include "PartMaterials.hpp"
#include "RecordedWrite.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <iterator>
#include <studio/Commands.hpp>

namespace studio {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::PropertyType;
	using engine::ecs::Store;
	using engine::game::PropertyValue;
	using engine::scene::MaterialRef;

	bool WriteStyledMaterial(
		Store &store,
		engine::world::WorldId world,
		Entity material,
		const StyledMaterial &look,
		CommandLog &commands
	) {
		const auto *const row = store.Alive(material) ? store.Get<MaterialRef>(material) : nullptr;
		if (row == nullptr) return false;
		engine::scene::SurfaceAppearance values;
		// Numbers of another shader mean something else in this one.
		if (row->Shader.Text() == look.Shader) {
			std::ranges::copy(row->Parameters, std::begin(values.MaterialParameters));
			values.MaterialParameterMask = row->ParameterMask;
		}
		look.Put(values.MaterialParameters, values.MaterialParameterMask);
		PropertyValue numbers;
		numbers.Type = PropertyType::String;
		numbers.String = engine::scene::FormatMaterialParameters(values);
		const auto name = [](std::string_view text) {
			PropertyValue value;
			value.Type = PropertyType::Name;
			value.Name = Name(text);
			return value;
		};
		const auto write = [&](std::string_view property, const PropertyValue &value) {
			return WriteRecorded(store, world, material, property, value, look.Description, commands);
		};
		bool changed = write("Shader", name(look.Shader));
		changed = write("Parameters", numbers) || changed;
		return write(look.Slot == 0 ? "MaterialTexture0" : "MaterialTexture1", name(look.Text)) || changed;
	}

	Entity CreateStyledMaterial(
		Store &store,
		engine::world::WorldId world,
		const std::string &name,
		const StyledMaterial &look,
		std::span<const Entity> parts,
		CommandLog &commands
	) {
		const PartMaterialsFolder folder = EnsurePartMaterialsFolder(store);
		if (folder.Folder == NULL_ENTITY) return NULL_ENTITY;
		std::string label = name;
		for (size_t suffix = 2; store.FindFirstChild(folder.Folder, label) != NULL_ENTITY; ++suffix)
			label = name + " " + std::to_string(suffix);
		const Entity material =
			store.CreateInstance(look.Class.IsValid() ? look.Class : engine::scene::MaterialClass(), label);
		if (material == NULL_ENTITY) return NULL_ENTITY;
		MaterialRef row;
		row.Shader = Name(look.Shader);
		look.Put(row.Parameters, row.ParameterMask);
		(look.Slot == 0 ? row.MaterialTexture0 : row.MaterialTexture1) = Name(look.Text);
		(look.Slot == 0 ? row.MaterialTexture1 : row.MaterialTexture0) = look.Other;
		store.Set(material, row);
		(void)store.SetParent(material, folder.Folder);
		// A new folder's record already holds the Material.
		(void)commands.Track(world, material);
		commands.RecordCreate(store, world, folder.Created ? folder.Folder : material, look.Description);
		PropertyValue worn;
		worn.Type = PropertyType::Reference;
		worn.Reference = material;
		for (const Entity part : parts)
			(void)WriteRecorded(store, world, part, "MaterialInstance", worn, look.Description, commands);
		return material;
	}
}
