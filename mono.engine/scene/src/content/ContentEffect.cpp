#include "../PartInternal.hpp"

#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/ContentEffect.hpp>

namespace engine::scene {

	SurfaceEffect ContentEffectOf(const ecs::Store &store, ecs::Entity entity) {
		const ContentEffect *effect = store.Get<ContentEffect>(entity);
		return effect == nullptr ? SurfaceEffect::None : effect->Effect;
	}

	core::Name ContentShaderOf(const ecs::Store &store, ecs::Entity entity) {
		const ContentEffect *effect = store.Get<ContentEffect>(entity);
		return effect == nullptr ? core::Name{} : effect->Shader;
	}

	ecs::PropertyDescriptor ContentEffectProperty() {
		ecs::PropertyDescriptor property;
		property.Name = core::Name("Effect");
		property.Type = ecs::PropertyType::Enum;
		property.EnumName = part_detail::SurfaceEffectEnum();
		property.Size = sizeof(core::Name);
		// Structural: the first write adds the row.
		property.Kind = ecs::PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ContentEffect>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			*static_cast<core::Name *>(out) = ecs::EnumTable::MemberAt(
				part_detail::SurfaceEffectEnum(), static_cast<size_t>(ContentEffectOf(store, instance))
			);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					part_detail::SurfaceEffectEnum(), *static_cast<const core::Name *>(value), ordinal
				))
				return false;
			ContentEffect effect;
			if (const ContentEffect *existing = store.Get<ContentEffect>(instance)) effect = *existing;
			effect.Effect = static_cast<SurfaceEffect>(ordinal);
			ecs::WriteComponent(store, instance, effect);
			return true;
		};
		return property;
	}

	ecs::PropertyDescriptor ContentShaderProperty(std::string_view name) {
		ecs::PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = ecs::PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = ecs::PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ContentEffect>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			*static_cast<core::Name *>(out) = ContentShaderOf(store, instance);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			ContentEffect effect;
			if (const ContentEffect *existing = store.Get<ContentEffect>(instance)) effect = *existing;
			effect.Shader = *static_cast<const core::Name *>(value);
			ecs::WriteComponent(store, instance, effect);
			return true;
		};
		return property;
	}
}
