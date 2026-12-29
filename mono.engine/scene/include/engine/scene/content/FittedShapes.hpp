#pragma once

// Baked collision geometry placed where its part draws its mesh.
//
// A baked shape is kept once, in the space it was authored in. The part draws
// its mesh centred and stretched into its size, so a collider that used the
// shape as authored would stand beside the picture. Each collider whose part
// needs that fit has a fitted copy here, shared by all that need the same one.
// The solver and the queries read the copy as they read any shape, so a fit
// costs them nothing.
//
// **The fit is the drawn mesh's, whatever mesh is collided with.** A simple mesh
// made to stand for a detailed one is authored over it, in its space. A part
// that draws no mesh, or one this machine has not got, collides with the points
// as they are authored.
//
// @tier L7 · shared
// @since v0.28

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/IdMap.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/meshes/MeshFit.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Whether a collider of this kind collides as baked geometry it names.
	constexpr bool NamesBakedShape(ShapeKind kind) {
		return kind == ShapeKind::Hull || kind == ShapeKind::Mesh || kind == ShapeKind::Compound;
	}

	// The geometry one collider has, at most one of the three. With none it
	// collides as its bound.
	struct ColliderGeometry {
		const collision::ConvexHull *Hull = nullptr;
		const collision::TriangleMesh *Mesh = nullptr;
		const collision::CompoundHull *Compound = nullptr;
		// Which bake it is, for whoever keeps something made from it. No other
		// geometry of this process has the number, while an address is used again
		// and a mesh that is edited is written over where it is. Zero with no
		// geometry, and for a copy the caller placed.
		uint64_t Edition = 0;
	};

	// One shape placed, of the kind that was asked for.
	struct FittedCopy {
		collision::ConvexHull Hull;
		collision::TriangleMesh Mesh;
		collision::CompoundHull Compound;
		// See `ColliderGeometry::Edition`. Given by the world that keeps the copy.
		uint64_t Edition = 0;
	};

	// Places `from` as `fit` says.
	//
	// @param from The shape as authored. Whichever of the three it has is placed.
	// @param into Receives the shape and has to outlive the answer.
	// @return The placed shape.
	ColliderGeometry FitGeometry(const ColliderGeometry &from, const MeshFit &fit, FittedCopy &into);

	// The fitted copies of one world. A resource, derived: never saved, and a
	// loaded world makes them again.
	class FittedShapes {
	  public:
		// Whether `owner` has an answer here for the shape its collider names,
		// and the answer. Without one it uses the shape as authored.
		bool Find(ecs::Entity owner, const Collider &collider, ColliderGeometry &out) const;

		// Brings the copies up to date from what changed.
		//
		// @param store The world. Not the one that is holding this object: take it
		//              out first, as `RefreshFittedShapes` does.
		// @param limit How many points and triangles may be placed. At least one
		//              shape always is, and what is left over waits for the next
		//              call with the fit it had, or as its bound if it had none.
		void Sync(ecs::Store &store, uint64_t limit);

		// The box a part drawing `mesh` stretches it by, or false when this machine
		// has no such mesh.
		bool BoxOf(const ecs::Store &store, core::Name mesh, core::AABB &box);

		// The colliders whose geometry the last `Sync` changed, by entity.
		std::span<const ecs::Entity> Moved() const {
			return MovedOwners;
		}

		// Points and triangles the last `Sync` placed.
		uint64_t Placed() const {
			return PlacedWork;
		}

		// Copies held, each counted once however many colliders share it.
		size_t CopyCount() const;

	  private:
		// What was fitted, and how. No copy is needed while `Edition` is zero.
		struct Key {
			core::Name Geometry;
			ShapeKind Kind = ShapeKind::Box;
			uint64_t Edition = 0;
			MeshFit Fit;

			bool operator==(const Key &) const = default;
		};
		struct KeyHash {
			size_t operator()(const Key &key) const;
		};
		// One collider that names baked geometry on a part that draws a mesh. The
		// owner is null in a place given up.
		struct Row {
			ecs::Entity Owner;
			core::Name Geometry;
			core::Name Drawn;
			// The `EditableMesh` drawn, or zero for a mesh from content.
			uint64_t DrawnInstance = 0;
			ShapeKind Kind = ShapeKind::Box;
			// No copy yet, for want of work this tick.
			bool Waiting = false;
			Key Made;
			std::shared_ptr<const FittedCopy> Shape;
		};
		struct MeshBox {
			uint32_t Revision = 0;
			core::AABB Box;
		};
		// The authored shapes under one name, looked up once a sync.
		struct Source {
			ColliderGeometry Shapes;
			std::array<uint64_t, 3> Editions{};
		};
		struct Pass;

		void Gather(ecs::Store &store, const CollisionShapes *shapes, std::vector<ecs::Entity> &changed);
		void
		ListUsers(const ecs::Store &store, const CollisionShapes *shapes, std::vector<ecs::Entity> &changed);
		void Look(const ecs::Store &store, ecs::Entity entity, Pass &pass);
		void Make(Pass &pass, uint64_t limit);
		void Give(Row &row, const Key &key, std::shared_ptr<const FittedCopy> shape);
		void Drop(ecs::Entity entity);

		std::vector<Row> Rows;
		std::vector<uint32_t> Vacant;
		core::IdMap Places;
		std::unordered_map<Key, std::weak_ptr<const FittedCopy>, KeyHash> Copies;
		std::unordered_map<uint64_t, MeshBox> Boxes;
		std::vector<ecs::Entity> Unfinished;
		std::vector<ecs::Entity> MovedOwners;
		// Held for one sync more, so a shape made now cannot have the address of
		// the one it replaces, which is how the solver tells them apart.
		std::vector<std::shared_ptr<const FittedCopy>> Retired;
		// The write epochs and the shape table's edition this is good for.
		std::array<uint64_t, 5> Versions{};
		uint64_t ShapesEdition = 0;
		// The last collider given a copy when work ran out, so the next in line is
		// first and none is passed over for good.
		uint64_t Turn = 0;
		uint64_t PlacedWork = 0;
	};

	// Brings the world's fitted copies up to date. Run it after
	// `RefreshEditableMeshCollision` and `RefreshCompoundShapes`, which make the
	// shapes it copies.
	//
	// @param limit See `FittedShapes::Sync`.
	// @return The copies. What `Moved` lists has other geometry than before, and
	//         a caller holding pointers for it looks them up again.
	const FittedShapes &
	RefreshFittedShapes(ecs::Store &store, uint64_t limit = std::numeric_limits<uint64_t>::max());

	// How a part draws its mesh, which its collider follows. Everything stays
	// where it is for a part that draws none.
	MeshFit DrawnFitOf(ecs::Store &store, ecs::Entity part);

	// The same for a part that is not in the world: one that draws `mesh` at
	// `size` metres.
	MeshFit DrawnFitOf(ecs::Store &store, core::Name mesh, const core::Vector3 &size);

	// Answers what geometry a collider has. Made once for a walk of many, from a
	// world whose shapes do not change while it is held.
	class ColliderShapes {
	  public:
		// Knows no shape, so every collider is its bound.
		ColliderShapes() = default;
		explicit ColliderShapes(const ecs::Store &store);

		// @param owner    The part, which decides the fit. Null for a volume that is
		//                 no part's, which has the shape as authored.
		// @param collider Its collider, or one like it.
		ColliderGeometry Of(ecs::Entity owner, const Collider &collider) const {
			if (Named == nullptr || !NamesBakedShape(collider.Shape)) return {};
			return Look(owner, collider);
		}

	  private:
		ColliderGeometry Look(ecs::Entity owner, const Collider &collider) const;

		// arch-waiver ecs-copy: a view of the store's baked shapes for one walk.
		const CollisionShapes *Named = nullptr;
		// arch-waiver ecs-copy: a view of the store's fitted copies for one walk.
		const FittedShapes *Fitted = nullptr;
	};

	// Registers the resource under an explicit name. Idempotent.
	void RegisterFittedShapes();
}
