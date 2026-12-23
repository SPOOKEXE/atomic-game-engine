#pragma once

// One world's saved state, cut up so it can cross a host link.
//
// A host sends its worlds' state to the driver now and then. When the host
// dies, the driver hands the last complete copy to whichever host takes the
// world next. A large world is larger than one link frame, and sending it all
// at once would hold up the tick traffic behind it, so it crosses in pieces.
//
// **The bytes are opaque here.** `Universe::SaveWorld` writes them and
// `Universe::LoadWorld` reads them.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::world {

	// The largest world state a link carries. It bounds what a broken length
	// can make the receiving end allocate.
	inline constexpr uint64_t MAXIMUM_CHECKPOINT_BYTES = 256u * 1024u * 1024u;

	// How much of one crosses in a single frame.
	//
	// Small enough that one piece a tick does not delay the tick traffic
	// queued behind it: a quarter of a megabyte is about 2 ms on a gigabit
	// link.
	inline constexpr size_t CHECKPOINT_PIECE_BYTES = 256u * 1024u;

	// A complete copy of one world.
	struct Checkpoint {
		// The world it is a copy of.
		core::Name World;

		// The world's tick when it was taken.
		uint64_t Tick = 0;

		// What `Universe::SaveWorld` wrote.
		std::vector<std::byte> State;

		// For a shard, the last entry of the driver's transfer log that is in it.
		uint64_t Applied = 0;
	};

	// One frame's worth of a checkpoint.
	struct CheckpointPiece {
		// The world it belongs to.
		core::Name World;

		// The tick the whole checkpoint was taken at.
		uint64_t Tick = 0;

		// The size of the whole checkpoint.
		uint64_t Total = 0;

		// Where these bytes go in it.
		uint64_t Offset = 0;

		// The bytes.
		std::vector<std::byte> Bytes;

		// `Checkpoint::Applied` of the whole one.
		uint64_t Applied = 0;
	};

	// Copies the next piece out of a checkpoint.
	//
	// @param checkpoint The whole.
	// @param offset     How much has already been taken.
	// @return The piece starting there. Its `Bytes` are empty past the end.
	CheckpointPiece CutCheckpoint(const Checkpoint &checkpoint, uint64_t offset);

	// Puts pieces back together, in the order they were cut.
	class CheckpointAssembly {
	  public:
		// Adds a piece.
		//
		// A piece at offset zero starts again, so a sender that gave up half
		// way costs nothing. Any other piece that does not follow on from the
		// last is dropped, and what was gathered with it.
		//
		// @param piece The piece.
		// @return `true` when it completed the checkpoint.
		bool Add(CheckpointPiece piece);

		// Hands over the completed checkpoint and starts empty.
		//
		// @return The checkpoint, or one with no world when none is complete.
		Checkpoint Take();

	  private:
		Checkpoint Gathered;
		uint64_t Total = 0;
	};
}
