#pragma once

// The solver's retained arrays, one set per physics world. Cleared and refilled
// each step and never freed, so a steady scene stops allocating.
//
// @tier L8 · shared

#include "Assemblies.hpp"
#include "BodyTargets.hpp"
#include "Islands.hpp"
#include "JointRows.hpp"
#include "LiveWelds.hpp"
#include "OwnerIndex.hpp"
#include "RestingTouches.hpp"
#include "RigidBlocks.hpp"
#include "SolveOrder.hpp"
#include "StepUndo.hpp"

#include <engine/ecs/MembershipJournal.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Constraints.hpp>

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

	// What Workspace's assemblies were last found from. While all of it still
	// holds, finding them again would come to the same parts in the same places,
	// so a step keeps them.
	struct AssemblySource {
		bool Valid = false;
		// Whether the step counted its work, which is when the joint cap applies.
		bool Counted = false;
		uint64_t Store = 0;
		ecs::Entity Root;
		uint64_t LastAdmitted = 0;
		// The rows that carry a component the search asks for.
		ecs::RowStamp Rows;
		// The live welds and what each said, and the parts that are an assembly
		// by themselves.
		//@{
		std::vector<ecs::Entity> JointOwners;
		std::vector<scene::JointInstance> Joints;
		std::vector<ecs::Entity> WeldOwners;
		std::vector<scene::WeldConstraint> Welds;
		std::vector<ecs::Entity> Alone;
		//@}
		// Per row of `AssemblySet::Members`, whether its body was a dynamic one.
		std::vector<uint8_t> Dynamic;
		// The units the search was charged. A step that keeps the answer is charged
		// them too, so the budget never tells which of the two it was.
		uint64_t Work = 0;
	};

	struct RigidSolverState {
		RigidBlocks Blocks;
		BlockOrder Order;

		// Parts welded together, found at the start of the step.
		AssemblySet Assemblies;
		AssemblySource AssembledFrom;
		// The welds that hold something that can move.
		LiveWelds Welds;
		// The parts given a velocity since then, by id; see `SpreadVelocity`.
		std::vector<ecs::Entity> Launched;

		// Kinematic bodies on their way somewhere, by id.
		std::vector<BodyTarget> Targets;

		// Where the step under way found its bodies. See `StepUndo.hpp`.
		StepStart Began;

		// Where each body of `PhysicsWorld::Bodies` is, over `BodyOwners`.
		OwnerIndex BodyIndex;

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
		// Whether any body is in a set, so a world awake skips the looks for one.
		bool AnySleeping = false;
		// Per body, how long it has been at rest, seconds.
		std::vector<float> BodyRest;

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

		// The most bodies or contacts of any step lately, how many the arrays have
		// grown for, and the steps since that was compared. See
		// `PhysicsWorld::ReleaseSpare`.
		size_t BusyLately = 0;
		size_t GrownFor = 0;
		uint32_t SinceCompared = 0;

		// Calls `visit` with every array, for `MemoryStats` and `ReleaseSpare`.
		template <class State, class Visit> static void EachArray(State &state, Visit &&visit) {
			visit(state.Blocks.Velocities);
			visit(state.Blocks.Inertias);
			visit(state.Blocks.Kept);
			visit(state.Blocks.Struck);
			visit(state.Blocks.Contacts);
			visit(state.Blocks.Joints);
			visit(state.Blocks.TouchStart);
			visit(state.Blocks.Touching);
			visit(state.Blocks.Waves);
			visit(state.Blocks.Islands);
			visit(state.Blocks.Shapes);
			visit(state.Blocks.ClusterBodies);
			visit(state.Blocks.ClusterLinks);
			visit(state.Blocks.ClusterFills);
			visit(state.Blocks.Clusters);
			visit(state.Blocks.Clustered);
			visit(state.Blocks.ClusterWaves);
			visit(state.Blocks.Factored);
			visit(state.Blocks.Owns);
			visit(state.Blocks.Holds);
			visit(state.Blocks.Couplings);
			visit(state.Blocks.Rows);
			visit(state.Blocks.Answers);
			visit(state.Order.Slot);
			visit(state.Order.Body);
			visit(state.Order.Contacts);
			visit(state.Order.Joints);
			visit(state.Order.Island);
			visit(state.Order.Parent);
			visit(state.Order.Degree);
			visit(state.Order.Neighbours);
			visit(state.Order.Colour);
			visit(state.Order.Count);
			visit(state.Order.Scratch);
			visit(state.Assemblies.List);
			visit(state.Assemblies.Members);
			visit(state.AssembledFrom.JointOwners);
			visit(state.AssembledFrom.Joints);
			visit(state.AssembledFrom.WeldOwners);
			visit(state.AssembledFrom.Welds);
			visit(state.AssembledFrom.Alone);
			visit(state.AssembledFrom.Dynamic);
			visit(state.Launched);
			visit(state.Targets);
			visit(state.Began.Bodies);
			visit(state.BodyIndex.Slots);
			visit(state.Lead);
			visit(state.Movable);
			visit(state.Spent);
			visit(state.Bends);
			visit(state.Across);
			visit(state.Start);
			visit(state.Solid);
			visit(state.ContactEdges);
			visit(state.Joints);
			visit(state.JointActive);
			visit(state.Packs);
			visit(state.PackEdges);
			visit(state.PackJoint);
			visit(state.Jointed);
			visit(state.Records);
			visit(state.RecordsNext);
			visit(state.Breaks);
			visit(state.Sleep.Merged);
			visit(state.Sleep.Delta);
			visit(state.Sleep.Waking);
			visit(state.Sleep.BodiesOf);
			visit(state.Sleep.ContactsOf);
			visit(state.Sleep.Bodies);
			visit(state.Sleep.NextBody);
			visit(state.Sleep.VacantBodies);
			visit(state.Sleep.Contacts);
			visit(state.Sleep.Points);
			visit(state.Roused);
			visit(state.Sleeping);
			visit(state.Held);
			visit(state.BodyRest);
			visit(state.IslandRest);
			visit(state.IslandGroup);
			visit(state.ImpulseStart);
		}
	};
}
