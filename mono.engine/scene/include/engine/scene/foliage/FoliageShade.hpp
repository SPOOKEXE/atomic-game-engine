#pragma once

// What counts as a `CrownShade`, for every component that holds one.
//
// @tier L7 · shared

#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>

namespace engine::scene {

	// A shade held to 0 to 1. What is no finite number shades nothing.
	//
	// @since v0.28
	inline float FoliageShadeOf(float given) {
		return std::isfinite(given) ? std::clamp(given, 0.0f, 1.0f) : 0.0f;
	}

	// A property over a shade. `ClampedProperty` takes an infinity for its upper
	// bound, and a text document can spell one.
	//
	// @tparam Component The component that holds it.
	// @tparam Member    Its shade.
	// @since v0.28
	template <class Component, float Component::*Member>
	ecs::PropertyDescriptor FoliageShadeProperty(std::string_view name) {
		ecs::PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = ecs::PropertyType::Float;
		property.Size = sizeof(float);
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *held = store.Get<Component>(instance);
			if (held == nullptr) return false;
			*static_cast<float *>(out) = held->*Member;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Component *held = store.GetMutableImmediate<Component>(instance);
			if (held == nullptr) return false;
			held->*Member = FoliageShadeOf(*static_cast<const float *>(value));
			return true;
		};
		return property;
	}
}
