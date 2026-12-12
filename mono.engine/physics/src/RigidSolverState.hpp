#pragma once

// The solver's retained arrays, one set per physics world. Cleared and refilled
// each step and never freed, so a steady scene stops allocating.
//
// @tier L8 · shared

#include "RigidBlocks.hpp"
#include "SolveOrder.hpp"

#include <engine/physics/Contacts.hpp>

#include <cstdint>
#include <vector>

namespace engine::physics {

	struct RigidSolverState {
		RigidBlocks Blocks;
		BlockOrder Order;

		// Per body of `PhysicsWorld::Bodies`.
		//@{
		std::vector<uint8_t> Movable;
		// Stopped short by the continuous sweep this step, so its pose is the
		// point of impact rather than the end of its motion.
		std::vector<uint8_t> Stopped;
		// Where the body starts the descent.
		std::vector<core::Vector3> Start;
		//@}

		// The manifolds that reach the solver, and their bodies.
		//@{
		std::vector<uint32_t> Solid;
		std::vector<BlockEdge> ContactEdges;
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
			visit(Movable);
			visit(Stopped);
			visit(Start);
			visit(Solid);
			visit(ContactEdges);
			visit(ImpulseStart);
		}
	};
}
