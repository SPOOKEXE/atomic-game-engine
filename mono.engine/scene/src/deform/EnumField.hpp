#pragma once

// An enum-valued component field declared as a property, read and written as
// its member name. Shared by the deform classes.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>

#include <string_view>
#include <type_traits>

namespace engine::scene::deform_detail {
	// An enum-valued field, read and written as its member name.
	template <class Component, auto Member, const core::Name &(*EnumName)()>
	ecs::PropertyDescriptor EnumField(std::string_view name) {
		ecs::PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = ecs::PropertyType::Enum;
		property.EnumName = EnumName();
		property.Size = sizeof(core::Name);
		property.Kind = ecs::PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *component = store.Get<Component>(instance);
			if (component == nullptr) return false;
			*static_cast<core::Name *>(out) =
				ecs::EnumTable::MemberAt(EnumName(), size_t(component->*Member));
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			return ecs::EditComponent<Component>(store, instance, [&](Component &component) {
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(EnumName(), *static_cast<const core::Name *>(value), ordinal))
					return false;
				using Field = std::remove_cvref_t<decltype(component.*Member)>;
				component.*Member = static_cast<Field>(ordinal);
				return true;
			});
		};
		return property;
	}
}
