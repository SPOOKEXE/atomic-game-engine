// The names and classes of instances that left the tree, kept readable for two tree barriers.
//
// Roblox keeps a destroyed instance readable while a script holds it, so a
// `ChildRemoved` handler can still read the child's `Name`. This engine frees
// the row on destroy, and `ChildRemoved` is delivered a barrier later, so by
// then the name is gone. Each VM records the name and class as the instance leaves its
// parent (from the `Store::OnDescendantRemoving` hook, before the row moves or
// is freed) and its tree pump keeps the record readable while it delivers.
//
// What was recorded before a delivery starts stays until the next one ends. What
// a handler removes during a delivery waits for the next one, since its signals
// do too.

#pragma once

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <unordered_map>

namespace engine::script {

	// What stays readable of an instance that left the tree.
	struct DepartedInstance {
		core::Name Name;
		// The class it was created as, so a JavaScript wrapper gets its accessors.
		ecs::ClassId Class;
	};

	// Records of instances that left the tree, held until the delivery after the
	// one that reports them ends. Physics tells that a contact is over one step
	// after a handler destroyed one of its parts.
	class DepartedInstances {
	  public:
		// Notes an instance that is leaving its parent.
		void Record(ecs::Entity instance, DepartedInstance departed) {
			Pending[instance.Id] = departed;
		}

		// Starts a delivery: everything recorded so far stays readable until `Finish`.
		void Begin() {
			for (const auto &[id, departed] : Pending)
				Delivering[id] = departed;
			Pending.clear();
		}

		// Ends a delivery, dropping what the one before it delivered.
		void Finish() {
			Delivered.swap(Delivering);
			Delivering.clear();
		}

		// The record, or null when the instance was not recorded.
		const DepartedInstance *Find(ecs::Entity instance) const {
			if (const auto pending = Pending.find(instance.Id); pending != Pending.end())
				return &pending->second;
			if (const auto delivering = Delivering.find(instance.Id); delivering != Delivering.end())
				return &delivering->second;
			if (const auto delivered = Delivered.find(instance.Id); delivered != Delivered.end())
				return &delivered->second;
			return nullptr;
		}

	  private:
		std::unordered_map<uint64_t, DepartedInstance> Pending;
		std::unordered_map<uint64_t, DepartedInstance> Delivering;
		std::unordered_map<uint64_t, DepartedInstance> Delivered;
	};

}
