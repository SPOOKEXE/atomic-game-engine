#pragma once

// The baked shapes a `Collider` names, resolved once per world.
//
// **`scene::SurfaceTable`'s arrangement, one layer of indirection further.** A
// `Collider` names its geometry with a string because a name is what survives a
// save file, a wire format and a rename - rule 4 of the root `AGENTS.md`. The
// bytes behind that name are a hull or a triangle soup, and they are the same
// bytes on every part that uses them, so they live in a resource and the loop
// reads them once.
//
// **Why the table is here and not in `physics`.** `collision` is L5 and
// `physics` is L8, so physics could hold this - but then a `server`-tier host
// that wanted to *fill* it would have to reach L8 to do so, and the thing that
// fills it is whoever loaded the content. `scene` is where the components that
// name shapes already are, and it is below every host.
//
// **Nothing here reads a file.** A hull arrives as points and a mesh as vertices
// and indices; turning a `.glb` into those is `bake`'s job at L9, and an edge
// from here to it would invert the stack.
//
// @tier L7 · shared
// @since v0.17

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// Every baked collision shape one world can name.
	//
	// One per world, as a resource. A world with no mesh colliders in it holds an
	// empty one and costs nothing.
	//
	// **Tables share the shapes, not the rows.** A program bakes delivered content once
	// and gives it to every world it has open, and a room of detailed meshes is a
	// hundred megabytes. A copied table holds the same shapes, and a shape set by its
	// pointer is the one the caller has.
	//
	// @since v0.17
	struct CollisionShapes {
		// One named convex hull.
		struct HullRow {
			// What the authored shape is called.
			core::Name Name;

			// The hull itself, never null.
			std::shared_ptr<const collision::ConvexHull> Shape;

			// Which bake of it this is, from `NextEdition`.
			uint64_t Edition = 0;

			// Made here from a value, so it may be written over while no copy of the
			// table shares it.
			bool Own = false;
		};

		// One named triangle mesh.
		struct MeshRow {
			// What the authored shape is called.
			core::Name Name;

			// The mesh itself, never null.
			std::shared_ptr<const collision::TriangleMesh> Shape;

			// Which bake of it this is, from `NextEdition`.
			uint64_t Edition = 0;

			// Made here from a value, so it may be written over while no copy of the
			// table shares it.
			bool Own = false;
		};

		// One named set of convex hulls.
		struct CompoundRow {
			// The mesh it was split from, and what a `Collider` names.
			core::Name Name;

			// The hulls and the tree over them, never null.
			std::shared_ptr<const collision::CompoundHull> Shape;

			// Which bake of it this is, from `NextEdition`.
			uint64_t Edition = 0;

			// Made here from a value, so it may be written over while no copy of the
			// table shares it.
			bool Own = false;
		};

		// The shapes, in the order they came but for those moved into a gap. Written by
		// the functions below only, which keep the index the names are found by.
		//
		// **Static colliders hold pointers to the shapes.** A row that comes or goes
		// moves none of them, so a ray asked between the arrival of a mesh and the next
		// step does not read a freed one. See `ReleaseReplaced` for a row set again or gone.
		//@{
		std::deque<HullRow> Hulls;
		std::deque<MeshRow> Meshes;
		std::deque<CompoundRow> Compounds;
		//@}

		// Adds or replaces a hull.
		//
		// **Replaces rather than appends a second row with the same name.** Two
		// rows for one name is a lookup whose answer depends on which was found
		// first, and the case that produces it is a world reloading content it
		// already had.
		//
		// @param name  What a `Collider::Geometry` will say.
		// @param shape The hull, in the space the drawn mesh is authored in. A
		//              part that draws it fits it to its size: `FittedShapes`.
		void SetHull(core::Name name, collision::ConvexHull shape);

		// The same with a hull that others may hold too. Nothing happens, and `Edition`
		// stays, when the row already has this one.
		// @since v0.28
		void SetHull(core::Name name, std::shared_ptr<const collision::ConvexHull> shape);

		// Adds or replaces a triangle mesh, per `SetHull`.
		//
		// Drops the compound under the same name: it was split from the mesh
		// this replaces, and `RefreshCompoundShapes` splits the new one.
		//
		// @param name  What a `Collider::Geometry` will say.
		// @param shape The mesh, in the space of the drawn mesh, per `SetHull`.
		void SetMesh(core::Name name, collision::TriangleMesh shape);

		// The same with a mesh that others may hold too, per `SetHull`. The compound
		// stays when the row already has this one.
		// @since v0.28
		void SetMesh(core::Name name, std::shared_ptr<const collision::TriangleMesh> shape);

		// Adds or replaces a compound, per `SetHull`.
		//
		// @param name  What a `Collider::Geometry` will say.
		// @param shape The hulls, in the space of the drawn mesh, per `SetHull`.
		// @since v0.27
		void SetCompound(core::Name name, collision::CompoundHull shape);

		// The same with a compound that others may hold too, per `SetHull`.
		// @since v0.28
		void SetCompound(core::Name name, std::shared_ptr<const collision::CompoundHull> shape);

		// The hull under a name, or nothing.
		//
		// **There is deliberately no get-or-default**, matching `SurfaceTable`: a
		// caller has to decide what a missing shape means, and for `physics` the
		// answer is "collide as the part's bound" rather than "do not collide",
		// which is a decision a default here would have taken away.
		//
		// @param name The name to resolve.
		// @return A pointer good until `ReleaseReplaced`, once the name was set again or
		//         forgotten. `nullptr` when there is none.
		const collision::ConvexHull *FindHull(core::Name name) const;

		// The triangle mesh under a name, or nothing. See `FindHull`.
		//
		// @param name The name to resolve.
		// @return A pointer as `FindHull` gives it, or `nullptr`.
		const collision::TriangleMesh *FindMesh(core::Name name) const;

		// The compound under a name, or nothing. See `FindHull`.
		//
		// @param name The name to resolve.
		// @return A pointer as `FindHull` gives it, or `nullptr`. The next `SetMesh`
		//         forgets the compound.
		// @since v0.27
		const collision::CompoundHull *FindCompound(core::Name name) const;

		// The same with which bake it is, for whoever keeps something made from it.
		// @since v0.28
		//@{
		const HullRow *HullRowOf(core::Name name) const;
		const MeshRow *MeshRowOf(core::Name name) const;
		const CompoundRow *CompoundRowOf(core::Name name) const;
		//@}

		// Drops every shape registered under a name, if any are.
		//
		// **Because a shape can now outlive its author.** Every filler before
		// v0.19 was content: a manifest is walked once, and a name registered
		// from it is wanted for as long as the world is. A script that builds
		// geometry at run time is the other case - a terrain streamer creates
		// and destroys a mesh per chunk as somebody walks - and a table that
		// only ever grew would hold a hull and a triangle soup per chunk ever
		// built, none of which anything can name again.
		//
		// Silent when the name is not there, which is the ordinary case for a
		// mesh that never had a collider.
		//
		// @param name The shape to forget.
		// @since v0.19
		void Forget(core::Name name);

		// Lets go of the shapes that were forgotten or had another put in their place,
		// which are kept because a static collider may still point to them. Call it once
		// nothing does.
		// @since v0.28
		//@{
		bool HoldsReplaced() const {
			return !Replaced.empty();
		}
		void ReleaseReplaced() {
			Replaced.clear();
		}
		//@}

		// A number that grows with every shape set or forgotten. No two tables of a
		// process share one unless one is a copy of the other.
		// @since v0.28
		uint64_t Edition() const {
			return Changes.empty() ? ChangesFrom : Changes.back().Edition;
		}

		// The next edition, for a shape made from one of these that has to be told
		// apart from every other. Any thread.
		// @since v0.28
		static uint64_t NextEdition();

		// Lists the names set or forgotten since `Edition` was `seen`.
		//
		// @param names Added to, with a name once for each change.
		// @return False when that is not known: the table is not the one `seen` was
		//         read from, or too much has happened since.
		// @since v0.28
		bool ChangedSince(uint64_t seen, std::vector<core::Name> &names) const;

		// How many shapes of each kind are registered.
		//@{
		size_t HullCount() const {
			return Hulls.size();
		}

		size_t MeshCount() const {
			return Meshes.size();
		}

		size_t CompoundCount() const {
			return Compounds.size();
		}
		//@}

		// Elements of every array the shapes hold, and one for each shape: how much
		// geometry is resident, without a walk over it.
		// @since v0.28
		uint64_t ElementCount() const {
			return Elements;
		}

	  private:
		struct Change {
			core::Name Name;
			uint64_t Edition = 0;
		};

		// Where the shapes of one name are in the three lists.
		struct Places {
			static constexpr uint32_t NOWHERE = ~uint32_t(0);
			uint32_t Hull = NOWHERE;
			uint32_t Mesh = NOWHERE;
			uint32_t Compound = NOWHERE;
		};

		uint64_t Note(core::Name name);
		template <class Row, class Shape>
		void Put(std::deque<Row> &rows, uint32_t Places::*kind, core::Name name, Shape shape);
		template <class Row, class Shape>
		bool Share(
			std::deque<Row> &rows, uint32_t Places::*kind, core::Name name, std::shared_ptr<const Shape> shape
		);
		template <class Row> void Drop(std::deque<Row> &rows, uint32_t Places::*kind, core::Name name);
		template <class Row>
		const Row *Look(const std::deque<Row> &rows, uint32_t Places::*kind, core::Name name) const;

		// Streamed ground alone has hundreds of shapes, and each is asked for by name
		// at every bake. Only looked up in, never walked.
		std::unordered_map<core::Name, Places> Index;
		uint64_t Elements = 0;

		// Shapes no row has any more. See `ReleaseReplaced`.
		std::vector<std::shared_ptr<const void>> Replaced;

		// The latest changes, oldest first, and the edition before the first.
		std::vector<Change> Changes;
		uint64_t ChangesFrom = NextEdition();
	};

	// Bakes a hull and a triangle mesh from one set of points and indices.
	//
	// **The one place either shape is built**, which is why it is here rather
	// than beside a caller: `game::AddCollisionShapes` bakes a delivered mesh
	// and `RefreshEditableMeshCollision` bakes one a script built this frame,
	// and a second copy of "quickhull the points, then soup the triangles" is
	// two places for the two paths to drift apart on tolerance or winding.
	//
	// Both, rather than whichever the collider asks for. A `Collider` names its
	// geometry and picks its `ShapeKind` separately, and the two are edited by
	// different people at different times - so baking only the kind that
	// happens to be selected would make switching a part from `Hull` to `Mesh`
	// depend on whether anything else in the world had already asked for one.
	//
	// Nothing is registered for an empty point list: see `game::
	// AddCollisionShapes`, which refuses the same case for the same reason - an
	// empty hull is a collider that is a single point at the part's origin,
	// which stops nothing and says nothing.
	//
	// @param into    The table to write into.
	// @param name    What a `Collider::Geometry` will say.
	// @param points  The vertices, in the space of the drawn mesh.
	// @param indices Three per triangle, into `points`.
	// @since v0.19
	void BakeCollisionShapes(
		CollisionShapes &into,
		core::Name name,
		std::span<const core::Vector3> points,
		std::span<const uint32_t> indices
	);

	// Splits every mesh a `Compound` collider names and no compound exists for
	// yet, and registers the result.
	//
	// Apart from `BakeCollisionShapes`, and only for meshes something asks for,
	// because a split costs tens to hundreds of milliseconds where a hull or a
	// soup costs one. Meshes split on several workers; the table is written once,
	// in name order. The shapes split from delivered content are kept for the
	// process, so a second world or a second Play does not pay again.
	//
	// A name with no mesh behind it is left alone and asked for again next call.
	// Run `RefreshEditableMeshCollision` first: a script-built mesh is split from
	// the revision that function last accepted.
	//
	// @param store    The world.
	// @param deferred Sorted `EditableMesh` ids not to split this call.
	// @return How many compounds were added. A caller holding pointers into the
	//         table resolves them again when this is not zero.
	// @since v0.27
	size_t RefreshCompoundShapes(ecs::Store &store, std::span<const uint64_t> deferred = {});

	// The world's shape table, or nothing.
	//
	// **A free function rather than the resource at each call site**, for
	// `SurfaceTable`'s reason: a world that never registered a shape has no
	// resource at all, and a caller that forgot the null check would dereference
	// nothing on the first world without a mesh collider in it.
	//
	// @param store The world.
	// @return The table, or `nullptr`.
	// @since v0.17
	const CollisionShapes *CollisionShapesOf(const ecs::Store &store);
}
