#pragma once

// Where the meshes of ground chunks lie on the device: blocks of a moderate size, each with
// room for vertices and for indices.
//
// One buffer for everything has to be copied into a larger one to grow, holds both for a
// while and never shrinks again. A block is opened when no other has room and closed when
// the last chunk in it has gone, and nothing is ever copied. A chunk lies in one block whole,
// so a block is drawn with one call.
//
// Holds no device object: `TerrainDevice` makes the buffers of a block.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace engine::render {
	class TerrainBlocks {
	  public:
		// Of a chunk, of a block, or of all of them.
		struct Room {
			uint32_t Vertices = 0;
			uint32_t Indices = 0;

			bool operator==(const Room &) const = default;
		};
		struct Place {
			uint32_t Block = 0;
			uint32_t FirstVertex = 0;
			uint32_t FirstIndex = 0;
		};
		struct Limits {
			// A new block is as large as all the others together, between these two.
			Room Smallest, Largest;
			// Of all blocks.
			Room All;
		};

		explicit TerrainBlocks(const Limits &limits) : Bounds(limits) {}

		// Room for a chunk, in the first block that has it, or in a new one. The first, so that
		// the later ones run empty.
		//
		// @return Nothing when the limit is reached.
		std::optional<Place> Take(const Room &chunk);
		void Give(const Place &place, const Room &chunk);

		// Closes blocks nothing is in, but for one that stays for what comes next.
		//
		// @param all Whether that one goes too.
		// @return Which were closed.
		std::vector<uint32_t> CloseEmpty(bool all);

		// One more than the highest number of a block. A closed one's is used again.
		size_t Count() const {
			return Blocks.size();
		}
		// Nothing for a closed one.
		Room SizeOf(size_t block) const {
			return Blocks[block].Size;
		}
		Room Size() const {
			return Open;
		}

	  private:
		// Free runs by where they start. No two touch.
		using Runs = std::map<uint32_t, uint32_t>;
		struct Block {
			Room Size;
			Runs Vertices, Indices;
			uint32_t Chunks = 0;
		};
		static bool TakeRun(Runs &runs, uint32_t count, uint32_t &first);
		static void GiveRun(Runs &runs, uint32_t first, uint32_t count);
		static bool TakeIn(Block &block, const Room &chunk, Place &place);

		Limits Bounds;
		Room Open;
		std::vector<Block> Blocks;
	};
}
