// See `EditedGround.hpp`.

#include "EditedGround.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::scene::detail {
	namespace {
		// Changes of patches kept for clients that have yet to look at them. Whoever missed some
		// looks at all that is near.
		constexpr size_t MAXIMUM_CHANGES = 4096;
		// Changed places kept for a volume or for columns nobody asks for, after which all of them
		// are made again.
		constexpr size_t MAXIMUM_PENDING = size_t(1) << 16;

		// The squares of 32 voxels a brick reaches into, both ends included. A chunk
		// reads two corners past its own.
		//@{
		constexpr int32_t SquareBelow(int32_t corner) {
			constexpr int32_t SIDE = TERRAIN_CHUNK_CELLS;
			return corner >= 0 ? corner / SIDE : (corner + 1) / SIDE - 1;
		}
		constexpr int32_t FirstSquare(int32_t brick) {
			return SquareBelow(brick * TERRAIN_BRICK - 3);
		}
		constexpr int32_t LastSquare(int32_t brick) {
			return SquareBelow((brick + 1) * TERRAIN_BRICK + 1);
		}
		//@}

		// The columns of a world after some of its regions changed.
		//
		// @param volume All of its bricks.
		// @param before The columns before, of which those no place reaches stay.
		// @param places The regions that changed.
		std::vector<TerrainEditedColumn> EditedColumns(
			const TerrainVolume &volume,
			std::span<const TerrainEditedColumn> before,
			std::span<const TerrainRegionKey> places
		) {
			using Square = GroundSquare;
			std::vector<Square> changed;
			for (const TerrainRegionKey &place : places)
				for (int32_t x = FirstSquare(place.X * 2); x <= LastSquare(place.X * 2 + 1); ++x)
					for (int32_t z = FirstSquare(place.Z * 2); z <= LastSquare(place.Z * 2 + 1); ++z)
						changed.push_back({x, z});
			std::ranges::sort(changed);
			const auto twice = std::ranges::unique(changed);
			changed.erase(twice.begin(), twice.end());
			if (changed.empty()) return {before.begin(), before.end()};

			struct Work {
				uint64_t Signature = 1;
				std::vector<int32_t> Heights;
			};
			std::vector<Work> work(changed.size());
			const auto last = volume.Bricks().end();
			for (auto at = volume.From({changed.front().X * TERRAIN_REGION - 2, INT32_MIN, INT32_MIN});
				 at != last && FirstSquare(at->Key.X) <= changed.back().X;
				 ++at) {
				const TerrainPlacedBrick &brick = *at;
				for (int32_t x = FirstSquare(brick.Key.X); x <= LastSquare(brick.Key.X); ++x)
					for (int32_t z = FirstSquare(brick.Key.Z); z <= LastSquare(brick.Key.Z); ++z) {
						const auto found = std::ranges::lower_bound(changed, Square{x, z});
						if (found == changed.end() || *found != Square{x, z}) continue;
						Work &column = work[size_t(found - changed.begin())];
						for (const int32_t height :
							 {SquareBelow((brick.Key.Y - 1) * TERRAIN_BRICK),
							  SquareBelow((brick.Key.Y + 1) * TERRAIN_BRICK)})
							// Sorted and thinned below: a search here would take a tall stack
							// the square of its bricks.
							if (column.Heights.empty() || column.Heights.back() != height)
								column.Heights.push_back(height);
						uint64_t key = TerrainMix(column.Signature, brick.Signature);
						key = TerrainMix(key, uint32_t(brick.Key.Y));
						key = TerrainMix(key, uint64_t(uint32_t(brick.Key.X)) << 32 | uint32_t(brick.Key.Z));
						column.Signature = key == 0 ? 1 : key;
					}
			}

			std::vector<TerrainEditedColumn> out;
			out.reserve(before.size() + changed.size());
			auto old = before.begin();
			// Copies the old columns up to a square, and steps over one there.
			const auto upTo = [&](const Square &square) {
				const auto end =
					std::ranges::lower_bound(old, before.end(), square, {}, [](const auto &column) {
						return Square{column.X, column.Z};
					});
				out.insert(out.end(), old, end);
				old = end != before.end() && Square{end->X, end->Z} == square ? end + 1 : end;
			};
			for (size_t index = 0; index < changed.size(); ++index) {
				upTo(changed[index]);
				std::vector<int32_t> &heights = work[index].Heights;
				if (heights.empty()) continue;
				std::ranges::sort(heights);
				const auto repeats = std::ranges::unique(heights);
				heights.erase(repeats.begin(), repeats.end());
				TerrainEditedColumn column{changed[index].X, changed[index].Z, work[index].Signature};
				column.Count = uint32_t(std::min(heights.size(), column.Lowest.size()));
				std::copy_n(heights.begin(), column.Count, column.Lowest.begin());
				out.push_back(column);
			}
			out.insert(out.end(), old, before.end());
			return out;
		}
	}

	uint32_t PatchTree::SizeOf(int32_t level, uint32_t regions) {
		constexpr uint64_t REGION = uint64_t(TERRAIN_REGION) * TERRAIN_BRICK;
		const uint64_t along = uint64_t(TERRAIN_PATCH) << level, floor = along * along;
		if (regions >= floor) return uint32_t(along * REGION);
		if (regions * uint64_t(4) >= floor) return uint32_t(along * REGION / 2);
		// A patch is seen by itself however little of it was edited, and a dig by hand is about
		// half as wide as the region it is in.
		return level == 0 && regions != 0 ? uint32_t(REGION / 2) : 0;
	}

	double PatchTree::Distance(const Node &node, const std::array<double, 3> &place) {
		const double side = SideOf(node.Level);
		double squared = 0.0;
		for (size_t axis = 0; axis < 3; ++axis) {
			const double low = node.At[axis] * side;
			const double away = std::max({low - place[axis], place[axis] - low - side, 0.0});
			squared += away * away;
		}
		return std::sqrt(squared);
	}

	int32_t PatchTree::Make(const PatchKey &at, int32_t level, int32_t parent) {
		int32_t made = int32_t(Nodes.size());
		if (FreeNodes.empty()) {
			Nodes.emplace_back();
		} else {
			made = FreeNodes.back();
			FreeNodes.pop_back();
		}
		Node node;
		node.At = at;
		node.Level = level;
		node.Parent = parent;
		Nodes[size_t(made)] = node;
		return made;
	}

	uint32_t PatchTree::Find(const PatchKey &key) const {
		constexpr int32_t TOP = LEVELS - 1;
		const auto root = Roots.find({key[0] >> TOP, key[1] >> TOP, key[2] >> TOP});
		if (root == Roots.end()) return NONE;
		int32_t node = root->second;
		for (int32_t level = TOP; level > 0 && node >= 0; --level) {
			size_t child = 0;
			for (size_t axis = 0; axis < 3; ++axis)
				child |= size_t(key[axis] >> (level - 1) & 1) << axis;
			node = Nodes[size_t(node)].Child[child];
		}
		return node >= 0 ? Nodes[size_t(node)].Patch : NONE;
	}

	uint32_t PatchTree::Join(const PatchKey &key, bool &fresh) {
		constexpr int32_t TOP = LEVELS - 1;
		const PatchKey top{key[0] >> TOP, key[1] >> TOP, key[2] >> TOP};
		const auto root = Roots.find(top);
		int32_t node = root != Roots.end() ? root->second : Roots[top] = Make(top, TOP, -1);
		for (int32_t level = TOP - 1; level >= 0; --level) {
			size_t child = 0;
			for (size_t axis = 0; axis < 3; ++axis)
				child |= size_t(key[axis] >> level & 1) << axis;
			int32_t next = Nodes[size_t(node)].Child[child];
			if (next < 0) {
				next = Make({key[0] >> level, key[1] >> level, key[2] >> level}, level, node);
				Nodes[size_t(node)].Child[child] = next;
			}
			node = next;
		}
		fresh = Nodes[size_t(node)].Patch == NONE;
		if (!fresh) return Nodes[size_t(node)].Patch;
		uint32_t patch = uint32_t(Leaves.size());
		if (FreePatches.empty()) {
			Leaves.push_back(node);
		} else {
			patch = FreePatches.back();
			FreePatches.pop_back();
			Leaves[patch] = node;
		}
		Nodes[size_t(node)].Patch = patch;
		return patch;
	}

	void PatchTree::Leave(uint32_t patch) {
		int32_t node = Leaves[patch];
		Leaves[patch] = -1;
		FreePatches.push_back(patch);
		while (node >= 0) {
			const Node &gone = Nodes[size_t(node)];
			if (std::ranges::any_of(gone.Child, [](int32_t child) { return child >= 0; })) break;
			const int32_t parent = gone.Parent;
			if (parent >= 0)
				std::ranges::replace(Nodes[size_t(parent)].Child, node, -1);
			else
				Roots.erase(gone.At);
			FreeNodes.push_back(node);
			node = parent;
		}
	}

	bool PatchTree::Count(uint32_t patch, int32_t regions) {
		bool graded = false;
		for (int32_t at = Leaves[patch]; at >= 0; at = Nodes[size_t(at)].Parent) {
			Node &node = Nodes[size_t(at)];
			node.Regions = uint32_t(int64_t(node.Regions) + regions);
			const uint32_t size = SizeOf(node.Level, node.Regions);
			if (size != node.Size) {
				node.Size = size;
				graded |= node.Level != 0;
			}
			node.Highest = node.Size;
			for (const int32_t child : node.Child)
				if (child >= 0) node.Highest = std::max(node.Highest, Nodes[size_t(child)].Highest);
		}
		return graded;
	}

	double PatchTree::Nearness(uint32_t patch, const std::array<double, 3> &place, double seen) const {
		double best = NEVER;
		for (int32_t at = Leaves[patch]; at >= 0; at = Nodes[size_t(at)].Parent) {
			const Node &node = Nodes[size_t(at)];
			if (node.Size != 0) best = std::min(best, Distance(node, place) / (seen * node.Size));
		}
		return best;
	}

	EditedGround &EditedGround::Of(ecs::Store &store) {
		const auto *held = store.Resource<TerrainGathered>();
		// A world that was loaded again has other entities.
		if (held == nullptr || held->Edits == nullptr || held->Edits->World != store.Identity()) {
			auto fresh = std::make_shared<EditedGround>();
			fresh->World = store.Identity();
			store.SetResource(TerrainGathered{std::move(fresh)});
			held = store.Resource<TerrainGathered>();
		}
		EditedGround &edits = *held->Edits;
		edits.Follow(store);
		return edits;
	}

	void EditedGround::Stamp(ecs::Store &store) {
		Versions = {
			store.ComponentChangeVersion<TerrainRegion>(),
			store.ComponentMembershipVersion<TerrainRegion>(),
			store.ComponentChangeVersion<TerrainPack>(),
			store.ComponentMembershipVersion<TerrainPack>()
		};
	}

	void EditedGround::Follow(ecs::Store &store) {
		store.Observe<TerrainRegion>();
		store.Observe<TerrainPack>();
		const std::array<uint64_t, 4> before = Versions;
		Stamp(store);
		if (before == Versions && Filled) return;
		ENGINE_PROFILE_CAT("gather terrain", core::ProfileCategory::Terrain);
		ENGINE_DELTA("scene.terrain.edits.gather");
		const std::array subjects{ecs::Components::Of<TerrainRegion>(), ecs::Components::Of<TerrainPack>()};
		std::vector<ecs::Entity> changed;
		if (!ecs::TakeMembership(store, core::Name("scene.EditedGround"), subjects, changed, subjects)) {
			Rebuild(store);
			return;
		}
		for (const auto written :
			 {store.ChangedEntitiesOf<TerrainRegion>(), store.ChangedEntitiesOf<TerrainPack>()})
			changed.insert(changed.end(), written.begin(), written.end());
		std::ranges::sort(changed, {}, &ecs::Entity::Id);
		const auto twice = std::ranges::unique(changed);
		changed.erase(twice.begin(), twice.end());
		for (const ecs::Entity entity : changed)
			Look(store, entity, true);
	}

	void EditedGround::Count(uint32_t patch, int32_t regions) {
		if (Counted.first != patch) SettleCount();
		Counted = {patch, Counted.second + regions};
		if (!Counts) SettleCount();
	}

	void EditedGround::SettleCount() {
		const auto [patch, regions] = std::exchange(Counted, {NONE, 0});
		if (patch != NONE && regions != 0 && Tree.Count(patch, regions)) ++Grades;
	}

	void EditedGround::Took(ecs::Store &store, std::span<const ecs::Entity> changed, bool tells) {
		Counts = true;
		for (const ecs::Entity entity : changed)
			Look(store, entity, tells);
		Counts = false;
		SettleCount();
		Stamp(store);
	}

	void EditedGround::Rebuild(ecs::Store &store) {
		// Told of everything that is no longer as it was, and of nothing when it is new.
		std::vector<ecs::Entity> known;
		for (const auto &[entity, region] : Regions)
			known.push_back(ecs::Entity{entity});
		for (const auto &[entity, patch] : Packs)
			known.push_back(ecs::Entity{entity});
		store.Each<const TerrainRegion>([&](ecs::Entity entity, const TerrainRegion &) {
			known.push_back(entity);
		});
		store.Each<const TerrainPack>([&](ecs::Entity entity, const TerrainPack &) {
			known.push_back(entity);
		});
		std::ranges::sort(known, {}, &ecs::Entity::Id);
		const auto twice = std::ranges::unique(known);
		known.erase(twice.begin(), twice.end());
		for (const ecs::Entity entity : known)
			Look(store, entity, Filled);
		Filled = true;
	}

	void EditedGround::Look(ecs::Store &store, ecs::Entity entity, bool tells) {
		const bool alive = store.Alive(entity);
		LookAtRegion(entity, alive ? store.Get<TerrainRegion>(entity) : nullptr, tells);
		LookAtPack(entity, alive ? store.Get<TerrainPack>(entity) : nullptr, tells);
	}

	uint32_t EditedGround::JoinPatch(const TerrainRegionKey &place) {
		bool fresh = false;
		const uint32_t patch = Tree.Join(PatchOf(place), fresh);
		if (Patches.size() < Tree.Numbers()) Patches.resize(Tree.Numbers());
		if (fresh) {
			Patches[patch] = {};
			Patches[patch].Born = NextChange();
			Patches[patch].Wanted = Pages.Call;
		}
		return patch;
	}

	// Puts a patch into the list of those that stand, or takes it out, as it is now.
	void EditedGround::ListStanding(uint32_t patch) {
		if (StandsAt.size() < Patches.size()) StandsAt.resize(Patches.size(), NONE);
		const bool stands = !Patches[patch].Standing.empty();
		uint32_t &at = StandsAt[patch];
		if (stands == (at != NONE)) return;
		if (stands) {
			at = uint32_t(Stands.size());
			Stands.push_back(patch);
			return;
		}
		StandsAt[Stands.back()] = at;
		Stands[at] = Stands.back();
		Stands.pop_back();
		at = NONE;
	}

	void EditedGround::Changed(uint32_t patch) {
		Changes.push_back(patch);
		if (Changes.size() > MAXIMUM_CHANGES) {
			Changes.pop_front();
			++FirstChange;
		}
		if (!Patches[patch].Standing.empty() || Patches[patch].Pack != ecs::NULL_ENTITY) return;
		SettleCount();
		Tree.Leave(patch);
	}

	void EditedGround::Tell(const TerrainRegionKey &place) {
		Told.push_back(place);
		if (Told.size() > MAXIMUM_TERRAIN_REGION_CHANGES) {
			Told.pop_front();
			++FirstTold;
		}
	}

	void EditedGround::LookAtRegion(ecs::Entity entity, const TerrainRegion *region, bool tells) {
		const auto held = Regions.find(entity.Id);
		const bool known = held != Regions.end();
		if (!known && region == nullptr) return;
		if (known && region != nullptr && held->second.Key == region->Key &&
			held->second.Place == PlaceOf(*region))
			return;
		const auto touched = [&](const TerrainRegionKey &place) {
			const auto wait = [&](std::vector<TerrainRegionKey> &pending, bool &all) {
				if (!all) pending.push_back(place);
				if (pending.size() <= MAXIMUM_PENDING) return;
				pending.clear();
				all = true;
			};
			Matter &matter = Matters[size_t(place.Matter)];
			wait(matter.Pending, matter.All);
			if (place.Matter == TerrainMatter::Ground) wait(PendingColumns, AllColumns);
			if (tells) Tell(place);
		};
		const uint32_t before = known ? held->second.Patch : NONE;
		if (known) {
			const Region old = held->second;
			touched(old.Place);
			const auto at = Places.find(old.Place);
			std::erase(at->second, entity.Id);
			if (at->second.empty()) Places.erase(at);
			Patch &patch = Patches[old.Patch];
			patch.Standing.erase(std::ranges::lower_bound(patch.Standing, entity.Id));
			patch.Bricks -= old.Bricks;
			StandingBricks -= old.Bricks;
			--StandingRegions;
			Count(old.Patch, -1);
			ListStanding(old.Patch);
			Regions.erase(held);
		}
		uint32_t now = NONE;
		if (region != nullptr) {
			const TerrainRegionKey place = PlaceOf(*region);
			now = JoinPatch(place);
			touched(place);
			std::vector<uint64_t> &there = Places[place];
			there.insert(std::ranges::lower_bound(there, entity.Id), entity.Id);
			Patch &patch = Patches[now];
			patch.Standing.insert(std::ranges::lower_bound(patch.Standing, entity.Id), entity.Id);
			const uint32_t bricks = BricksIn(*region);
			patch.Bricks += bricks;
			StandingBricks += bricks;
			++StandingRegions;
			Count(now, 1);
			ListStanding(now);
			Regions[entity.Id] = {place, region->Key, now, bricks};
		}
		if (before != now) Unlisted.push_back(entity.Id);
		if (now != NONE) Changed(now);
		if (before != NONE && before != now) Changed(before);
	}

	void EditedGround::LookAtPack(ecs::Entity entity, const TerrainPack *pack, bool tells) {
		// A pack is looked at once a load and once each time it comes or goes. Nothing changes
		// one that is there but a file that is read over it.
		const auto known = Packs.find(entity.Id);
		if (known == Packs.end() && pack == nullptr) return;
		if (known != Packs.end() && pack != nullptr && PackKeys[entity.Id] == pack->Key &&
			Tree.KeyOf(known->second) == pack->Patch)
			return;
		// Only a region that is another afterwards is told of.
		using Rows = std::span<const TerrainPack::Region>;
		const Rows after = pack != nullptr ? Rows(pack->Regions) : Rows();
		const auto stays = [](Rows rows, const TerrainPack::Region &row) {
			const auto at = std::ranges::lower_bound(rows, row.Place, {}, &TerrainPack::Region::Place);
			return at != rows.end() && at->Place == row.Place && at->Key == row.Key;
		};
		std::vector<TerrainPack::Region> before;
		if (known != Packs.end()) {
			const uint32_t number = known->second;
			Patch &patch = Patches[number];
			before = std::move(PackRows[entity.Id]);
			Count(number, -int32_t(before.size()));
			for (const TerrainPack::Region &row : before) {
				patch.PackedBricks -= row.Bricks;
				PackedBricks -= row.Bricks;
				PackedBytes -= row.Size;
				if (tells && !stays(after, row)) Tell(row.Place);
			}
			PackedRegions -= before.size();
			PackRows.erase(entity.Id);
			PackKeys.erase(entity.Id);
			Packs.erase(known);
			if (patch.Pack == entity) patch.Pack = ecs::NULL_ENTITY;
			if (patch.MorePacks > 0) {
				--patch.MorePacks;
				for (const auto &[other, at] : Packs)
					if (at == number) patch.Pack = ecs::Entity{other};
			}
			Unlisted.push_back(entity.Id);
			Changed(number);
		}
		if (pack == nullptr || pack->Regions.empty()) return;
		const uint32_t number = JoinPatch(pack->Regions.front().Place);
		Patch &patch = Patches[number];
		if (patch.Pack != ecs::NULL_ENTITY) ++patch.MorePacks;
		patch.Pack = entity;
		Count(number, int32_t(pack->Regions.size()));
		for (const TerrainPack::Region &row : pack->Regions) {
			patch.PackedBricks += row.Bricks;
			PackedBricks += row.Bricks;
			PackedBytes += row.Size;
			if (tells && !stays(before, row)) Tell(row.Place);
		}
		PackedRegions += pack->Regions.size();
		PackRows[entity.Id] = pack->Regions;
		PackKeys[entity.Id] = pack->Key;
		if (!pack->Bytes->OnDisk()) Pages.Unlaid.push_back(entity);
		Packs[entity.Id] = number;
		++PacksMade;
		Unlisted.push_back(entity.Id);
		Changed(number);
	}

	ecs::Entity EditedGround::StandingAt(const TerrainRegionKey &place) const {
		const auto at = Places.find(place);
		return at != Places.end() ? ecs::Entity{at->second.front()} : ecs::NULL_ENTITY;
	}

	const EditedGround::Region *EditedGround::Find(ecs::Entity entity) const {
		const auto held = Regions.find(entity.Id);
		return held != Regions.end() ? &held->second : nullptr;
	}

	const std::shared_ptr<const TerrainVolume> &
	EditedGround::Volume(ecs::Store &store, TerrainMatter matter) {
		Matter &held = Matters[size_t(matter)];
		if (!held.All && held.Pending.empty()) return held.Volume;
		// A full world may have left bricks out, which only all of them together say.
		held.All |= held.Volume->Bricks().size() >= MAX_TERRAIN_BRICKS;
		if (held.All) {
			held.Pending.clear();
			for (const auto &[place, entities] : Places)
				if (place.Matter == matter) held.Pending.push_back(place);
		}
		SortOnce(held.Pending);
		std::vector<TerrainPlacedBrick> bricks;
		bricks.reserve(held.Pending.size() * TERRAIN_REGION_BRICKS);
		for (const TerrainRegionKey &place : held.Pending) {
			std::array<const TerrainRegion *, 4> regions{};
			size_t count = 0;
			if (const auto at = Places.find(place); at != Places.end())
				for (const uint64_t entity : at->second)
					if (count < regions.size())
						regions[count++] = store.Get<TerrainRegion>(ecs::Entity{entity});
			for (size_t index = 0; index < TERRAIN_REGION_BRICKS; ++index) {
				TerrainPlacedBrick brick{BrickOfRegion(place, index), nullptr};
				for (size_t one = 0; one < count && brick.Brick == nullptr; ++one) {
					brick.Brick = regions[one]->Bricks[index];
					brick.Signature = regions[one]->Signatures[index];
				}
				if (brick.Brick != nullptr || !held.All) bricks.push_back(std::move(brick));
			}
		}
		std::ranges::sort(bricks, {}, &TerrainPlacedBrick::Key);
		auto volume = std::make_shared<TerrainVolume>();
		if (held.All) {
			volume->Assign(std::move(bricks));
		} else {
			*volume = *held.Volume;
			volume->Replace(bricks);
		}
		held.Volume = std::move(volume);
		held.All = false;
		held.Pending.clear();
		return held.Volume;
	}

	const std::shared_ptr<const std::vector<TerrainEditedColumn>> &EditedGround::Columns(ecs::Store &store) {
		const TerrainVolume &volume = *Volume(store, TerrainMatter::Ground);
		if (Edited != nullptr && !AllColumns && PendingColumns.empty()) return Edited;
		std::span<const TerrainEditedColumn> before;
		if (AllColumns || Edited == nullptr) {
			PendingColumns.clear();
			for (const auto &[place, entities] : Places)
				if (place.Matter == TerrainMatter::Ground) PendingColumns.push_back(place);
		} else {
			before = *Edited;
		}
		SortOnce(PendingColumns);
		Edited = std::make_shared<const std::vector<TerrainEditedColumn>>(
			EditedColumns(volume, before, PendingColumns)
		);
		PendingColumns.clear();
		AllColumns = false;
		return Edited;
	}

	std::shared_ptr<const std::vector<TerrainInterest::Row>> EditedGround::Rows() {
		using Row = TerrainInterest::Row;
		if (Listed != nullptr && Unlisted.empty()) return Listed;
		SortOnce(Unlisted);
		std::vector<Row> rows;
		rows.reserve(Regions.size() + Packs.size());
		auto next = Unlisted.begin();
		const auto add = [&](uint64_t entity) {
			if (const auto region = Regions.find(entity); region != Regions.end())
				rows.push_back({entity, 1, region->second.Patch});
			else if (Packs.contains(entity))
				rows.push_back({entity, 1, Row::PACKED});
		};
		for (const Row &row : Singly) {
			for (; next != Unlisted.end() && *next < row.Entity; ++next)
				add(*next);
			if (next != Unlisted.end() && *next == row.Entity)
				add(*next++);
			else
				rows.push_back(row);
		}
		for (; next != Unlisted.end(); ++next)
			add(*next);
		Unlisted.clear();
		Singly = std::move(rows);
		// What was brought together has numbers in a row, which makes one row of a patch.
		auto made = std::make_shared<std::vector<Row>>();
		for (const Row &row : Singly)
			if (!made->empty() && made->back().Patch == row.Patch &&
				made->back().Entity + made->back().Count == row.Entity)
				++made->back().Count;
			else
				made->push_back(row);
		Listed = std::move(made);
		return Listed;
	}

	std::vector<TerrainRegionKey> EditedGround::Everything() const {
		std::vector<TerrainRegionKey> places;
		places.reserve(Places.size() + PackedRegions);
		for (const auto &[place, entities] : Places)
			places.push_back(place);
		for (const auto &[entity, rows] : PackRows)
			for (const TerrainPack::Region &row : rows)
				places.push_back(row.Place);
		SortOnce(places);
		return places;
	}

	const std::vector<std::byte> *EditedGround::BytesOf(const TerrainPack &pack) {
		if (pack.Bytes == nullptr) return nullptr;
		if (ReadLast == pack.Bytes) return &ReadBytes;
		ReadLast = nullptr;
		if (!pack.Bytes->Read(ReadBytes)) return nullptr;
		ReadLast = pack.Bytes;
		return &ReadBytes;
	}

	void RegisterEditedGround() {
		// Made again wherever it is needed, so a snapshot holds none of it.
		ecs::Components::Register<TerrainGathered>(
			"scene.TerrainGathered",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<TerrainGathered *>(destination);
				for (size_t index = 0; index < count; ++index)
					rows[index] = {};
			}
		);
	}
}

namespace engine::scene {
	std::shared_ptr<const std::vector<detail::TerrainEditedColumn>>
	detail::TerrainEditedColumnsOf(ecs::Store &store) {
		return EditedGround::Of(store).Columns(store);
	}
}
