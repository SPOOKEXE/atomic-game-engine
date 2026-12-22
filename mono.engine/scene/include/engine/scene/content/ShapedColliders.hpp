#pragma once

// Which colliders stand for a mesh, and which meshes are wanted split.
//
// The collision bakes ask every tick what the colliders of a world need built.
// Most colliders are boxes and need nothing, so the few that name a mesh are
// kept here, put right from what changed, and a world of a million still parts
// costs a tick nothing.
//
// Colliders outside Workspace and its viewports need no shape and are in no
// list.
//
// @tier L7 · shared

#include <engine/core/IdMap.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The lists. A resource, derived from the colliders: never saved, and a loaded
	// world gathers it again.
	class ShapedColliders {
	  public:
		// The colliders whose shape is built from an editable mesh, sorted by
		// entity. The mesh they name may be gone.
		std::span<const ecs::Entity> Editable() const {
			return EditableList;
		}

		// The geometry some collider wants as a compound, each once, by text.
		std::span<const core::Name> Compounds() const {
			return CompoundList;
		}

		// The colliders with the shape of a compound, sorted by entity.
		std::span<const ecs::Entity> CompoundOwners() const {
			return CompoundOwnerList;
		}

		// Brings the lists up to date. The whole world is read the first time,
		// after a load, and in a world where nobody observes `Collider`.
		void Sync(ecs::Store &store);

	  private:
		// One collider in a list. The entity is null in a place given up.
		struct Row {
			ecs::Entity Owner;
			core::Name Geometry;
			bool Editable = false;
			bool Compound = false;
		};

		void Look(const ecs::Store &store, ecs::Entity entity);
		void Use(core::Name compound, bool more);
		void Relist();

		std::vector<ecs::Entity> EditableList;
		std::vector<core::Name> CompoundList;
		std::vector<ecs::Entity> CompoundOwnerList;
		std::vector<Row> Rows;
		std::vector<uint32_t> Vacant;
		core::IdMap Places;
		// How many colliders want each compound.
		std::unordered_map<core::Name, uint32_t> Uses;
		bool EditableMoved = false;
		bool CompoundOwnersMoved = false;
		bool CompoundsMoved = false;
		// Whether the world has been read whole, so changes are enough.
		bool Gathered = false;
		// The `Collider` write epoch the lists are good for.
		uint64_t Version = 0;
	};

	// The world's lists, brought up to date.
	const ShapedColliders &ShapedCollidersOf(ecs::Store &store);

	// Registers the resource under an explicit name. Idempotent.
	void RegisterShapedColliders();
}
