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
// What is asked of each editable mesh is kept as well, with the meshes whose
// answer may not be baked yet. A bake looks at those and at no others, so a mesh
// that did not change costs a tick nothing however many of them stand there.
//
// @tier L7 · shared

#include <engine/core/IdMap.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct CollisionShapes;

	// The lists. A resource, derived from the colliders: never saved, and a loaded
	// world gathers it again.
	class ShapedColliders {
	  public:
		// What the colliders ask of one editable mesh.
		//
		// A collider asks for a shape while `CanQuery` is on, because a query runs on a
		// const store and cannot build one. Without it the collider only meets bodies,
		// so it asks while it moves itself or a moving body is near. One that neither
		// collides, touches nor is queried asks for nothing.
		struct Wish {
			// How many of them ask for a shape at all, a hull, and a set of hulls.
			//@{
			uint32_t Shapes = 0;
			uint32_t Hulls = 0;
			uint32_t Compounds = 0;
			//@}
			// How many name the mesh, and how many of those are in Workspace itself.
			//@{
			uint32_t Owners = 0;
			uint32_t Resident = 0;
			//@}
			// Corners and indices that count as resident collision geometry.
			uint64_t Elements = 0;
			// Whether the mesh collides through cells.
			bool Splits = false;
		};

		// The wishes for one `EditableMesh` by its complete entity id, or null when no
		// collider names it.
		const Wish *WishOf(uint64_t mesh) const;

		// The meshes to look at, sorted: the mesh, what is asked of it or its shape was
		// written since somebody settled it. One may be gone, or be asked for no more.
		std::span<const uint64_t> Unsettled() const {
			return UnsettledMeshes;
		}

		// Says that all of them were looked at but for `still`, sorted, and that the
		// shape table is as the caller left it at `shapes`.
		void Settle(std::vector<uint64_t> still, uint64_t shapes);

		// `Wish::Elements` of every mesh.
		uint64_t ResidentElements() const {
			return Elements;
		}

		// How many editable meshes some collider names. The others are only drawn.
		size_t MeshCount() const {
			return Wishes.size();
		}

		// The colliders whose mesh collides through cells, sorted by entity. They may
		// be cells themselves, or stand where they get none.
		std::span<const ecs::Entity> Cut() const {
			return CutList;
		}

		// Whether a collider in `Cut`, a cell or the mesh of one was written since
		// `CutsLookedAt`, or `versions` are not the ones of then. They are the write
		// epochs of what the caller reads besides, and one of zero is not known.
		//@{
		bool CutsMoved(const std::array<uint64_t, 4> &versions) const {
			return CutTouched || versions != CutVersions || std::ranges::find(versions, 0u) != versions.end();
		}
		void CutsLookedAt(const std::array<uint64_t, 4> &versions) {
			CutTouched = false;
			CutVersions = versions;
		}
		//@}

		// The geometry some collider wants as a compound, each once, by text.
		std::span<const core::Name> Compounds() const {
			return CompoundList;
		}

		// Whether every one of `Compounds` had a shape in the table of this edition.
		//@{
		bool CompoundsMade(uint64_t shapes) const {
			return CompoundsMadeAt == shapes;
		}
		void NoteCompoundsMade(uint64_t shapes) {
			CompoundsMadeAt = shapes;
		}
		//@}

		// The colliders with the shape of a compound, sorted by entity.
		std::span<const ecs::Entity> CompoundOwners() const {
			return CompoundOwnerList;
		}

		// Adds the listed colliders whose shape is one of `geometry`: all that name an editable
		// mesh, and all compounds.
		void OwnersOf(std::span<const core::Name> geometry, std::vector<ecs::Entity> &owners) const;

		// Brings the lists up to date. The whole world is read the first time,
		// after a load, and in a world where nobody observes `Collider` and
		// `EditableMesh`.
		void Sync(ecs::Store &store);

		// Looks at the colliders that only meet bodies again. `Sync` leaves them as they
		// were, because whether a body is near changes with every step.
		void Meet(ecs::Store &store);

	  private:
		// One collider in a list. The entity is null in a place given up.
		struct Row {
			ecs::Entity Owner;
			core::Name Geometry;
			// The editable mesh it names, or zero.
			uint64_t Mesh = 0;
			bool Hull = false;
			bool Compound = false;
			// In a ViewportFrame's own physics, which has limits of its own.
			bool Rooted = false;
			// Whether it is a cell of a cut mesh.
			bool Cell = false;
			// Whether it only meets bodies, and whether it asks for a shape now.
			bool Waits = false;
			bool Asks = false;

			bool operator==(const Row &) const = default;
		};

		void Look(const ecs::Store &store, ecs::Entity entity);
		void Use(core::Name compound, bool more);
		void Count(const Row &row, bool more);
		void Reckon(const ecs::Store &store);
		void ListReshaped(const CollisionShapes *shapes);
		void Relist();

		// Only looked up in, never walked where the order could show.
		std::unordered_map<uint64_t, Wish> Wishes;
		// Meshes whose wish has to be reckoned again.
		std::vector<uint64_t> Touched;
		std::vector<uint64_t> UnsettledMeshes;
		std::vector<ecs::Entity> CutList;
		std::vector<ecs::Entity> WaitingList;
		uint64_t Elements = 0;
		std::vector<core::Name> CompoundList;
		std::vector<ecs::Entity> CompoundOwnerList;
		std::vector<Row> Rows;
		std::vector<uint32_t> Vacant;
		core::IdMap Places;
		// How many colliders want each compound.
		std::unordered_map<core::Name, uint32_t> Uses;
		bool CutsRelisted = false;
		bool CutTouched = true;
		std::array<uint64_t, 4> CutVersions{};
		bool WaitingMoved = false;
		bool CompoundOwnersMoved = false;
		bool CompoundsMoved = false;
		uint64_t CompoundsMadeAt = 0;
		// Whether the world has been read whole, so changes are enough.
		bool Gathered = false;
		// The write epochs of `Collider` and `EditableMesh` and the edition of the
		// shape table the lists are good for.
		std::array<uint64_t, 2> Versions{};
		uint64_t ShapesEdition = 0;
	};

	// The world's lists, brought up to date.
	const ShapedColliders &ShapedCollidersOf(ecs::Store &store);

	// The same with `ShapedColliders::Meet`, for whoever is about to bake. Good until
	// the world is written.
	ShapedColliders &ShapedCollidersMet(ecs::Store &store);

	// Whether the shapes `wish` asks for are baked from the mesh as it is now, but for
	// a compound, which `RefreshCompoundShapes` makes.
	//
	// @param mesh The `EditableMesh`, by complete entity id. It has to be alive.
	bool EditableMeshBaked(const ecs::Store &store, uint64_t mesh, const ShapedColliders::Wish &wish);

	// Registers the resource under an explicit name. Idempotent.
	void RegisterShapedColliders();
}
