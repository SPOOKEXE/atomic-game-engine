#pragma once

// arch-waiver public-header: forward physics API. Pipelines and suites step the
// constraint joint pass directly, as they do `SolveRigidJoints`.

// Solving `scene::Constraint` rows: ball sockets, hinges, prismatic and
// cylindrical joints, ropes and springs.
//
// One sequential-impulse pass over velocities, run after the contact solver has
// published. Each joint becomes rows on its six axes in `Attachment0`'s frame:
//
// - **Locked** axes are hard equality rows.
// - **Limited** axes are one-sided rows that hold the offset between
//   `LinearLower` / `LinearUpper` or `AngularLower` / `AngularUpper`. When all
//   three linear axes are `Limited` the joint is a rope: the limit is on the
//   anchor distance, read from the X limits.
// - **Driven** axes (`Stiffness` or `Damping` above zero) are soft rows pulled
//   towards `Target`, with each row's impulse capped by `MaxForce` or
//   `MaxTorque` per second. A rope's drive is radial, towards a rest length of
//   `Target.Position.Magnitude()`, which is what a spring is.
//
// It is stateless per step except for the world anchor of a joint whose
// `Attachment1` is null, which is captured the first time the joint is seen.
//
// @tier L8 · shared

namespace engine::ecs {
	class Store;
}

namespace engine::physics {
	// Solves every enabled `scene::Constraint` for the current physics step,
	// writing the corrected velocities to `scene::Motion`. The delta is
	// `PhysicsStepSeconds(store)`.
	void SolveConstraintJoints(ecs::Store &store);
}
