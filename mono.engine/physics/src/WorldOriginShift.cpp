#include "JointsInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/WorldOriginShift.hpp>
#include <engine/world/WorldOrigin.hpp>

namespace engine::physics {

	void ShiftPhysicsOrigin(ecs::Store &store, const core::Vector3 &delta) {
		// Joints pinned to the world. A `ViewportFrame` root's are pinned in
		// its own coordinates, which stay.
		if (JointState *joints = store.ResourceMutable<JointState>())
			for (JointAnchor &anchor : joints->Anchors)
				anchor.World.Position = anchor.World.Position + delta;
		PhysicsWorld *world = store.ResourceMutable<PhysicsWorld>();
		if (world == nullptr) return;
		for (auto *cache :
			 {&PipelineInternals::ImpulseCache(*world), &PipelineInternals::ImpulseNext(*world)})
			for (ContactImpulse &impulse : *cache)
				impulse.Position = impulse.Position + delta;
		for (DormantPoint &held : PipelineInternals::Solver(*world).Sleep.Points)
			held.Point.Position = held.Point.Position + delta;
		// The rebuild compares each sleeper's support with what it was, so
		// what it was moves too, and nothing wakes for the shift alone.
		for (PlacedCollider &placed : PipelineInternals::StaticShapes(*world))
			placed.Shape.Frame.Position = placed.Shape.Frame.Position + delta;
		for (core::AABB &bounds : PipelineInternals::PreviousDynamicBounds(*world))
			bounds = {bounds.Minimum + delta, bounds.Maximum + delta};
		world->MarkStaticDirty();
	}

	void RegisterPhysicsOriginShift() {
		(void)world::RegisterOriginShift("physics", ShiftPhysicsOrigin);
	}
}
