#pragma once

// Ordering bodies and constraints for the block descent: which bodies are
// connected, and which of them may be solved side by side.
//
// A pure function of body order and constraint order, so a recording replays
// the same on any machine.
//
// @tier L8 · shared

#include "RigidBlocks.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace engine::physics {

	// The two bodies of one constraint.
	struct BlockEdge {
		uint32_t A = 0;
		uint32_t B = 0;
	};

	// Where everything ended up.
	struct BlockOrder {
		static constexpr uint32_t NONE = UINT32_MAX;

		// Each body's slot in `RigidBlocks`, and the body in each slot. Movable
		// constrained bodies come first.
		//@{
		std::vector<uint32_t> Slot;
		std::vector<uint32_t> Body;
		uint32_t MovableSlots = 0;
		//@}
		// The caller's constraints, in solve order.
		//@{
		std::vector<uint32_t> Contacts;
		std::vector<uint32_t> Joints;
		//@}
		// Each body's island, or `NONE` for one that is immovable or touches
		// nothing. Islands are numbered by their lowest body.
		std::vector<uint32_t> Island;

		// Scratch.
		//@{
		std::vector<uint32_t> Parent;
		std::vector<uint32_t> Degree;
		std::vector<uint32_t> Neighbours;
		std::vector<uint32_t> Colour;
		std::vector<uint32_t> Count;
		std::vector<uint32_t> Scratch;
		//@}
	};

	// Orders the problem and writes `blocks.Islands` and `blocks.Waves`.
	//
	// @param movable  One flag per body.
	// @param contacts Contact constraints, each with at least one movable body.
	// @param joints   Joint constraints, likewise.
	void OrderBlocks(
		std::span<const uint8_t> movable,
		std::span<const BlockEdge> contacts,
		std::span<const BlockEdge> joints,
		BlockOrder &order,
		RigidBlocks &blocks
	);

	// Fills `blocks.TouchStart` and `blocks.Touching`: each body slot's constraints,
	// by their places in `order.Contacts` and `order.Joints`.
	//
	// It reads the edges `OrderBlocks` was given and not `blocks.Contacts`, so it may
	// run while the contacts are still being written.
	void LinkBlocks(
		std::span<const BlockEdge> contacts,
		std::span<const BlockEdge> joints,
		const BlockOrder &order,
		RigidBlocks &blocks
	);
}
