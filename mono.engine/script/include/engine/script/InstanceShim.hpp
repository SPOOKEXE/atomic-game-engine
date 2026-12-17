#pragma once

// The Roblox-shaped instance boundary shared by every script VM.
//
// A script instance is still exactly one ECS entity. This shim owns no rows,
// caches or mirrored property values: it only applies the scripting policy
// before forwarding an operation to the world's `ecs::Store`. Keeping that
// policy here means Luau and JavaScript cannot disagree about which properties
// exist, how creation fails, or whether a failed parent leaves an unreachable
// orphan behind.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace engine::script {

	enum class ScriptCapabilities : uint16_t;

	// Why an `Instance.new` operation did not produce an instance.
	//
	// The VM adapter turns this neutral result into its language's error shape.
	// No exception or VM value crosses this boundary.
	enum class InstanceCreateFailure {
		None,
		UnknownClass,
		NotCreatable,
		StoreRefused,
		ParentRefused,
	};

	// The result of creating and optionally parenting one script instance.
	struct InstanceCreateResult {
		// The created entity, or null on failure.
		ecs::Entity Instance = ecs::NULL_ENTITY;

		// Why creation failed, or `None` on success.
		InstanceCreateFailure Failure = InstanceCreateFailure::None;

		// Reports whether a live entity was created without a failure.
		explicit operator bool() const {
			return Instance != ecs::NULL_ENTITY && Failure == InstanceCreateFailure::None;
		}
	};

	// Every property of an instance that a script may discover.
	//
	// This allocates once while JavaScript builds a class prototype. The hot
	// read and write paths use `ScriptableProperty` below and allocate nothing.
	std::vector<const ecs::PropertyDescriptor *>
	ScriptableProperties(const ecs::Store &store, ecs::Entity instance);

	// One instance's property of a name, or null when a script may not see it.
	//
	// A non-scriptable property is not found. Otherwise its name alone would
	// disclose private authoring state such as a script's source path.
	const ecs::PropertyDescriptor *
	ScriptableProperty(const ecs::Store &store, ecs::Entity instance, std::string_view name);

	// What a script must be granted to read or write a property, `None` for most.
	// `SoundService.Volume` needs `Audio`, as the service's methods do.
	ScriptCapabilities PropertyCapabilities(const ecs::PropertyDescriptor &property);

	// Whether an instance is a service at the top of the tree, whose `Parent` a
	// script reads as `game`.
	bool IsGameService(const ecs::Store &store, ecs::Entity instance);

	// Reads a descriptor obtained from this shim. A service's `Parent` is
	// `DATA_MODEL`.
	bool ReadInstanceProperty(
		const ecs::Store &store,
		ecs::Entity instance,
		const ecs::PropertyDescriptor &property,
		void *value,
		size_t bytes,
		bool clientExecution = false
	);

	// Writes a writable descriptor obtained from this shim.
	//
	// A destroyed instance given as a `Parent` is written as no parent: late
	// work on a destroyed container is ordinary, and what it builds is loose. So
	// is `game`, which holds services alone. No other reference may be `game`.
	bool WriteInstanceProperty(
		ecs::Store &store,
		ecs::Entity instance,
		const ecs::PropertyDescriptor &property,
		const void *value,
		size_t bytes,
		bool clientExecution = false
	);

	// Resolves an existing GUI source handle to this client's own projection.
	// Server reads cannot resolve local GUI copies. Nothing is created here.
	ecs::Entity
	InstanceForScriptRead(const ecs::Store &store, ecs::Entity instance, bool clientExecution = false);

	// Enumeration hides the opposite side's GUI rows rather than returning duplicates.
	bool InstanceVisibleToScript(const ecs::Store &store, ecs::Entity instance, bool clientExecution = false);

	// Whether either side's scripts may still read an instance whose arrival is
	// about to be delivered. One destroyed since, or a GUI row with no copy yet,
	// is not announced: a handler could not read even its name.
	bool ArrivalReachesScripts(const ecs::Store &store, ecs::Entity instance);

	// Visits visible direct children, preserving the store's sibling order.
	void EachInstanceChild(
		const ecs::Store &store,
		ecs::Entity instance,
		const std::function<void(ecs::Entity)> &body,
		bool clientExecution = false
	);

	// Visits visible descendants in the store's depth-first order.
	void EachInstanceDescendant(
		const ecs::Store &store,
		ecs::Entity instance,
		const std::function<void(ecs::Entity)> &body,
		bool clientExecution = false
	);

	// Direct matches precede depth-first recursive matches in the same script view.
	ecs::Entity FindInstanceChild(
		const ecs::Store &store,
		ecs::Entity instance,
		std::string_view name,
		bool recursive = false,
		bool clientExecution = false
	);

	// Reports whether the handle still names a row in this world.
	bool InstanceAlive(const ecs::Store &store, ecs::Entity instance);

	// The class the instance projects, or an invalid id for a classless ECS row.
	ecs::ClassId InstanceClassOf(const ecs::Store &store, ecs::Entity instance);

	// Reports whether the instance projects a class or one derived from it.
	bool InstanceIsA(const ecs::Store &store, ecs::Entity instance, ecs::ClassId wanted);

	// The instance's authored name.
	core::Name InstanceNameOf(const ecs::Store &store, ecs::Entity instance);

	// The direct parent, or the null handle for a root.
	ecs::Entity InstanceParentOf(const ecs::Store &store, ecs::Entity instance);

	// Creates one instance and optionally parents it as one operation.
	//
	// A refused parent destroys the newly created orphan before returning. VM
	// adapters cannot retain its handle after raising an error, so leaving it in
	// the world would be invisible state.
	InstanceCreateResult CreateScriptInstance(
		ecs::Store &store,
		std::string_view className,
		ecs::Entity parent = ecs::NULL_ENTITY,
		bool clientExecution = false
	);
	// Copies into the client range when called from a client script or local tree.
	ecs::Entity CloneScriptInstance(ecs::Store &store, ecs::Entity source, bool clientExecution = false);
}
