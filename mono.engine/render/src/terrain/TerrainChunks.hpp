#pragma once

// Which chunks of a world's ground are shown, and the work that makes the next
// ones.
//
// A set of chunks is shown whole or not at all, because neighbours are meshed
// for each other's levels. When the eye has moved or somebody has dug, a task
// picks the next set, more tasks mesh the chunks nobody has yet, and when the
// device holds every one of them the sets change places in one frame. Chunks are
// kept by what they were made from, so a stroke of a brush makes the few chunks
// it touched and a step makes the few at the edges of their levels.
//
// Holds no device object: whoever draws takes the meshed chunks, places them and
// says so.

#include <engine/core/types/AABB.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainLevels.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// What the edits near each chunk come to, brought up to date from what changed.
	struct TerrainEditSums;

	// The share of a level's reach over which its vertices slide to the next
	// level's. A level starts to slide only after it has taken over.
	float TerrainMorphStart(float detail);

	// The place chunks are drawn from, in voxels from the world's zero: the eye, moved by
	// less than a hundredth of one onto a grid. A vertex on the border of two chunks is
	// added up from the corner of each. From here both sums are exact in 32 bits as far as
	// ground is drawn, so they are one place, and no pixel falls between the two.
	std::array<double, 3> TerrainAnchorOf(const std::array<double, 3> &eye, float voxelSize);

	// A chunk's row for `terrain-chunk.glsl`: its low corner from the anchor and the width
	// of its cells, in voxels.
	std::array<float, 4>
	TerrainChunkRow(const scene::TerrainChunkKey &key, const std::array<double, 3> &anchor);

	// The triangles of a chunk once it has slid to the level above: one vertex stands for
	// all that share a parent, and what that leaves without a width is left out. Borders
	// meet, since a neighbour's vertices share the same parents.
	std::vector<uint16_t> TerrainParentIndices(const scene::TerrainChunkSurface &surface);

	class TerrainChunks {
	  public:
		struct Chunk {
			scene::TerrainChunkKey Key;
			// Emptied once the device has them. `TerrainParentIndices` follow the chunk's own.
			scene::TerrainChunkSurface Surface;
			uint32_t Vertices = 0;
			uint32_t Indices = 0;
			uint32_t ParentIndices = 0;
			// Where the device put it.
			uint32_t FirstVertex = 0;
			uint32_t FirstIndex = 0;
			bool Meshed = false;
			bool Placed = false;
			// Sets that want it. With none it is let go.
			uint32_t Sets = 0;
		};

		// Ground and eye of a set.
		struct Request {
			scene::TerrainSnapshot Ground;
			// Metres from the world's zero.
			std::array<double, 3> Eye{};
			double Horizon = 4096.0;
			float Detail = 3.0f;
			// Nanoseconds of a frame that go to starting tasks, each of which may wake a
			// thread. A far horizon has some 12,000 places, most of them empty.
			uint64_t Starting = 1'000'000;
		};

		TerrainChunks();

		// Moves the work along. Call once a frame.
		void Update(const Request &request);

		// Chunks that are meshed and not yet on the device, nearest first.
		std::span<Chunk *const> Waiting() const {
			return Ready;
		}
		// Says the first `count` of them are there now, and shows the next set if
		// that was all it lacked.
		void Place(size_t count);

		// The set that is shown, nearest first, without the empty chunks.
		std::span<const Chunk *const> Shown() const {
			return Front ? std::span<const Chunk *const>(Front->Drawn) : std::span<const Chunk *const>();
		}
		// Another number for every set that was ever shown, of any world, or zero before
		// the first.
		uint64_t ShownSerial() const {
			return Front ? FrontSerial : 0;
		}
		// The detail that set was picked with.
		float ShownDetail() const {
			return Front ? Front->Detail : 1.0f;
		}
		// Chunks the device may forget. Emptied by the call.
		std::vector<Chunk> TakeDropped();

		// Whether the set shown is the one last asked for.
		bool Settled() const {
			return Current;
		}
		// Tasks that have not ended.
		size_t Working() const {
			return Scope.Outstanding();
		}

	  private:
		struct Wish {
			scene::TerrainChunkKey Key;
			scene::TerrainSurroundings Around;
			uint64_t Signature = 0;
			// Whether an edit is near it.
			bool Edited = false;
			// What it is held as, once its set got to it.
			Chunk *Held = nullptr;
		};
		// The chunks round one eye without the edits, nearest first and the ones above
		// each other together. A stroke keeps it.
		struct Layout {
			uint64_t Recipe = 0;
			std::array<double, 3> Eye{};
			double Horizon = 0.0;
			float Detail = 1.0f;
			std::array<double, 2> Heights{};
			std::vector<Wish> Wishes;
		};
		// The chunks round one eye. A set of a far horizon has thousands, so a frame
		// takes only some of each step.
		struct Set {
			std::shared_ptr<const scene::TerrainSnapshot> Ground;
			std::array<double, 3> Eye{};
			double Horizon = 0.0;
			float Detail = 1.0f;
			std::shared_ptr<const Layout> Places;
			// In the order of the layout.
			std::vector<Wish> Wishes;
			// How many of them are held, and how many of those are there to be drawn.
			size_t Started = 0, Checked = 0;
			std::vector<const Chunk *> Drawn;
		};
		struct Made {
			struct Mesh {
				uint64_t Signature = 0;
				scene::TerrainChunkSurface Surface;
				uint32_t Indices = 0;
			};
			std::vector<Mesh> Surfaces;
			uint64_t Recipe = 0;
			// Kept for the next edit there. Null where nobody has edited.
			std::shared_ptr<const scene::TerrainColumn> Heights;
		};
		// Level, X and Z.
		using Column = std::tuple<uint8_t, int32_t, int32_t>;

		static Column ColumnOf(const scene::TerrainChunkKey &key) {
			return {key.Level, key.X, key.Z};
		}
		static std::shared_ptr<const Layout> LayOut(const Set &set, const std::array<double, 2> &heights);
		static void PickChunks(Set &set, TerrainEditSums &edits);
		static bool SameGround(const Set &set, const Request &request);
		static bool Moved(const Set &set, const Request &request);
		bool Wants(const Set &set, const Request &request) const;
		void Plan(const Request &request, const std::array<double, 3> &eye);
		void MeshMissing(Set &set, uint64_t starting);
		void Collect();
		void ShowIfWhole();
		void Leave(std::optional<Set> &set);
		void LetGo();

		std::unordered_map<uint64_t, Chunk> Held;
		std::vector<Chunk *> Ready;
		std::vector<Chunk> Dropped;
		std::optional<Set> Front, Back;
		uint64_t FrontSerial = 0;
		// Wishes of sets that are over, whose chunks may be let go.
		std::vector<Wish> Leaving;
		// What the picking task was asked for, with no wishes yet.
		std::optional<Set> Asked;
		std::optional<parallel::Arrival<Set>> Picking;
		std::vector<parallel::Arrival<Made>> Meshing;
		// Shared with the picking tasks, of which one that was given up may still run.
		std::shared_ptr<TerrainEditSums> Edits;
		// The heights of columns somebody has edited, which are most of what meshing
		// them costs and which no edit changes.
		std::map<Column, std::shared_ptr<const scene::TerrainColumn>> Heights;
		uint64_t HeightsRecipe = 0;
		bool Current = false;
		// Last, so it ends its tasks before anything above goes.
		parallel::TaskScope Scope;
	};
}
