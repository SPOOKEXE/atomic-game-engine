#pragma once

// What of a world's ground was edited: an index over its `TerrainRegion`s and `TerrainPack`s,
// kept in step with them, and what is made from it.
//
// A change costs what it touches. The world's journals say which instances changed, so nothing
// here walks all of them but in a world that was just loaded.
//
// Everything in it can be made again from the world, so nothing of it is saved.
//
// @tier L7 · shared

#include "TerrainRegions.hpp"
#include "TerrainStreaming.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene::detail {
	class LargeEdit;

	// Has the large edits that reach into a box land now, for whoever reads or changes the ground
	// there.
	void LandEditsIn(ecs::Store &store, const std::array<double, 3> &low, const std::array<double, 3> &high);

	struct RegionKeyHash {
		size_t operator()(const TerrainRegionKey &key) const {
			const uint64_t across = uint64_t(uint32_t(key.X)) << 32 | uint32_t(key.Y);
			return size_t(TerrainMix(across, uint64_t(uint32_t(key.Z)) << 1 | uint64_t(key.Matter)));
		}
	};

	// Sorts a list and drops what is in it twice.
	template <class T> void SortOnce(std::vector<T> &list) {
		std::ranges::sort(list);
		const auto twice = std::ranges::unique(list);
		list.erase(twice.begin(), twice.end());
	}

	// The patches of a world in cubes that hold eight smaller ones each, so that whoever asks
	// what is near reads what is near and not all there is.
	//
	// It knows how much was edited where. Edits that would cover the floor of a cube count as one
	// thing its size, and those for a quarter of it as one half its size: then they are seen from
	// as far as such a thing is.
	class PatchTree {
	  public:
		static constexpr uint32_t NONE = 0xFFFFFFFFu;

		// Adds a patch, or gives the one there. `fresh` says which.
		uint32_t Join(const PatchKey &key, bool &fresh);
		// Takes out a patch without regions. Its number is given to another one later.
		void Leave(uint32_t patch);
		uint32_t Find(const PatchKey &key) const;
		const PatchKey &KeyOf(uint32_t patch) const {
			return Nodes[size_t(Leaves[patch])].At;
		}

		// Adds to or takes from the regions of a patch.
		//
		// @return Whether a cube of several patches now counts as another size.
		bool Count(uint32_t patch, int32_t regions);

		// How near a place is to a patch for its size: one is where it is seen from no more.
		//
		// @param place Voxels from the world's zero.
		// @param seen  Voxels from which one voxel is seen: `TerrainEditSeenFrom` of one.
		double Nearness(uint32_t patch, const std::array<double, 3> &place, double seen) const;
		// Voxels from a place to a patch, whatever its size.
		double Away(uint32_t patch, const std::array<double, 3> &place) const {
			return Distance(Nodes[size_t(Leaves[patch])], place);
		}

		// Calls `visit(patch, nearness, away)` for every patch of less than `most`, with the
		// voxels to it.
		//
		// @return How many cubes it looked at.
		template <class Visit>
		size_t EachNear(const std::array<double, 3> &place, double seen, double most, Visit &&visit) const {
			size_t looked = 0;
			// Eight wait at each level at the most, and only one of them is opened at a time.
			std::array<Waiting, size_t(LEVELS) * 8> waiting;
			for (const auto &[key, root] : Roots) {
				size_t count = 0;
				waiting[count++] = {root, NEVER};
				while (count != 0) {
					const Waiting next = waiting[--count];
					const Node &node = Nodes[size_t(next.Node)];
					++looked;
					const double away = Distance(node, place);
					double best = next.Best;
					if (node.Size != 0) best = std::min(best, away / (seen * node.Size));
					if (best >= most && away >= most * seen * node.Highest) continue;
					if (node.Level == 0) {
						if (best < most) visit(node.Patch, best, away);
						continue;
					}
					for (const int32_t child : node.Child)
						if (child >= 0) waiting[count++] = {child, best};
				}
			}
			return looked;
		}
		// Calls `visit(patch)` for every patch that reaches into a box of voxels.
		template <class Visit>
		void
		EachIn(const std::array<double, 3> &low, const std::array<double, 3> &high, Visit &&visit) const {
			std::array<int32_t, size_t(LEVELS) * 8> waiting;
			for (const auto &[key, root] : Roots) {
				size_t count = 0;
				waiting[count++] = root;
				while (count != 0) {
					const Node &node = Nodes[size_t(waiting[--count])];
					const double side = SideOf(node.Level);
					bool apart = false;
					for (size_t axis = 0; axis < 3; ++axis)
						apart |= node.At[axis] * side > high[axis] || (node.At[axis] + 1) * side < low[axis];
					if (apart) continue;
					if (node.Level == 0) {
						visit(node.Patch);
						continue;
					}
					for (const int32_t child : node.Child)
						if (child >= 0) waiting[count++] = child;
				}
			}
		}

		// One past the highest number there is.
		size_t Numbers() const {
			return Leaves.size();
		}

	  private:
		// The widest cube is half a million voxels.
		static constexpr int32_t LEVELS = 13;
		static constexpr double NEVER = 1.0e300;

		struct Node {
			// In cubes of its size.
			PatchKey At{};
			int32_t Level = 0;
			int32_t Parent = -1;
			std::array<int32_t, 8> Child{-1, -1, -1, -1, -1, -1, -1, -1};
			uint32_t Patch = NONE;
			uint32_t Regions = 0;
			// Voxels across the thing its edits are, zero for scattered ones, and the most of
			// that in it.
			uint32_t Size = 0;
			uint32_t Highest = 0;
		};
		struct Waiting {
			int32_t Node = 0;
			double Best = 0.0;
		};

		static double SideOf(int32_t level) {
			return double((int64_t(TERRAIN_PATCH) * TERRAIN_REGION * TERRAIN_BRICK) << level);
		}
		static uint32_t SizeOf(int32_t level, uint32_t regions);
		static double Distance(const Node &node, const std::array<double, 3> &place);
		int32_t Make(const PatchKey &at, int32_t level, int32_t parent);

		std::vector<Node> Nodes;
		std::vector<int32_t> FreeNodes;
		// By number, the node of a patch.
		std::vector<int32_t> Leaves;
		std::vector<uint32_t> FreePatches;
		std::map<PatchKey, int32_t> Roots;
	};

	class EditedGround {
	  public:
		static constexpr uint32_t NONE = PatchTree::NONE;

		struct Region {
			TerrainRegionKey Place;
			uint64_t Key = 0;
			uint32_t Patch = NONE;
			uint32_t Bricks = 0;
		};
		struct Patch {
			// The regions of it that stand in the world, by entity.
			std::vector<uint64_t> Standing;
			uint32_t Bricks = 0;
			// Its pack, or null.
			ecs::Entity Pack;
			// Others at the same place, as only a damaged or a forged file has them. They come out
			// one after the other.
			uint32_t MorePacks = 0;
			uint32_t PackedBricks = 0;
			// The change that made it, for whoever knows patches by their numbers.
			uint64_t Born = 0;
			// The call of the pager that last found somebody near.
			uint64_t Wanted = 0;
			// Whether work on it is under way.
			bool Busy = false;
			// Whether somebody close by goes without it, for what is nearer to others left it no room.
			bool Refused = false;
		};

		// The index of a world, in step with it.
		static EditedGround &Of(ecs::Store &store);

		// The bricks that stand in the world.
		const std::shared_ptr<const TerrainVolume> &Volume(ecs::Store &store, TerrainMatter matter);
		// The columns of the ground among them, for flat ground.
		const std::shared_ptr<const std::vector<TerrainEditedColumn>> &Columns(ecs::Store &store);

		// The entity whose region counts at a place, or null.
		ecs::Entity StandingAt(const TerrainRegionKey &place) const;
		const Region *Find(ecs::Entity entity) const;
		uint32_t PatchAt(const TerrainRegionKey &place) const {
			return Tree.Find(PatchOf(place));
		}
		Patch &At(uint32_t patch) {
			return Patches[patch];
		}
		size_t Bricks() const {
			return StandingBricks;
		}

		// Takes in what the caller just did to some instances itself. Between `Of` and this
		// nothing else may have changed a region or a pack.
		//
		// @param tells Whether the regions among them changed for a script that listens.
		void Took(ecs::Store &store, std::span<const ecs::Entity> changed, bool tells);

		// The place of every region, packed ones too, in order.
		std::vector<TerrainRegionKey> Everything() const;
		// Of one pack.
		const std::vector<TerrainPack::Region> &RowsOf(ecs::Entity pack) const {
			return PackRows.at(pack.Id);
		}

		// Every region and pack for `TerrainInterest`.
		std::shared_ptr<const std::vector<TerrainInterest::Row>> Rows();
		// The patches with regions that stand.
		std::span<const uint32_t> StandingPatches() const {
			return Stands;
		}

		// One pack's bytes, kept for the next one who asks for the same.
		const std::vector<std::byte> *BytesOf(const TerrainPack &pack);

		PatchTree Tree;
		// The patches that came or have other regions, each with the number of its change, and
		// the first number still in the list. A list that is not long enough says to look at all.
		//@{
		std::deque<uint32_t> Changes;
		uint64_t FirstChange = 1;
		uint64_t NextChange() const {
			return FirstChange + Changes.size();
		}
		//@}
		// Rises when a cube of several patches counts as another size.
		uint64_t Grades = 1;
		// The packs, by entity.
		std::map<uint64_t, uint32_t> Packs;
		// Rises with each pack that comes.
		uint64_t PacksMade = 1;
		size_t StandingRegions = 0, PackedRegions = 0, PackedBricks = 0;
		uint64_t PackedBytes = 0;

		// Of the pass that moves patches, see `TerrainPaging.cpp`.
		struct Job {
			uint32_t Patch = NONE;
			PatchKey At{};
			// The call it began in, and the one that takes in what came of it.
			uint64_t Begun = 0, Due = 0;
			// The pack that is unpacked, or null for a patch that is packed.
			ecs::Entity Pack;
			uint64_t PackKey = 0;
			// Of what is packed: the entities and the keys their regions had.
			std::vector<std::pair<ecs::Entity, uint64_t>> From;
			std::optional<parallel::Arrival<std::vector<TerrainRegion>>> Unpacked;
			std::optional<parallel::Arrival<PackedPatch>> Packed;
			// Last, so that the work ends before what it reads goes.
			std::unique_ptr<parallel::TaskScope> Scope;
		};
		struct Paging {
			uint64_t Call = 0;
			std::deque<Job> Jobs;
			// Those to bring, nearest first, and to put away, longest unwanted first.
			std::deque<uint32_t> Bring, PutAway;
			// A look round for everybody, some of them a call.
			//@{
			std::vector<std::array<double, 3>> Viewers;
			size_t Looked = 0;
			// The patches in reach of somebody, and by number the voxels to the nearest of them.
			std::vector<uint32_t> Near;
			std::vector<float> Away;
			uint64_t NextLook = 0;
			// Where everybody was in the look before, and the next change then: a crowd that
			// stands is not looked at again.
			std::vector<std::array<double, 3>> Settled;
			uint64_t SettledChange = 0;
			//@}
			// Where each viewer was when what is close to them was last seen to, and `PacksMade`
			// then.
			std::vector<std::array<double, 3>> Close;
			uint64_t ClosePacks = 0;
			// The packed patches close to somebody, and the places of those that will come, sorted.
			//@{
			std::vector<uint32_t> Closest;
			std::vector<PatchKey> Awaited;
			// Whether that is of this tick already.
			bool LookedClose = false;
			//@}
			// Packs that may be worth a place on the disk.
			std::deque<ecs::Entity> Unlaid;
			bool Held = false;
			bool ToldFull = false;
			uint64_t Brought = 0, PutAwayTotal = 0, Waited = 0;
		} Pages;

		// Large edits of round ground that have not landed, see `LateEdits.cpp`.
		struct LateWork {
			TerrainLateEdit Of;
			std::shared_ptr<LargeEdit> Work;
		};
		struct Lateness {
			// One for each of the world's `TerrainLateEdits`.
			std::vector<LateWork> Works;
			// The tick that was last stepped, if any was.
			//@{
			uint64_t Step = 0;
			bool Stepped = false;
			//@}
			// Its work owns what it reads.
			std::unique_ptr<parallel::TaskScope> Tasks;
			parallel::TaskScope &Scope() {
				if (Tasks == nullptr)
					Tasks = std::make_unique<parallel::TaskScope>(
						"terrain large edits", parallel::TaskLane::Background, core::ProfileCategory::Terrain
					);
				return *Tasks;
			}
		} Late;

		// Changed regions for scripts: see `TakeTerrainRegionChanges`.
		std::deque<TerrainRegionKey> Told;
		uint64_t FirstTold = 1;

	  private:
		struct Matter {
			std::shared_ptr<const TerrainVolume> Volume = std::make_shared<const TerrainVolume>();
			// Places whose bricks may have changed since `Volume` was made.
			std::vector<TerrainRegionKey> Pending;
			// Whether all of it has to be made again.
			bool All = true;
		};

		void Rebuild(ecs::Store &store);
		void Follow(ecs::Store &store);
		// Looks at one instance as it is now.
		void Look(ecs::Store &store, ecs::Entity entity, bool tells);
		void LookAtRegion(ecs::Entity entity, const TerrainRegion *region, bool tells);
		void LookAtPack(ecs::Entity entity, const TerrainPack *pack, bool tells);
		uint32_t JoinPatch(const TerrainRegionKey &place);
		void ListStanding(uint32_t patch);
		// Tells of a patch whose regions changed, and lets it go when it has none.
		void Changed(uint32_t patch);
		// Counts regions of a patch in the tree, at once or when `Took` is through: a patch that
		// goes in or out of its pack has as many as before.
		//@{
		void Count(uint32_t patch, int32_t regions);
		void SettleCount();
		bool Counts = false;
		std::pair<uint32_t, int32_t> Counted{NONE, 0};
		//@}
		void Tell(const TerrainRegionKey &place);
		void Stamp(ecs::Store &store);

		// What it is in step with.
		//@{
		uint64_t World = 0;
		std::array<uint64_t, 4> Versions{};
		//@}
		// Whether it has been through all of its world once.
		bool Filled = false;
		std::unordered_map<uint64_t, Region> Regions;
		// The entities at a place, lowest first. Two at one place are a fault of a file, and the
		// first counts.
		std::unordered_map<TerrainRegionKey, std::vector<uint64_t>, RegionKeyHash> Places;
		std::vector<Patch> Patches;
		// See `StandingPatches`, and where each is in it, in no order.
		//@{
		std::vector<uint32_t> Stands;
		std::vector<uint32_t> StandsAt;
		//@}
		// The regions of each pack.
		// arch-waiver ecs-copy: what a pack had before, to tell which places its change touches.
		std::unordered_map<uint64_t, std::vector<TerrainPack::Region>> PackRows;
		std::unordered_map<uint64_t, uint64_t> PackKeys;
		size_t StandingBricks = 0;

		std::array<Matter, TERRAIN_MATTERS> Matters;
		std::shared_ptr<const std::vector<TerrainEditedColumn>> Edited;
		std::vector<TerrainRegionKey> PendingColumns;
		bool AllColumns = true;

		// What `Rows` gave, and the same with a row for each entity.
		std::shared_ptr<const std::vector<TerrainInterest::Row>> Listed;
		std::vector<TerrainInterest::Row> Singly;
		// Entities that came, went or changed their patch since `Listed` was made.
		std::vector<uint64_t> Unlisted;

		std::shared_ptr<const TerrainPackBytes> ReadLast;
		std::vector<std::byte> ReadBytes;
	};

	// The resource it lives in.
	struct TerrainGathered {
		std::shared_ptr<EditedGround> Edits;
	};
	void RegisterEditedGround();

	// Whether the ground of a world is round, so that its patches may go into packs.
	bool HasRoundGround(const ecs::Store &store);

	// Voxels from a place to a patch, wherever there is one.
	double AwayFromPatch(const PatchKey &key, const std::array<double, 3> &voxel);
	// Finds the packed patches close to somebody, a turn for each viewer and the nearest of theirs
	// first. Costs a compare for a viewer who stands, unless something is still awaited.
	void LookClose(ecs::Store &store, EditedGround &edits);
	// Whether ground that `LookClose` found and that is still packed is within some voxels of a
	// place.
	bool AwaitsEditsAt(const EditedGround &edits, const std::array<double, 3> &voxel, double beside);

	// Another number for other patches that are awaited, zero for none.
	uint64_t AwaitedSignature(const EditedGround &edits);

	// Takes some patches out of their packs at once. Their numbers stay the same.
	void BringPatches(ecs::Store &store, EditedGround &edits, std::span<const uint32_t> patches);
	// The same for the patches of some regions.
	void BringRegions(ecs::Store &store, EditedGround &edits, std::span<const TerrainRegionKey> places);

	// Puts regions in place of those that stand where they go, makes the ones that are missing,
	// and takes away those without a brick. Brings what is packed there and makes room.
	//
	// @param tells Whether a script that listens is told of them.
	// @return Null, or why nothing was changed.
	const char *PutRegions(ecs::Store &store, std::vector<TerrainRegion> regions, bool tells);
}
