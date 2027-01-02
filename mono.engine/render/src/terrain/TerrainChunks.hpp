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
// The chunks themselves are in a pool that several views and worlds may share. Play in
// Studio shows the server's ground and a player's, which are the same: whoever comes second
// finds the chunks meshed and on the device.
//
// Holds no device object: whoever draws takes the meshed chunks, places them and
// says so.

#include <engine/core/types/AABB.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainLevels.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// The material of a vertex whose ground was dug or heaped up and not painted: it looks as it grew, and
	// nothing stands on it.
	inline constexpr uint8_t TERRAIN_MOVED = scene::TERRAIN_NATURAL - 1;

	// Finds those vertices of a chunk of round ground.
	//
	// @threadsafe
	void TellMovedGround(
		const scene::TerrainField &field,
		const scene::TerrainChunkKey &key,
		scene::TerrainChunkSurface &surface
	);

	// What the edits near each chunk come to, brought up to date from what changed.
	struct TerrainEditSums;

	// The share of a level's reach over which its vertices slide to the next
	// level's. A level starts to slide only after it has taken over.
	float TerrainMorphStart(float detail);

	// The place chunks are drawn from, in voxels from the world's zero: the eye, moved by
	// less than a hundredth of one onto a grid. A vertex on the border of two chunks is
	// added up from the corner of each. From here both sums are exact in 32 bits as far as
	// ground is drawn, so they are one place, and no pixel falls between the two.
	//
	// @param step From `TerrainAnchorStep`.
	std::array<double, 3>
	TerrainAnchorOf(const std::array<double, 3> &eye, float voxelSize, double step = 1.0 / 64.0);

	// Voxels between the places an anchor may have. An eye high over a planet sees ground some
	// thousands of kilometres away, and the grid is as much coarser as no ground is near it: a
	// 65,000th of that way, far under a pixel.
	//
	// @param clearance Metres round the eye without ground. Zero on flat ground.
	double TerrainAnchorStep(double clearance, float voxelSize);

	// What the rows of a set are counted from: the whole voxel below its anchor, or 64 steps of
	// a coarser one. An eye that moves on leaves the rows as they are and only changes
	// `TerrainShiftOf`.
	std::array<double, 3> TerrainBaseOf(const std::array<double, 3> &anchor, double step = 1.0 / 64.0);

	// A chunk's row for `terrain-chunk.glsl`: its low corner from `base` and the width of its
	// cells, in voxels. Whole numbers, which 32 bits hold as far as ground is drawn.
	std::array<float, 4>
	TerrainChunkRow(const scene::TerrainChunkKey &key, const std::array<double, 3> &base);

	// What the device adds to the corner in each row to have it from the anchor. The sum is the
	// same number as if the row were counted from the anchor.
	std::array<float, 3>
	TerrainShiftOf(const std::array<double, 3> &base, const std::array<double, 3> &anchor);

	// The triangles of a chunk once it has slid to the level above: one vertex stands for
	// all that share a parent, and what that leaves without a width is left out. Borders
	// meet, since a neighbour's vertices share the same parents.
	std::vector<uint16_t> TerrainParentIndices(const scene::TerrainChunkSurface &surface);

	// The chunks some views hold between them, each by a hash of all it is made from: the
	// ground's recipe, its place, the levels round it and the edits near it.
	class TerrainChunkPool {
	  public:
		struct Chunk {
			scene::TerrainChunkKey Key;
			// Emptied once the device has them. `TerrainParentIndices` follow the chunk's own.
			scene::TerrainChunkSurface Surface;
			uint32_t Vertices = 0;
			uint32_t Indices = 0;
			uint32_t ParentIndices = 0;
			// Where the device put it: which of its blocks, and from where on in that one.
			uint32_t Block = 0;
			uint32_t FirstVertex = 0;
			uint32_t FirstIndex = 0;
			// The layers somebody painted on it, a bit for each.
			uint32_t Painted = 0;
			bool Meshed = false;
			bool Placed = false;
			// `TerrainGrowth::May` for it, and by the woods of which `Signature`. Whoever draws asks, once.
			//@{
			mutable bool Grows = true;
			mutable uint64_t GrowsOf = 0;
			//@}
			// Sets that want it. With none it is let go.
			uint32_t Sets = 0;
			// Tells the task that is to mesh it when nobody wants it any more.
			std::shared_ptr<std::atomic<bool>> Unwanted;
		};
		// A chunk some set wants.
		struct Wish {
			scene::TerrainChunkKey Key;
			scene::TerrainSurroundings Around;
			uint64_t Signature = 0;
			// Whether an edit is near it.
			bool Edited = false;
			// Whether the ground turned out not to pass through it, which its set knows once shown.
			bool Empty = false;
			// What it is held as, once its set got to it.
			Chunk *Held = nullptr;
		};

		TerrainChunkPool();

		// Takes in finished meshes and lets go of what ended views held. `TerrainChunks::Update`
		// does it too; call it where no view may be left to.
		void Tend();

		// Chunks that are meshed and not yet on the device, in the order they were asked for.
		std::span<Chunk *const> Waiting() const {
			return Ready;
		}
		// Says the first `count` of them are there now.
		void Place(size_t count);
		// Chunks the device may forget. Emptied by the call.
		std::vector<Chunk> TakeDropped();

		// Whether it holds no chunk, nor any the device was not told to forget.
		bool Empty() const {
			return Held.empty() && Dropped.empty();
		}
		// Tasks that have not ended.
		size_t Working() const {
			return Scope.Outstanding();
		}

	  private:
		friend class TerrainChunks;

		// Level, X and Z, and zero. Of round ground, which has no columns, the chunk that
		// eight lie in, with its Y.
		using Column = std::tuple<uint8_t, int32_t, int32_t, int32_t>;
		struct Made {
			struct Mesh {
				uint64_t Signature = 0;
				std::shared_ptr<std::atomic<bool>> Unwanted;
				scene::TerrainChunkSurface Surface;
				uint32_t Indices = 0;
				uint32_t Painted = 0;
			};
			std::vector<Mesh> Surfaces;
			uint64_t Recipe = 0;
			// Kept for the next edit there. Null where nobody has edited.
			std::shared_ptr<const scene::TerrainColumn> Heights;
		};

		static Column ColumnOf(const scene::TerrainChunkKey &key, bool round) {
			return round ? Column{key.Level, key.X >> 1, key.Z >> 1, key.Y >> 1}
						 : Column{key.Level, key.X, key.Z, 0};
		}
		// Holds a chunk for one more set.
		//
		// @return Whether it has to be meshed, which is then the caller's to start.
		bool Hold(Wish &wish);
		// Meshes chunks of one column in one task.
		//
		// @param meshing Counts the task until it ends.
		void Mesh(
			std::shared_ptr<const scene::TerrainSnapshot> ground,
			std::vector<Wish> wishes,
			std::shared_ptr<std::atomic<size_t>> meshing
		);
		// Ends one set's hold of a chunk.
		void Drop(const Wish &wish);
		// Ends the holds of `wishes` from the back, for a share of the frame.
		void DropSome(std::vector<Wish> &wishes);
		void Collect();

		std::unordered_map<uint64_t, Chunk> Held;
		std::vector<Chunk *> Ready;
		std::vector<Chunk> Dropped;
		// Holds of views that ended, not yet given up.
		std::vector<Wish> Orphans;
		std::vector<parallel::Arrival<Made>> Meshing;
		// The heights of columns somebody has edited, by the recipe of the ground, which are
		// most of what meshing them costs and which no edit changes.
		std::map<std::pair<uint64_t, Column>, std::shared_ptr<const scene::TerrainColumn>> Heights;
		// Last, so it ends its tasks before anything above goes.
		parallel::TaskScope Scope;
	};

	class TerrainChunks {
	  public:
		using Chunk = TerrainChunkPool::Chunk;

		// Ground and eye of a set.
		struct Request {
			scene::TerrainSnapshot Ground;
			// Metres from the world's zero.
			std::array<double, 3> Eye{};
			// Metres. Round ground ends at its own, so one who wants all of it says so.
			double Horizon = 4096.0;
			float Detail = 3.0f;
			// Nanoseconds of a frame that go to starting tasks, each of which may wake a
			// thread. A far horizon has some 12,000 places, most of them empty.
			uint64_t Starting = 1'000'000;
			// The time in nanoseconds, or zero to ask the clock. How fast the eye goes and how long
			// ground takes to come are told by it, so a test whose frames last as long as they last
			// counts its own. The same for each call of one frame.
			uint64_t Now = 0;
		};

		// With a pool of its own.
		TerrainChunks();
		// @param pool Outlives this, or the call of `Retire`.
		explicit TerrainChunks(TerrainChunkPool &pool);

		// Moves the work along. Call once a frame.
		void Update(const Request &request);

		// Shows what another view of the same pool shows, when that is made for this place and what is
		// shown here is not: an eye that is put where a small camera looked before sees ground at once.
		// Costs little when there is no need. Call before `Update` of the same frame.
		//
		// @return Whether it did.
		bool TakeOver(const TerrainChunks &other, const Request &request);

		// Gives up every hold on the pool, and shows nothing from then on. What is left has to
		// wait for a task and may be destroyed on any thread.
		void Retire();

		// `TerrainChunkPool::Waiting`, nearest first when no other view shares the pool.
		std::span<Chunk *const> Waiting() const {
			return Pool->Waiting();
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
		// The detail its vertices are to slide by.
		float SlideDetail() const {
			return Sliding ? Asks : ShownDetail();
		}
		// The share of that which each level has. Under 1 on round ground, where the finer chunks
		// for where the eye is by now are late. It goes up and down slowly, and two sets that are
		// drawn with one share look the same where both can show it, so a set takes over unseen.
		const std::array<float, scene::TERRAIN_LEVELS> &Slides() const {
			return Shares;
		}
		// Chunks the device may forget. Emptied by the call.
		std::vector<Chunk> TakeDropped() {
			return Pool->TakeDropped();
		}

		// Where round ground is shown coarser than the eye asks for: by how many levels at
		// worst, and for how many milliseconds it has been.
		struct Lag {
			uint32_t Levels = 0;
			double Milliseconds = 0.0;
		};
		Lag Behind() const {
			return Late;
		}

		// Chunks the next set still lacks, one at least while there is nothing to show. None
		// while it is being picked, which is a matter of milliseconds.
		size_t Coming() const {
			return Back ? Back->Fresh.size() - Back->Checked : Front ? 0 : 1;
		}
		// Metres round the eye within which the set shown is as fine as it was asked for: zero for a
		// coarse one, and `ALL_FINE` for one that is fine all over.
		static constexpr double ALL_FINE = 1.0e9;
		double FineWithin() const {
			return Fine;
		}
		// How often the eye has come to a place it did not fly to, the first one among them.
		uint32_t Landings() const {
			return Landed;
		}
		// Whether the set shown is the one last asked for.
		bool Settled() const {
			return Current;
		}
		// Tasks that have not ended, those of the pool among them.
		size_t Working() const {
			return Scope.Outstanding() + Pool->Working();
		}

	  private:
		using Wish = TerrainChunkPool::Wish;
		// The chunks round one eye without the edits, nearest first and the ones above
		// each other together. A stroke keeps it.
		struct Layout {
			uint64_t Recipe = 0;
			std::array<double, 3> Eye{};
			double Horizon = 0.0;
			float Detail = 1.0f;
			uint8_t Finest = 0;
			double Near = 0.0;
			std::array<double, 2> Heights{};
			// `TerrainEditSums::Places` of round ground, where edits say which chunks there are.
			uint64_t Edits = 0;
			std::vector<Wish> Wishes;
		};
		// The chunks round one eye. A far horizon has thousands of places and a step of the eye
		// changes some dozens, so the task that picks a set also says what differs from the one
		// that is shown, and a frame looks at nothing else. The next set takes over the holds of
		// that one instead of holding everything a second time.
		struct Set {
			std::shared_ptr<const scene::TerrainSnapshot> Ground;
			std::array<double, 3> Eye{};
			double Horizon = 0.0;
			float Detail = 1.0f;
			// `TerrainReach::Finest` and `Near`.
			uint8_t Finest = 0;
			double Near = 0.0;
			std::shared_ptr<const Layout> Places;
			// In the order of the layout. No longer written to once the set is shown, as the task
			// that picks the next one reads it.
			std::shared_ptr<std::vector<Wish>> Wishes;
			// The wishes of the set that is shown, for the picking task.
			std::shared_ptr<const std::vector<Wish>> Before;
			// Which of `Wishes` are not in `Before`, and which of `Before` are not in `Wishes`.
			std::vector<uint32_t> Fresh, Gone;
			// How many of `Fresh` are held, and how many of those are there to be drawn.
			size_t Started = 0, Checked = 0;
			// Its tasks that have not ended.
			std::shared_ptr<std::atomic<size_t>> Meshing = std::make_shared<std::atomic<size_t>>(0);
			std::vector<const Chunk *> Drawn;
			// Of round ground, where those are.
			std::vector<scene::TerrainChunkKey> Keys;
		};
		// @param edits Up to date and locked.
		static std::shared_ptr<const Layout>
		LayOut(const Set &set, const std::array<double, 2> &heights, const TerrainEditSums &edits);
		static void PickChunks(Set &set, TerrainEditSums &edits);
		// Fills `Fresh` and `Gone`, and hands on what the other wishes are held as.
		//
		// @param samePlaces Whether both sets have the same layout.
		static void Compare(Set &set, bool samePlaces);
		static bool SameGround(const Set &set, const Request &request);
		static bool Moved(const Set &set, const Request &request);
		// Whether a set lacks some of the detail that is asked for, near by or far off.
		static bool Rough(const Set &set, const Request &request) {
			return set.Detail != request.Detail || set.Near > 0.0;
		}
		bool Wants(const Set &set, const Request &request) const;
		void Plan(const Request &request, const std::array<double, 3> &eye);
		void MeshMissing(Set &set, uint64_t starting);
		void ShowIfWhole();
		void Measure(const Request &request);
		// Whether the body of round ground that the eye is nearest to was not there yet, or another
		// one, when what is shown was made. A planet waits for its map, and its moon does not.
		bool Strange(const Request &request) const;
		// Whether what is shown was made for so far away that it is next to nothing at `eye`, or
		// without the ground there.
		bool Elsewhere(const Request &request, const std::array<double, 3> &eye) const;
		// Moves `Shares` on towards what the set shown and the one under way can both show.
		//
		// @return Whether the eye was put to another place in this frame, which nothing was made for.
		bool Glide(const Request &request);
		// Where the eye will be about when a set asked for now is shown.
		std::array<double, 3> Ahead(const Request &request) const;
		// The finest level worth making chunks of for an eye that goes as it does.
		uint8_t FinestFor(const Request &request) const;
		void Leave(std::optional<Set> &set);
		void LetGo();

		std::unique_ptr<TerrainChunkPool> Own;
		TerrainChunkPool *Pool;
		std::optional<Set> Front, Back;
		uint64_t FrontSerial = 0;
		// Wishes of sets that are over, whose chunks may be let go.
		std::vector<Wish> Leaving;
		// What the picking task was asked for, with no wishes yet.
		std::optional<Set> Asked;
		std::optional<parallel::Arrival<Set>> Picking;
		// Shared with the picking tasks, of which one that was given up may still run.
		std::shared_ptr<TerrainEditSums> Edits;
		bool Current = false;
		Lag Late;
		// When the set shown began to be too coarse, or zero.
		uint64_t LateSince = 0;
		// The most levels since then.
		uint64_t LateMost = 0;
		// `Slides`, times `Asks`, the detail last asked for. Not in use on flat ground, where all of
		// `Shares` are 1.
		bool Sliding = false;
		float Asks = 1.0f;
		double Fine = 0.0;
		std::array<float, scene::TERRAIN_LEVELS> Shares = [] {
			std::array<float, scene::TERRAIN_LEVELS> all;
			all.fill(1.0f);
			return all;
		}();
		// `TerrainDetailsShown` of the set shown, and what it was asked for.
		struct {
			uint64_t Set = 0;
			std::array<double, 3> Eye{};
			float VoxelSize = 0.0f;
			std::array<float, scene::TERRAIN_LEVELS> Details{};
		} Reached;
		// Whether all of the detail asked for has been shown since the eye came here. Until then
		// each set is shown as it is, as soon as it is there.
		bool Arrived = false;
		// The eye of the last frame, when that was, and how it goes, in metres a second.
		std::array<double, 3> LastEye{}, Going{};
		uint64_t LastAt = 0;
		// Of the last `Update`.
		uint64_t Now = 0;
		uint32_t Landed = 1;
		// When the eye last went anywhere, and whether it has stood on round ground for some time.
		// Then the set for just that place is shown, whichever way the eye came.
		uint64_t MovedAt = 0;
		bool Stands = false;
		// When the set under way was asked for, and the seconds the last ones took.
		uint64_t AskedAt = 0;
		double Takes = 0.0;
		// Last, so it ends its tasks before anything above goes.
		parallel::TaskScope Scope;
	};

	// For each level, the most detail its vertices may slide by when a set of chunks is seen from
	// a place: with more, a coarser chunk than that would have to be cut. No more than `most`.
	//
	// @param eye Metres from the world's zero.
	std::array<float, scene::TERRAIN_LEVELS> TerrainDetailsShown(
		std::span<const scene::TerrainChunkKey> chunks,
		const std::array<double, 3> &eye,
		float voxelSize,
		float most
	);
}
