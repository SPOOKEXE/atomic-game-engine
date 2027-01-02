#pragma once

// Declaring a property, as opposed to reading one.
//
// `Classes.hpp` describes what a property *is* and is what a consumer includes.
// This header holds the one piece that cannot live there: the template that
// generates a plain field's conversion, which calls `Store` and therefore needs
// `Store.hpp` - a header that sits above `Classes.hpp` and does not include it.
//
// The split is the whole reason this file exists, so it is worth stating rather
// than leaving to be inferred: **include this to declare, include `Classes.hpp`
// to read.** A module that only reads properties - the bindings, the manifest
// generator, an editor - does not pull `Store.hpp` in behind them.
//
// @tier L3 · shared

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>
#include <utility>

namespace engine::ecs {

	// Whether two values are the same to the last bit. Not `==` where bytes can answer: it calls the
	// two zeros equal, and a kept minus zero is another simulation.
	template <class Value> bool SameValue(const Value &held, const Value &wanted) {
		if constexpr (std::is_trivially_copyable_v<Value>)
			return std::memcmp(&held, &wanted, sizeof(Value)) == 0;
		else
			return held == wanted;
	}

	// The two types of a pointer-to-member: what holds it, and what it is.
	template <auto Member> struct FieldOf;
	// `Component` holds the member and `Value` is its type.
	template <class C, class V, V C::*Member> struct FieldOf<Member> {
		using Component = C;
		using Value = V;
	};

	// Writes one member of a component, which is how a property's setter does it. A value that is there
	// already is no write: marking it would wake every reader of the whole component. A new one is
	// marked without letting a pointer escape, after which replication compares every row for good.
	//
	// Usage: `return ecs::WriteField<&Collider::Shape>(store, instance, shape);`
	//
	// @return False when the instance does not carry the component.
	template <auto Member>
	bool WriteField(Store &store, Entity instance, const typename FieldOf<Member>::Value &value) {
		using Component = typename FieldOf<Member>::Component;
		const Component *held = store.Get<Component>(instance);
		if (held == nullptr) return false;
		if (!SameValue(held->*Member, value)) store.GetMutableImmediate<Component>(instance)->*Member = value;
		return true;
	}

	// The same for a setter that writes more than one member, or works its value out from what is held:
	// `edit(copy)` changes a copy of the component, which replaces the held one when it differs.
	//
	// @return What `edit` returned, or false when the instance does not carry the component. Nothing is
	//         written after a false.
	template <class Component, class Edit> bool EditComponent(Store &store, Entity instance, Edit &&edit) {
		const Component *held = store.Get<Component>(instance);
		if (held == nullptr) return false;
		Component next(*held);
		// The bytes between the members too, or the comparison could tell two equal rows apart.
		if constexpr (std::is_trivially_copyable_v<Component>)
			std::memcpy(static_cast<void *>(&next), held, sizeof(Component));
		if (!edit(next)) return false;
		held = store.Get<Component>(instance);
		if (held != nullptr && !SameValue(*held, next))
			*store.GetMutableImmediate<Component>(instance) = std::move(next);
		return true;
	}

	// The same for a property whose first write adds the component: sets `next` unless it is there already.
	template <class Component> void WriteComponent(Store &store, Entity instance, const Component &next) {
		const Component *held = store.Get<Component>(instance);
		if (held == nullptr || !SameValue(*held, next)) store.Set(instance, next);
	}

	template <auto Member> void Classes::Property(ClassId owner, std::string_view name) {
		using Component = typename MemberOf<decltype(Member)>::Class;
		using Value = typename MemberOf<decltype(Member)>::Type;

		PropertyDescriptor descriptor;
		descriptor.Name = core::Name(name);
		descriptor.Type = TypeOf<Value>();
		descriptor.Size = static_cast<uint32_t>(sizeof(Value));
		descriptor.Kind = PropertyKind::Field;
		descriptor.Reads = &ComponentSet::Intern({Components::Of<Component>()});
		descriptor.Writes = descriptor.Reads;

		descriptor.Get = [](const Store &store, Entity instance, void *out) -> bool {
			const Component *component = store.Get<Component>(instance);
			if (component == nullptr) {
				return false;
			}
			*static_cast<Value *>(out) = component->*Member;
			return true;
		};
		if constexpr (std::is_same_v<Value, Entity>) {
			descriptor.GetStoredReference = descriptor.Get;
			descriptor.PrepareStoredReference = [](Store &store, Entity instance, Entity) -> Entity * {
				Component *component = store.GetMutable<Component>(instance);
				return component == nullptr ? nullptr : &(component->*Member);
			};
		}

		descriptor.Set = [](Store &store, Entity instance, const void *value) -> bool {
			return WriteField<Member>(store, instance, *static_cast<const Value *>(value));
		};

		Declare(owner, descriptor);
	}

	template <auto Member, Bound Low, Bound High>
	void Classes::ClampedProperty(ClassId owner, std::string_view name) {
		using Component = typename MemberOf<decltype(Member)>::Class;
		using Value = typename MemberOf<decltype(Member)>::Type;

		// **`Bound` carries a float, so the member has to be one.** This replaces
		// the older check that the bounds were spelled in the member's own type,
		// and it buys the same thing: a clamp against a range that is not the one
		// written at the call is the failure worth refusing, and a member of some
		// other type reaching this would get one through a conversion nobody
		// wrote. A clamped integer property would need its own bound type, and
		// there has never been one.
		static_assert(
			std::is_same_v<Value, float>,
			"ClampedProperty's bounds are floats - a member of another type needs a bound type of "
			"its own rather than a conversion nobody wrote"
		);
		static_assert(
			Low.Value() <= High.Value(), "the bounds are the wrong way round, so every write would be refused"
		);

		PropertyDescriptor descriptor;
		descriptor.Name = core::Name(name);
		descriptor.Type = TypeOf<Value>();
		descriptor.Size = static_cast<uint32_t>(sizeof(Value));
		descriptor.Kind = PropertyKind::Field;
		descriptor.Reads = &ComponentSet::Intern({Components::Of<Component>()});
		descriptor.Writes = descriptor.Reads;

		descriptor.Get = [](const Store &store, Entity instance, void *out) -> bool {
			const Component *component = store.Get<Component>(instance);
			if (component == nullptr) {
				return false;
			}
			*static_cast<Value *>(out) = component->*Member;
			return true;
		};

		descriptor.Set = [](Store &store, Entity instance, const void *value) -> bool {
			// NaN is refused rather than stored: std::clamp passes it through, and a
			// NaN past the bound check is a value every reader has to defend against.
			const Value incoming = *static_cast<const Value *>(value);
			if (std::isnan(incoming)) {
				return false;
			}
			return WriteField<Member>(store, instance, std::clamp(incoming, Low.Value(), High.Value()));
		};

		Declare(owner, descriptor);
	}
}
