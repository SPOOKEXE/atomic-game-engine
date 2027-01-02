#pragma once

// How the physics steps get into a world.
//
// Three entry points, in the order a host calls them: register the types at
// startup, prepare each world as it is built, register the systems on its
// scheduler.
//
// **The steps are registered as one system per phase, not one per step.**
// `ecs::Scheduler` is explicit that two systems in the same phase have no
// ordering guarantee, and `SyncBroadphase` reading the transforms
// `IntegrateMotion` just wrote is not a preference - it is a hard dependency. So
// the order is expressed by composition, which the scheduler's contract
// supports, rather than by registration order, which it does not.
// Each step still opens its own profiler span, so the overlay separates them
// anyway.
//
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <limits>
#include <span>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::physics {

	// Registers this module's resource under an explicit name.
	//
	// Called once during single-threaded startup, before any world is built and
	// before `ecs::Components::Seal`. A resource is keyed by a component id too,
	// so one that is never registered here would be minted by the first
	// `Store::SetResource` - under the compiler's spelling of the type, and
	// aborting outright once the table is sealed.
	//
	// Idempotent.
	void RegisterPhysicsComponents();

	// Gives a world its `PhysicsWorld` resource and starts the change tracking
	// the broad phase needs.
	//
	// **Call it when the world is built, not when it first ticks.**
	// `Store::Observe` moves every row already carrying the component into an
	// archetype with somewhere to put the bits, which is a structural change
	// nobody asked for at a moment nobody expected. It is also the reason this
	// is a separate call rather than something `SyncBroadphase` does lazily.
	//
	// Observing is what makes "only rebuild the static index when static
	// geometry changed" a fact rather than a hope: without it `Store::Changed`
	// is always false, and the static index would silently never be rebuilt.
	//
	// @param store    The world to prepare.
	// @param cellSize Grid cell edge in metres, or the `spatial::HashGrid`
	//                 default. About twice the median collider extent; the
	//                 measurement behind the default is in that header.
	void PreparePhysicsWorld(ecs::Store &store, float cellSize = 0.0f);

	// Builds the collision shapes the world's `EditableMesh` rows are wanted as:
	// a big static one is cut into cells, the rest are baked whole. In a
	// physics tick the work budget may leave some for the next; outside one
	// everything is built at once. Until it has run, a collider naming a mesh made at
	// run time collides as its bounding box. Then every baked shape is placed as
	// its part draws it, by `SyncFittedCollision`.
	//
	// `RegisterPhysicsSystems` runs it every tick. A replica, which steps no
	// physics, calls it before `SyncBroadphase`.
	//
	// @param store A world with a prepared physics world.
	// @since v0.27
	void SyncMeshCollision(ecs::Store &store);

	// Places the baked shapes as their parts draw them (`scene::FittedShapes`) and
	// tells the static indexes which colliders that changed. `SyncMeshCollision`
	// ends with it. A host that bakes for itself, as Studio does for a world that
	// is not ticking, calls it after.
	//
	// @param store The world. One with no physics is fitted all the same.
	// @param limit How much to place, per `scene::FittedShapes::Sync`.
	// @return How much was placed.
	// @since v0.28
	uint64_t SyncFittedCollision(ecs::Store &store, uint64_t limit = std::numeric_limits<uint64_t>::max());

	// Tells every static index of the world that `scene::CollisionShapes` was
	// written, so the next `SyncBroadphase` resolves its shapes again.
	//
	// **Static colliders hold pointers into the shape table**, and a bake can
	// move or drop its rows. Anything that bakes outside `SyncMeshCollision`,
	// such as Studio refreshing the shapes of the world it shows, has to call
	// this, or the next step reads a freed mesh. Safe on a world with no
	// physics.
	//
	// @param store The world whose shape table changed.
	// @since v0.27
	void MarkCollisionShapesChanged(ecs::Store &store);

	// The same for a caller that says since when: only the colliders are looked at again
	// that name a shape set or forgotten since then, and none for a mesh that nothing names.
	//
	// @param edition `scene::CollisionShapes::Edition` from before the change.
	// @since v0.28
	void MarkCollisionShapesChanged(ecs::Store &store, uint64_t edition);

	// Adds the physics steps to a world's scheduler.
	//
	// Two systems: `physics.simulation` in `Phase::Simulation`, which
	// integrates, projects rigid assemblies, then indexes, and `physics.contacts` in
	// `Phase::PostSimulation`, which pairs, intersects, solves and publishes.
	// The contact steps then publish and project rigid assemblies once more so a
	// collision correction cannot pull a welded part loose.
	//
	// **How many times the six run is the world's `PhysicsClock`'s business.**
	// A world that never set a rate runs them once per tick, which is what they
	// did before the clock existed. A slower world skips whole ticks; a faster
	// one finishes its extra steps inside `physics.contacts`. See `Clock.hpp`.
	//
	// @param scheduler The scheduler to add to.
	void RegisterPhysicsSystems(ecs::Scheduler &scheduler);

	// Runs one world tick of physics for `bodies` alone. Every other moving
	// body is parked for it: not integrated, fixed in the solver and still
	// collided with. A replica steps the assembly its player owns this way
	// (`StepOwned`); a world with `RegisterPhysicsSystems` has no use for it.
	//
	// @param store  A prepared world whose `Time().Delta` is the tick to step.
	// @param bodies Moving bodies, in any order. Others in Workspace are parked.
	// @return Whether any step ran. `false` for no bodies, an unprepared or
	//         paused world, a tick already in progress, or a refused one.
	bool StepOnly(ecs::Store &store, std::span<const ecs::Entity> bodies);
}
