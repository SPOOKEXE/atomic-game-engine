#pragma once

// The solver's retained arrays, one set per physics world. Cleared and refilled
// each step and never freed, so a steady scene stops allocating.
//
// @tier L8 · shared

#include "Assemblies.hpp"
#include "BodyTargets.hpp"
#include "Islands.hpp"
#include "JointRows.hpp"
#include "RestingTouches.hpp"
#include "RigidBlocks.hpp"
#include "SolveOrder.hpp"

#include <engine/physics/Contacts.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/physics/PhysicsWorld.hpp>

#include <cstdint>
#include <vector>

namespace engine::physics {

	// A body joints hold to others, by id, and the least body of those it is held
	// to, directly or through them. A welded one stands under its root.
	struct JointedBody {
		ecs::Entity Body;
		ecs::Entity Set;
	};

	// The body a part is solved as: its assembly's root, or itself.
	inline ecs::Entity LeadOf(const PhysicsWorld &world, ecs::Entity part) {
		const ecs::Entity root = world.RigidAssemblyRoot(part);
		return root == ecs::NULL_ENTITY ? part : root;
	}

	struct RigidSolverState {
		RigidBlocks Blocks;
		BlockOrder Order;

		// Parts welded together, found at the start of the step.
		AssemblySet Assemblies;
		// The parts given a velocity since then, by id; see `SpreadVelocity`.
		std::vector<ecs::Entity> Launched;

		// Kinematic bodies on their way somewhere, by id.
		std::vector<BodyTarget> Targets;

		// Per body of `PhysicsWorld::Bodies`.
		//@{
		// The body each one is solved as: its assembly's root, or itself.
		std::vector<uint32_t> Lead;
		std::vector<uint8_t> Movable;
		// The share of the step each body's velocity carried it for before this
		// pose: one, or zero for one the sweep stopped or this step woke, or the
		// rest of the step after its last impact for a continuous one.
		std::vector<float> Spent;
		// `PlacedBody::Bend` of each body, or `StoppedBody::Normal` of one the
		// solve moves across it; empty when neither happened this step.
		std::vector<core::Vector3> Bends;
		// The share of the step each body was carried across its bend: one, or
		// for one a hit stopped, the share before the hit.
		std::vector<float> Across;
		// Where the body starts the descent.
		std::vector<core::Vector3> Start;
		//@}

		// The manifolds that reach the solver, and their bodies.
		//@{
		std::vector<uint32_t> Solid;
		std::vector<BlockEdge> ContactEdges;
		//@}

		// The constraints this step found, which of them are solved, and their
		// blocks with the joint each came from.
		//@{
		std::vector<ActiveJoint> Joints;
		std::vector<uint8_t> JointActive;
		std::vector<JointBlock> Packs;
		std::vector<BlockEdge> PackEdges;
		std::vector<uint32_t> PackJoint;
		//@}
		// The movable bodies enabled joints connect this step, by id.
		std::vector<JointedBody> Jointed;
		// Each joint's impulses from the last step, in entity order.
		//@{
		std::vector<JointRecord> Records;
		std::vector<JointRecord> RecordsNext;
		//@}

		// The joints that broke on world tick `BreakTick`, and how many of them
		// have been switched off.
		//@{
		std::vector<JointBreak> Breaks;
		uint64_t BreakTick = 0;
		size_t BreaksApplied = 0;
		//@}

		// Bodies asleep together, and those of them this step woke halfway, which
		// stand where they slept until the next one.
		//@{
		SleepGroups Sleep;
		std::vector<ecs::Entity> Roused;
		//@}
		// The touching pairs of which neither part moves.
		RestingTouches Rest;
		// Per body, the set it is asleep in, and its velocity once last step's
		// constraints have held it again.
		//@{
		std::vector<uint32_t> Sleeping;
		std::vector<core::Vector3> Held;
		//@}

		// Per island, the least time any body of it has been at rest, seconds, and
		// the set it falls asleep as.
		//@{
		std::vector<float> IslandRest;
		std::vector<uint32_t> IslandGroup;
		//@}

		// Where each manifold's entries begin in the next impulse cache.
		std::vector<uint32_t> ImpulseStart;

		// The last solve's step, which turns its impulses into this step's when
		// the rate changes.
		float LastDelta = 0.0f;

		// Calls `visit` with every array, for `MemoryStats`.
		template <class Visit> void EachArray(Visit &&visit) const {
			visit(Blocks.Velocities);
			visit(Blocks.Inertias);
			visit(Blocks.Kept);
			visit(Blocks.Struck);
			visit(Blocks.Contacts);
			visit(Blocks.Joints);
			visit(Blocks.TouchStart);
			visit(Blocks.Touching);
			visit(Blocks.Waves);
			visit(Blocks.Islands);
			visit(Blocks.Shapes);
			visit(Blocks.ClusterBodies);
			visit(Blocks.ClusterLinks);
			visit(Blocks.ClusterFills);
			visit(Blocks.Clusters);
			visit(Blocks.Clustered);
			visit(Blocks.ClusterWaves);
			visit(Blocks.Factored);
			visit(Blocks.Owns);
			visit(Blocks.Holds);
			visit(Blocks.Couplings);
			visit(Blocks.Rows);
			visit(Order.Slot);
			visit(Order.Body);
			visit(Order.Contacts);
			visit(Order.Joints);
			visit(Order.Island);
			visit(Order.Parent);
			visit(Order.Degree);
			visit(Order.Neighbours);
			visit(Order.Colour);
			visit(Order.Count);
			visit(Order.Scratch);
			visit(Assemblies.List);
			visit(Assemblies.Members);
			visit(Launched);
			visit(Targets);
			visit(Lead);
			visit(Movable);
			visit(Spent);
			visit(Bends);
			visit(Across);
			visit(Start);
			visit(Solid);
			visit(ContactEdges);
			visit(Joints);
			visit(JointActive);
			visit(Packs);
			visit(PackEdges);
			visit(PackJoint);
			visit(Jointed);
			visit(Records);
			visit(RecordsNext);
			visit(Breaks);
			visit(Sleep.Merged);
			visit(Sleep.Delta);
			visit(Sleep.Waking);
			visit(Sleep.BodiesOf);
			visit(Sleep.ContactsOf);
			visit(Sleep.Bodies);
			visit(Sleep.NextBody);
			visit(Sleep.VacantBodies);
			visit(Sleep.Contacts);
			visit(Sleep.Points);
			visit(Roused);
			visit(Sleeping);
			visit(Held);
			visit(IslandRest);
			visit(IslandGroup);
			visit(ImpulseStart);
		}
	};
}
