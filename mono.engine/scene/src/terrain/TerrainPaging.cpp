// See `engine/scene/terrain/TerrainEdits.hpp`.
//
// A patch is in the world or in its pack, whole. Which of them goes where is found in looks
// round, some viewers a call, and carried out some regions a call, so a tick pays about the
// same however much was edited. Packing is done by other threads and always taken in the same
// number of calls later, ready or waited for, so a recording plays back the same.

#include "EditedGround.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellSpill.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

namespace engine::scene {
	namespace {
		using detail::EditedGround;
		using VoxelPlace = std::array<double, 3>;

		// Calls between two looks round, and from the start of a job to its end.
		constexpr uint64_t LOOK_CALLS = 15;
		constexpr uint64_t JOB_CALLS = 8;
		// Regions that go in, and that go out, in one call.
		constexpr size_t MOVED_REGIONS = 32;
		// The same for ground somebody is held above until it comes.
		constexpr uint64_t CLOSE_CALLS = 4;
		constexpr size_t CLOSE_REGIONS = 192;
		constexpr size_t CLOSE_LEAVING = 96;
		// Cubes of patches looked at in one call, and packs laid on the disk.
		constexpr size_t PAGED_CUBES = 4096;
		constexpr size_t LAID_PACKS = 8;
		// The most patches one look puts on the list to go.
		constexpr size_t MOST_TO_GO = 1024;
		constexpr float UNSEEN = std::numeric_limits<float>::infinity();
		// What somebody has to be nearer by to push out a patch that is in the world already.
		constexpr double STAYS = 0.75;
		// Voxels nobody has to have gone further than for a look round to find what the last did.
		constexpr double SETTLED_VOXELS = 8.0;

		double Between(const std::array<double, 3> &one, const std::array<double, 3> &other) {
			return std::hypot(one[0] - other[0], one[1] - other[1], one[2] - other[2]);
		}

		core::Name RegionClass() {
			static const core::Name name("TerrainRegion");
			return name;
		}
		core::Name PackClass() {
			static const core::Name name("TerrainPack");
			return name;
		}

		ecs::Entity MakeRegion(ecs::Store &store, ecs::Entity terrain, TerrainRegion region) {
			const ecs::Entity made = store.CreateInstance(
				ecs::Classes::Find(RegionClass()),
				region.Matter == TerrainMatter::Ground ? "TerrainRegion" : "TerrainWater"
			);
			if (made == ecs::NULL_ENTITY) return made;
			store.Set(made, std::move(region));
			store.SetParent(made, terrain);
			return made;
		}

		// Gives painted water something that says how it looks, unless the world has that.
		void EnsurePaintedBody(ecs::Store &store, ecs::Entity terrain) {
			bool any = false;
			store.Each<const WaterBody>([&](ecs::Entity, const WaterBody &body) {
				any |= body.Shape == WaterShape::Terrain;
			});
			if (any) return;
			const ecs::Entity made = store.CreateInstance(WaterBodyClass(), "Water");
			if (made == ecs::NULL_ENTITY) return;
			store.GetMutable<WaterBody>(made)->Shape = WaterShape::Terrain;
			// A pond's waves: a brush paints more of those than of seas.
			auto *const waves = store.GetMutable<WaterWaves>(made);
			waves->Height = 0.06f;
			waves->Length = 5.0f;
			waves->Steepness = 0.4f;
			store.SetParent(made, terrain);
		}

		// The regions of a patch that stand, in order of their places, and what they are made of.
		//
		// @param from Every one of them with its key.
		std::vector<TerrainRegion> StandingOf(
			const ecs::Store &store,
			const EditedGround &edits,
			const EditedGround::Patch &patch,
			std::vector<std::pair<ecs::Entity, uint64_t>> &from
		) {
			std::vector<TerrainRegion> regions;
			for (const uint64_t id : patch.Standing) {
				const ecs::Entity entity{id};
				const TerrainRegion *const region = store.Get<TerrainRegion>(entity);
				from.emplace_back(entity, region->Key);
				// The second of two at one place counts for nothing, as in the world.
				if (edits.StandingAt(detail::PlaceOf(*region)) == entity && detail::BricksIn(*region) != 0)
					regions.push_back(*region);
			}
			std::ranges::sort(regions, {}, detail::PlaceOf);
			return regions;
		}

		// Puts what `StandingOf` gave into a pack in place of the instances.
		void PutAway(ecs::Store &store, EditedGround &edits, uint32_t number, detail::PackedPatch packed) {
			std::vector<ecs::Entity> took;
			if (!packed.Regions.empty()) {
				TerrainPack pack;
				pack.Patch = edits.Tree.KeyOf(number);
				pack.Regions = std::move(packed.Regions);
				pack.Bytes = std::make_shared<const TerrainPackBytes>(std::move(packed.Bytes));
				detail::SignPack(pack);
				const ecs::Entity made =
					store.CreateInstance(ecs::Classes::Find(PackClass()), PackClass().Text());
				if (made == ecs::NULL_ENTITY) return;
				store.Set(made, std::move(pack));
				store.SetParent(made, TerrainInstanceOf(store));
				// First, so that the patch never stands without anything and keeps its number.
				took.push_back(made);
			}
			for (const uint64_t id : edits.At(number).Standing) {
				took.push_back(ecs::Entity{id});
				store.DestroyInstance(ecs::Entity{id});
			}
			++edits.Pages.PutAwayTotal;
			edits.Took(store, took, false);
		}

		// Puts the regions of a pack into the world in its place.
		void
		TakeOut(ecs::Store &store, EditedGround &edits, uint32_t number, std::vector<TerrainRegion> regions) {
			const ecs::Entity pack = edits.At(number).Pack;
			const ecs::Entity terrain = TerrainInstanceOf(store);
			std::vector<ecs::Entity> took;
			for (TerrainRegion &region : regions) {
				// What stands was put there after the pack was made.
				if (edits.StandingAt(detail::PlaceOf(region)) != ecs::NULL_ENTITY) continue;
				const ecs::Entity made = MakeRegion(store, terrain, std::move(region));
				if (made != ecs::NULL_ENTITY) took.push_back(made);
			}
			store.DestroyInstance(pack);
			took.push_back(pack);
			++edits.Pages.Brought;
			edits.Took(store, took, false);
		}

		// The patches that stand and are longest without anybody near, until together they have
		// some bricks.
		std::vector<uint32_t>
		LongestAlone(EditedGround &edits, size_t bricks, std::span<const uint32_t> keep) {
			struct Row {
				uint64_t Wanted;
				detail::PatchKey Key;
				uint32_t Patch;
			};
			std::vector<Row> rows;
			for (const uint32_t number : edits.StandingPatches()) {
				const EditedGround::Patch &patch = edits.At(number);
				if (patch.Pack != ecs::NULL_ENTITY || patch.Busy || std::ranges::binary_search(keep, number))
					continue;
				rows.push_back({patch.Wanted, edits.Tree.KeyOf(number), number});
			}
			const auto later = [](const Row &one, const Row &other) {
				return std::tie(one.Wanted, one.Key) > std::tie(other.Wanted, other.Key);
			};
			// Only the first few of many are needed.
			std::ranges::make_heap(rows, later);
			std::vector<uint32_t> out;
			size_t found = 0;
			while (!rows.empty() && found < bricks && out.size() < MOST_TO_GO) {
				std::ranges::pop_heap(rows, later);
				out.push_back(rows.back().Patch);
				found += edits.At(rows.back().Patch).Bricks;
				rows.pop_back();
			}
			return out;
		}

		// Puts patches nobody is near into packs at once, until so many more bricks have room.
		//
		// @param keep Patches that stay, sorted.
		// @return False when there is no room for them.
		bool MakeRoom(ecs::Store &store, EditedGround &edits, size_t bricks, std::span<const uint32_t> keep) {
			while (edits.Bricks() + bricks > MAX_TERRAIN_BRICKS) {
				if (edits.Pages.Held || !detail::HasRoundGround(store)) return false;
				const std::vector<uint32_t> go =
					LongestAlone(edits, edits.Bricks() + bricks - MAX_TERRAIN_BRICKS, keep);
				if (go.empty()) return false;
				std::vector<std::vector<TerrainRegion>> regions;
				std::vector<std::pair<ecs::Entity, uint64_t>> from;
				for (const uint32_t number : go)
					regions.push_back(StandingOf(store, edits, edits.At(number), from));
				std::vector<detail::PackedPatch> packed(go.size());
				parallel::Jobs::For(
					go.size(),
					1,
					[&](size_t first, size_t last) {
						for (size_t index = first; index < last; ++index)
							packed[index] = detail::PackRegions(regions[index]);
					},
					2
				);
				for (size_t index = 0; index < go.size(); ++index)
					PutAway(store, edits, go[index], std::move(packed[index]));
			}
			return true;
		}

		// The patches some regions are in, sorted.
		std::vector<uint32_t> PatchesAt(const EditedGround &edits, std::span<const TerrainRegionKey> places) {
			std::vector<uint32_t> patches;
			for (const TerrainRegionKey &place : places)
				if (const uint32_t patch = edits.PatchAt(place);
					patch != EditedGround::NONE && (patches.empty() || patches.back() != patch))
					patches.push_back(patch);
			detail::SortOnce(patches);
			return patches;
		}

		VoxelPlace VoxelsOf(const world::WorldPoint &point, float voxel) {
			return {point.X / voxel, point.Y / voxel, point.Z / voxel};
		}

		std::vector<VoxelPlace> NearViewers(const ecs::Store &store, float voxel) {
			std::vector<VoxelPlace> places;
			for (const core::Vector3 &viewer : ViewerPositions(store))
				places.push_back(VoxelsOf(world::WorldPointOf(store, viewer), voxel));
			return places;
		}

		// Takes in the jobs that are due.
		void FinishJobs(ecs::Store &store, EditedGround &edits) {
			EditedGround::Paging &pages = edits.Pages;
			std::vector<EditedGround::Job> due;
			for (EditedGround::Job &job : pages.Jobs)
				if (job.Due <= pages.Call) due.push_back(std::move(job));
			std::erase_if(pages.Jobs, [&](const EditedGround::Job &job) { return job.Due <= pages.Call; });
			for (EditedGround::Job &job : due) {
				job.Scope->Join();
				// The patch may have gone or changed since, and then the work was for nothing.
				if (edits.Tree.Find(job.At) != job.Patch) continue;
				EditedGround::Patch &patch = edits.At(job.Patch);
				if (!patch.Busy) continue;
				patch.Busy = false;
				if (job.Pack != ecs::NULL_ENTITY) {
					if (patch.Pack != job.Pack || store.Get<TerrainPack>(job.Pack)->Key != job.PackKey ||
						edits.Bricks() + patch.PackedBricks > MAX_TERRAIN_BRICKS)
						continue;
					TakeOut(store, edits, job.Patch, job.Unpacked->Take());
					continue;
				}
				bool same = !pages.Held && patch.Wanted < job.Begun && patch.Pack == ecs::NULL_ENTITY &&
							patch.Standing.size() == job.From.size();
				for (size_t index = 0; same && index < job.From.size(); ++index)
					same = patch.Standing[index] == job.From[index].first.Id &&
						   edits.Find(job.From[index].first)->Key == job.From[index].second;
				if (same) PutAway(store, edits, job.Patch, job.Packed->Take());
			}
		}

		// Begins work on a patch that is taken in some calls later.
		EditedGround::Job &BeginJob(EditedGround &edits, uint32_t number, uint64_t calls) {
			EditedGround::Job &job = edits.Pages.Jobs.emplace_back();
			job.Patch = number;
			job.At = edits.Tree.KeyOf(number);
			job.Begun = edits.Pages.Call;
			job.Due = job.Begun + calls;
			job.Scope = std::make_unique<parallel::TaskScope>(
				"terrain edits", parallel::TaskLane::Background, core::ProfileCategory::Terrain
			);
			edits.At(number).Busy = true;
			return job;
		}

		// @return The regions that come.
		size_t Unpack(ecs::Store &store, EditedGround &edits, uint32_t number, uint64_t calls) {
			const ecs::Entity entity = edits.At(number).Pack;
			const TerrainPack pack = *store.Get<TerrainPack>(entity);
			EditedGround::Job &job = BeginJob(edits, number, calls);
			job.Pack = entity;
			job.PackKey = pack.Key;
			job.Unpacked = job.Scope->Start("terrain.unpack", [pack] { return detail::UnpackRegions(pack); });
			return pack.Regions.size();
		}

		// @return The regions that go, none where there is nothing to pack.
		size_t Pack(ecs::Store &store, EditedGround &edits, uint32_t number, uint64_t calls) {
			const EditedGround::Patch &patch = edits.At(number);
			if (patch.Standing.empty() || patch.Pack != ecs::NULL_ENTITY || patch.Busy ||
				patch.Wanted >= edits.Pages.Call)
				return 0;
			const size_t count = patch.Standing.size();
			std::vector<std::pair<ecs::Entity, uint64_t>> from;
			std::vector<TerrainRegion> regions = StandingOf(store, edits, patch, from);
			EditedGround::Job &job = BeginJob(edits, number, calls);
			job.From = std::move(from);
			job.Packed = job.Scope->Start("terrain.pack", [regions = std::move(regions)] {
				return detail::PackRegions(regions);
			});
			return count;
		}

		// Bricks there will be when all that was begun has come.
		size_t BricksToCome(EditedGround &edits) {
			size_t bricks = edits.Bricks();
			for (const EditedGround::Job &job : edits.Pages.Jobs)
				if (job.Pack != ecs::NULL_ENTITY && edits.Tree.Find(job.At) == job.Patch)
					bricks += edits.At(job.Patch).PackedBricks;
			return bricks;
		}

		// Begins to move the next patches of the lists.
		void StartJobs(ecs::Store &store, EditedGround &edits) {
			EditedGround::Paging &pages = edits.Pages;
			size_t bricks = BricksToCome(edits);
			for (size_t moved = 0; moved < MOVED_REGIONS && !pages.Bring.empty();) {
				const uint32_t number = pages.Bring.front();
				const EditedGround::Patch &patch = edits.At(number);
				if (patch.Pack == ecs::NULL_ENTITY || patch.Busy) {
					pages.Bring.pop_front();
					continue;
				}
				// It waits until others have gone.
				if (bricks + patch.PackedBricks > MAX_TERRAIN_BRICKS) break;
				pages.Bring.pop_front();
				bricks += patch.PackedBricks;
				moved += Unpack(store, edits, number, JOB_CALLS);
			}
			for (size_t moved = 0; moved < MOVED_REGIONS && !pages.PutAway.empty();) {
				const uint32_t number = pages.PutAway.front();
				pages.PutAway.pop_front();
				moved += Pack(store, edits, number, JOB_CALLS);
			}
		}

		// Makes the lists of what to bring and what to put away from what was seen.
		void DecidePatches(EditedGround &edits, float voxel) {
			EditedGround::Paging &pages = edits.Pages;
			struct Row {
				double Away;
				detail::PatchKey Key;
				uint32_t Patch;
			};
			std::vector<Row> rows, bring;
			size_t wanted = 0;
			for (const uint32_t number : pages.Near) {
				const EditedGround::Patch &patch = edits.At(number);
				const bool packed = patch.Pack != ecs::NULL_ENTITY;
				// It went while the others were looked round for.
				if (!packed && patch.Standing.empty()) continue;
				wanted += patch.Bricks + patch.PackedBricks;
				const double away = pages.Away[number];
				rows.push_back({packed ? away : away * STAYS, edits.Tree.KeyOf(number), number});
			}
			const auto nearer = [](const Row &one, const Row &other) {
				return std::tie(one.Away, one.Key) < std::tie(other.Away, other.Key);
			};
			// More than there is room for. What is under somebody's feet goes before a large
			// crater far away, which may come in part.
			const bool crowded = wanted > TERRAIN_BRICKS_KEPT;
			const double close = TERRAIN_EDITS_NEAR / voxel;
			if (crowded) std::ranges::sort(rows, nearer);
			size_t taken = 0, coming = 0;
			for (const Row &row : rows) {
				EditedGround::Patch &patch = edits.At(row.Patch);
				taken += patch.Bricks + patch.PackedBricks;
				// What is close to somebody is brought whatever this says.
				if (taken > (row.Away <= close ? MAX_TERRAIN_BRICKS : TERRAIN_BRICKS_KEPT)) break;
				patch.Wanted = std::max(patch.Wanted, pages.Call);
				if (patch.Pack == ecs::NULL_ENTITY || patch.Busy) continue;
				coming += patch.PackedBricks;
				bring.push_back(row);
			}
			if (!crowded) std::ranges::sort(bring, nearer);
			pages.Bring.clear();
			for (const Row &row : bring)
				pages.Bring.push_back(row.Patch);
			pages.PutAway.clear();
			if (edits.Bricks() + coming <= TERRAIN_BRICKS_KEPT) return;
			size_t over = edits.Bricks() + coming - TERRAIN_BRICKS_KEPT;
			for (const uint32_t number : LongestAlone(edits, over, {})) {
				const EditedGround::Patch &patch = edits.At(number);
				// Those that somebody sees go only for others that are nearer.
				if (patch.Wanted >= pages.Call) break;
				pages.PutAway.push_back(number);
			}
		}

		// Looks round for the next few viewers, and decides once all had their turn.
		void LookRound(ecs::Store &store, EditedGround &edits, const SmoothTerrain &settings) {
			EditedGround::Paging &pages = edits.Pages;
			if (pages.Viewers.empty()) {
				if (pages.Call < pages.NextLook) return;
				pages.Viewers = NearViewers(store, settings.VoxelSize);
				std::vector<world::InterestSource> sources;
				AppendSimulationInterest(store, StreamingSettingsOf(store), true, sources);
				for (const world::InterestSource &source : sources)
					pages.Viewers.push_back(
						VoxelsOf(world::WorldPointOf(store, source.Position), settings.VoxelSize)
					);
				detail::SortOnce(pages.Viewers);
				const bool idle = pages.Jobs.empty() && pages.Bring.empty() && pages.PutAway.empty();
				if (idle && pages.SettledChange == edits.NextChange() &&
					std::ranges::equal(pages.Viewers, pages.Settled, [](const auto &now, const auto &before) {
						return Between(now, before) < SETTLED_VOXELS;
					})) {
					pages.Viewers.clear();
					pages.NextLook = pages.Call + LOOK_CALLS;
					return;
				}
				pages.Settled = pages.Viewers;
				pages.SettledChange = edits.NextChange();
				pages.Looked = 0;
				pages.Near.clear();
				std::ranges::fill(pages.Away, UNSEEN);
			}
			pages.Away.resize(edits.Tree.Numbers(), UNSEEN);
			const double seen = TerrainEditSeenFrom(1.0, settings.Detail);
			for (size_t cubes = 0; pages.Looked < pages.Viewers.size() && cubes < PAGED_CUBES; ++pages.Looked)
				cubes += edits.Tree.EachNear(
					pages.Viewers[pages.Looked], seen, 1.0, [&](uint32_t patch, double, double away) {
						if (pages.Away[patch] == UNSEEN) pages.Near.push_back(patch);
						pages.Away[patch] = std::min(pages.Away[patch], float(away));
					}
				);
			if (pages.Looked < pages.Viewers.size()) return;
			DecidePatches(edits, settings.VoxelSize);
			pages.Viewers.clear();
			pages.NextLook = pages.Call + LOOK_CALLS;
		}

		// Leaves out of what is awaited what has come.
		void ListAwaited(EditedGround &edits) {
			EditedGround::Paging &pages = edits.Pages;
			pages.Awaited.clear();
			std::erase_if(pages.Closest, [&](uint32_t number) {
				return edits.At(number).Pack == ecs::NULL_ENTITY;
			});
			for (const uint32_t number : pages.Closest)
				if (!edits.At(number).Refused) pages.Awaited.push_back(edits.Tree.KeyOf(number));
			std::ranges::sort(pages.Awaited);
		}

		// Begins to bring what is close to somebody. They are held meanwhile (`StepPlanetWait`), so
		// it goes before everything else and what nobody is near makes room for it.
		void BringClose(ecs::Store &store, EditedGround &edits) {
			EditedGround::Paging &pages = edits.Pages;
			const size_t coming = BricksToCome(edits);
			size_t bricks = coming, moved = 0, wanted = coming;
			std::vector<uint32_t> close = pages.Closest;
			std::ranges::sort(close);
			bool full = false;
			for (const uint32_t number : pages.Closest) {
				EditedGround::Patch &patch = edits.At(number);
				if (patch.Pack == ecs::NULL_ENTITY || patch.Busy) continue;
				wanted += patch.PackedBricks;
				full |= bricks + patch.PackedBricks > MAX_TERRAIN_BRICKS;
				if (full || moved >= CLOSE_REGIONS) continue;
				patch.Refused = false;
				bricks += patch.PackedBricks;
				++pages.Waited;
				moved += Unpack(store, edits, number, CLOSE_CALLS);
			}
			// Room for the last of them is made while the first come.
			size_t leaving = 0;
			for (const EditedGround::Job &job : pages.Jobs)
				if (job.Pack == ecs::NULL_ENTITY && edits.Tree.Find(job.At) == job.Patch)
					leaving += edits.At(job.Patch).Bricks;
			if (wanted <= MAX_TERRAIN_BRICKS + leaving) return;
			size_t gone = 0;
			if (!pages.Held)
				for (const uint32_t number :
					 LongestAlone(edits, wanted - MAX_TERRAIN_BRICKS - leaving, close)) {
					if (gone >= CLOSE_LEAVING) break;
					gone += Pack(store, edits, number, CLOSE_CALLS);
				}
			if (!full || leaving + gone != 0) return;
			// Everything that stands is close to somebody.
			if (!pages.ToldFull)
				ENGINE_WARN(
					"terrain: no room for {} edited bricks beside the {} that are there",
					wanted - coming,
					edits.Bricks()
				);
			pages.ToldFull = true;
			for (const uint32_t number : pages.Closest) {
				EditedGround::Patch &patch = edits.At(number);
				patch.Refused |= patch.Pack != ecs::NULL_ENTITY && !patch.Busy;
			}
			ListAwaited(edits);
		}

		// Lays packs that are still in memory on the disk.
		void LayDown(ecs::Store &store, EditedGround &edits, world::CellSpill &spill) {
			std::deque<ecs::Entity> &waiting = edits.Pages.Unlaid;
			for (size_t count = 0; count < LAID_PACKS && !waiting.empty() && spill.Accepts(); ++count) {
				const ecs::Entity entity = waiting.front();
				waiting.pop_front();
				const TerrainPack *const held =
					store.Alive(entity) ? store.Get<TerrainPack>(entity) : nullptr;
				std::vector<std::byte> bytes;
				if (held == nullptr || held->Bytes == nullptr || held->Bytes->OnDisk() ||
					!held->Bytes->Read(bytes))
					continue;
				TerrainPack laid = *held;
				laid.Bytes = std::make_shared<const TerrainPackBytes>(std::move(bytes), &spill);
				if (!laid.Bytes->OnDisk()) continue;
				store.Set(entity, std::move(laid));
				edits.Took(store, std::array{entity}, false);
			}
		}

		// Brings all of it back into a world whose planet was taken away.
		void BringAll(ecs::Store &store, EditedGround &edits) {
			std::vector<uint32_t> patches;
			size_t bricks = edits.Bricks(), regions = 0;
			for (const auto &[entity, number] : edits.Packs) {
				bricks += edits.At(number).PackedBricks;
				if (bricks > MAX_TERRAIN_BRICKS || regions >= MOVED_REGIONS) break;
				regions += edits.RowsOf(ecs::Entity{entity}).size();
				patches.push_back(number);
			}
			detail::SortOnce(patches);
			detail::BringPatches(store, edits, patches);
			if (!patches.empty() || edits.Pages.ToldFull) return;
			edits.Pages.ToldFull = true;
			ENGINE_WARN(
				"terrain: flat ground has room for {} edited bricks, so {} of what was a planet's stay "
				"packed",
				MAX_TERRAIN_BRICKS,
				edits.PackedBricks
			);
		}

		void BringBox(ecs::Store &store, EditedGround &edits, const VoxelPlace &low, const VoxelPlace &high) {
			std::vector<uint32_t> packed;
			edits.Tree.EachIn(low, high, [&](uint32_t patch) {
				if (edits.At(patch).Pack != ecs::NULL_ENTITY) packed.push_back(patch);
			});
			detail::BringPatches(store, edits, packed);
		}
	}

	double TerrainEditSeenFrom(double size, double detail) {
		// Cells are so many times smaller than their distance: a chunk is drawn finer from
		// nearer than `detail` times its side. A thing as wide as one cell is a dent of about eight
		// pixels in a picture 1080 high, and one half as wide is mostly not in the mesh at all.
		return size * detail * TERRAIN_CHUNK_CELLS;
	}

	std::string TerrainRegionName(const TerrainRegionKey &key) {
		std::string name = std::to_string(key.X) + ',' + std::to_string(key.Y) + ',' + std::to_string(key.Z);
		if (key.Matter == TerrainMatter::Water) name += ",water";
		return name;
	}

	std::optional<TerrainRegionKey> ParseTerrainRegionName(std::string_view name) {
		TerrainRegionKey key;
		if (name.ends_with(",water")) {
			key.Matter = TerrainMatter::Water;
			name.remove_suffix(6);
		}
		const char *at = name.data();
		const char *const end = at + name.size();
		for (int32_t *const part : {&key.X, &key.Y, &key.Z}) {
			if (part != &key.X && (at == end || *at++ != ',')) return std::nullopt;
			const auto [next, fault] = std::from_chars(at, end, *part);
			if (fault != std::errc{}) return std::nullopt;
			at = next;
		}
		// One name for one region, so `01` and `-0` are none.
		if (at != end || !detail::InLattice(key)) return std::nullopt;
		std::string written = TerrainRegionName(key);
		if (key.Matter == TerrainMatter::Water) written.resize(written.size() - 6);
		return written == name ? std::optional(key) : std::nullopt;
	}

	double detail::AwayFromPatch(const PatchKey &key, const std::array<double, 3> &voxel) {
		constexpr double SIDE = double(TERRAIN_PATCH) * TERRAIN_REGION * TERRAIN_BRICK;
		std::array<double, 3> away{};
		for (size_t axis = 0; axis < 3; ++axis) {
			const double low = key[axis] * SIDE;
			away[axis] = std::max({low - voxel[axis], voxel[axis] - low - SIDE, 0.0});
		}
		return std::sqrt(away[0] * away[0] + away[1] * away[1] + away[2] * away[2]);
	}

	void detail::LookClose(ecs::Store &store, EditedGround &edits) {
		EditedGround::Paging &pages = edits.Pages;
		if (edits.Packs.empty()) {
			pages.Closest.clear();
			pages.Awaited.clear();
			return;
		}
		const float voxel = SmoothTerrainSettings(store).VoxelSize;
		const std::vector<VoxelPlace> viewers = NearViewers(store, voxel);
		const bool all = !pages.Awaited.empty() || pages.ClosePacks != edits.PacksMade ||
						 pages.Close.size() != viewers.size();
		if (all) {
			pages.Close = viewers;
			pages.Closest.clear();
		}
		// Those that found no room are all that is left of the time before.
		std::erase_if(pages.Closest, [&](uint32_t number) {
			return edits.At(number).Pack == ecs::NULL_ENTITY || !edits.At(number).Refused;
		});
		struct Row {
			double Away;
			PatchKey Key;
			uint32_t Patch;
			size_t Turn;
		};
		const double reach = TERRAIN_EDITS_NEAR / voxel + SETTLED_VOXELS;
		std::vector<Row> found;
		for (size_t index = 0; index < viewers.size(); ++index) {
			const VoxelPlace &place = viewers[index];
			if (!all && Between(place, pages.Close[index]) < SETTLED_VOXELS) continue;
			pages.Close[index] = place;
			const size_t first = found.size();
			edits.Tree.EachIn(
				{place[0] - reach, place[1] - reach, place[2] - reach},
				{place[0] + reach, place[1] + reach, place[2] + reach},
				[&](uint32_t number) {
					const double away = edits.Tree.Away(number, place);
					if (away > reach) return;
					// The call that this one is for may be the next.
					EditedGround::Patch &patch = edits.At(number);
					patch.Wanted = pages.Call + 1;
					if (edits.Bricks() + patch.PackedBricks <= MAX_TERRAIN_BRICKS) patch.Refused = false;
					if (patch.Pack != ecs::NULL_ENTITY)
						found.push_back({away, edits.Tree.KeyOf(number), number, 0});
				}
			);
			const auto mine = std::span(found).subspan(first);
			std::ranges::sort(mine, {}, [](const Row &row) { return std::tie(row.Away, row.Key); });
			for (size_t turn = 0; turn < mine.size(); ++turn)
				mine[turn].Turn = turn;
		}
		pages.ClosePacks = edits.PacksMade;
		pages.Awaited.clear();
		if (found.empty()) return;
		std::ranges::sort(found, {}, [](const Row &row) { return std::tie(row.Turn, row.Away, row.Key); });
		std::vector<uint8_t> listed(edits.Tree.Numbers(), 0);
		for (const uint32_t number : pages.Closest)
			listed[number] = 1;
		for (const Row &row : found)
			if (!std::exchange(listed[row.Patch], uint8_t(1))) pages.Closest.push_back(row.Patch);
		ListAwaited(edits);
	}

	bool detail::AwaitsEditsAt(const EditedGround &edits, const std::array<double, 3> &voxel, double beside) {
		constexpr double SIDE = double(TERRAIN_PATCH) * TERRAIN_REGION * TERRAIN_BRICK;
		if (edits.Pages.Awaited.empty()) return false;
		PatchKey low{}, high{}, at{};
		for (size_t axis = 0; axis < 3; ++axis) {
			// No ground is out there, and no number of a patch.
			if (!(std::abs(voxel[axis]) < double(detail::MAXIMUM_REGION) * TERRAIN_REGION * TERRAIN_BRICK))
				return false;
			low[axis] = int32_t(std::floor((voxel[axis] - beside) / SIDE));
			high[axis] = int32_t(std::floor((voxel[axis] + beside) / SIDE));
		}
		for (at[0] = low[0]; at[0] <= high[0]; ++at[0])
			for (at[1] = low[1]; at[1] <= high[1]; ++at[1])
				for (at[2] = low[2]; at[2] <= high[2]; ++at[2])
					if (std::ranges::binary_search(edits.Pages.Awaited, at)) return true;
		return false;
	}

	uint64_t detail::AwaitedSignature(const EditedGround &edits) {
		uint64_t key = 0;
		for (const PatchKey &place : edits.Pages.Awaited)
			for (const int32_t part : place)
				key = TerrainMix(key, uint32_t(part)) | 1;
		return key;
	}

	bool detail::HasRoundGround(const ecs::Store &store) {
		return HasSmoothTerrain(store) && PlanetsOf(store).Any();
	}

	void detail::BringPatches(ecs::Store &store, EditedGround &edits, std::span<const uint32_t> patches) {
		std::vector<uint32_t> keep(patches.begin(), patches.end());
		detail::SortOnce(keep);
		std::vector<uint32_t> coming;
		std::vector<TerrainPack> packs;
		size_t room = 0;
		// In one go where it can be, so that those that leave are packed on every thread. The same
		// ones would leave one after the other.
		size_t all = 0;
		for (const uint32_t number : keep)
			if (edits.At(number).Pack != ecs::NULL_ENTITY) all += edits.At(number).PackedBricks;
		(void)MakeRoom(store, edits, all, keep);
		for (const uint32_t number : patches) {
			const ecs::Entity pack = edits.At(number).Pack;
			const size_t bricks = edits.At(number).PackedBricks;
			if (pack == ecs::NULL_ENTITY) continue;
			if (!MakeRoom(store, edits, room + bricks, keep)) {
				if (!edits.Pages.ToldFull)
					ENGINE_WARN(
						"terrain: no room for {} edited bricks beside the {} that are there",
						bricks,
						edits.Bricks()
					);
				edits.Pages.ToldFull = true;
				break;
			}
			room += bricks;
			coming.push_back(number);
			packs.push_back(*store.Get<TerrainPack>(pack));
		}
		std::vector<std::vector<TerrainRegion>> regions(coming.size());
		parallel::Jobs::For(
			coming.size(),
			1,
			[&](size_t first, size_t last) {
				for (size_t index = first; index < last; ++index)
					regions[index] = UnpackRegions(packs[index]);
			},
			2
		);
		for (size_t index = 0; index < coming.size(); ++index) {
			edits.At(coming[index]).Busy = false;
			TakeOut(store, edits, coming[index], std::move(regions[index]));
		}
	}

	void
	detail::BringRegions(ecs::Store &store, EditedGround &edits, std::span<const TerrainRegionKey> places) {
		BringPatches(store, edits, PatchesAt(edits, places));
	}

	const char *detail::PutRegions(ecs::Store &store, std::vector<TerrainRegion> regions, bool tells) {
		if (store.AdoptOnly()) return "only the server's world may be edited";
		const ecs::Entity terrain = TerrainInstanceOf(store);
		if (terrain == ecs::NULL_ENTITY || !ecs::Classes::Find(RegionClass()).IsValid())
			return "the world has no Terrain";
		EditedGround &edits = EditedGround::Of(store);
		std::vector<TerrainRegionKey> places;
		for (const TerrainRegion &region : regions)
			places.push_back(PlaceOf(region));
		const std::vector<uint32_t> touched = PatchesAt(edits, places);
		BringPatches(store, edits, touched);

		// What is there more of afterwards.
		size_t more = 0, less = 0;
		for (const TerrainRegion &region : regions) {
			const ecs::Entity held = edits.StandingAt(PlaceOf(region));
			const size_t was = held != ecs::NULL_ENTITY ? edits.Find(held)->Bricks : 0;
			const size_t now = BricksIn(region);
			(now > was ? more : less) += now > was ? now - was : was - now;
		}
		more -= std::min(more, less);
		constexpr const char *FULL = "the world has as many edits as it can hold";
		if (edits.Bricks() + edits.PackedBricks + more > MAX_PACKED_TERRAIN_BRICKS) return FULL;
		if (!MakeRoom(store, edits, more, touched)) return FULL;

		std::vector<ecs::Entity> took;
		bool paints = false;
		for (TerrainRegion &region : regions) {
			const ecs::Entity held = edits.StandingAt(PlaceOf(region));
			const bool empty = BricksIn(region) == 0;
			if (held != ecs::NULL_ENTITY) {
				if (!empty && region.Key == edits.Find(held)->Key) continue;
				if (empty)
					store.DestroyInstance(held);
				else
					store.Set(held, std::move(region));
				took.push_back(held);
				continue;
			}
			if (empty) continue;
			paints |= region.Matter == TerrainMatter::Water;
			const ecs::Entity made = MakeRegion(store, terrain, std::move(region));
			if (made == ecs::NULL_ENTITY) break;
			took.push_back(made);
		}
		edits.Took(store, took, tells);
		if (paints) EnsurePaintedBody(store, terrain);
		return nullptr;
	}

	void PageTerrainEdits(ecs::Store &store, world::CellSpill *spill) {
		if (store.AdoptOnly()) return;
		EditedGround &edits = EditedGround::Of(store);
		EditedGround::Paging &pages = edits.Pages;
		++pages.Call;
		if (edits.Packs.empty() && pages.Jobs.empty() && edits.Bricks() <= TERRAIN_BRICKS_KEPT) return;
		ENGINE_PROFILE_CAT("page terrain edits", core::ProfileCategory::Terrain);
		ENGINE_DELTA("scene.terrain.edits.page");
		if (!detail::HasRoundGround(store)) {
			// The work under way is for a planet that is gone.
			pages.Jobs.clear();
			if (!edits.Packs.empty()) BringAll(store, edits);
			return;
		}
		const SmoothTerrain settings = SmoothTerrainSettings(store);
		if (!std::exchange(pages.LookedClose, false)) detail::LookClose(store, edits);
		FinishJobs(store, edits);
		if (!pages.Awaited.empty()) {
			ListAwaited(edits);
			BringClose(store, edits);
		}
		if (!pages.Held) {
			LookRound(store, edits, settings);
			// The tick has its hands full with what somebody is held for.
			if (pages.Awaited.empty()) StartJobs(store, edits);
		}
		if (spill != nullptr) LayDown(store, edits, *spill);
		core::Metrics::SetGauge("scene.terrain_edits.bricks", double(edits.Bricks()));
		core::Metrics::SetGauge("scene.terrain_edits.packed_bricks", double(edits.PackedBricks));
	}

	void BringTerrainEdits(
		ecs::Store &store, const std::array<double, 3> &low, const std::array<double, 3> &high
	) {
		if (store.AdoptOnly()) return;
		detail::LandEditsIn(store, low, high);
		EditedGround &edits = EditedGround::Of(store);
		if (edits.Packs.empty()) return;
		const float voxel = SmoothTerrainSettings(store).VoxelSize;
		// A slope is read from the samples two voxels to each side.
		constexpr double ROUND = 2.0;
		VoxelPlace from, to;
		for (size_t axis = 0; axis < 3; ++axis) {
			from[axis] = low[axis] / voxel - ROUND;
			to[axis] = high[axis] / voxel + ROUND;
		}
		BringBox(store, edits, from, to);
	}

	void BringTerrainEditsAlong(
		ecs::Store &store, const std::array<double, 3> &from, const core::Vector3 &way, double reach
	) {
		if (store.AdoptOnly() ||
			(EditedGround::Of(store).Packs.empty() && store.CountMatching<TerrainLateEdits>() == 0))
			return;
		const std::array<double, 3> along{way.X, way.Y, way.Z};
		// In boxes of so many metres, for a slanted line goes through few patches of the box
		// round all of it.
		const double step = 256.0 * SmoothTerrainSettings(store).VoxelSize;
		const double far = std::clamp(reach, 0.0, double(MAXIMUM_TERRAIN_HORIZON));
		for (double at = 0.0; at <= far; at += step) {
			std::array<double, 3> low, high;
			for (size_t axis = 0; axis < 3; ++axis) {
				const double one = from[axis] + along[axis] * at;
				const double other = from[axis] + along[axis] * std::min(at + step, far);
				low[axis] = std::min(one, other);
				high[axis] = std::max(one, other);
			}
			BringTerrainEdits(store, low, high);
		}
	}

	void HoldTerrainEdits(ecs::Store &store, bool held) {
		EditedGround::Of(store).Pages.Held = held;
	}

	std::vector<TerrainRegionKey> EditedTerrainRegions(ecs::Store &store) {
		LandTerrainEdits(store);
		return EditedGround::Of(store).Everything();
	}

	bool ReadTerrainRegion(ecs::Store &store, const TerrainRegionKey &key, std::vector<std::byte> &out) {
		LandTerrainEdits(store);
		EditedGround &edits = EditedGround::Of(store);
		if (const ecs::Entity held = edits.StandingAt(key); held != ecs::NULL_ENTITY) {
			const TerrainRegion &region = *store.Get<TerrainRegion>(held);
			if (detail::BricksIn(region) == 0) return false;
			out = detail::PackRegion(region);
			return true;
		}
		const uint32_t patch = edits.PatchAt(key);
		if (patch == EditedGround::NONE || edits.At(patch).Pack == ecs::NULL_ENTITY) return false;
		const TerrainPack &pack = *store.Get<TerrainPack>(edits.At(patch).Pack);
		const auto row = std::ranges::lower_bound(pack.Regions, key, {}, &TerrainPack::Region::Place);
		if (row == pack.Regions.end() || row->Place != key) return false;
		const std::vector<std::byte> *const bytes = edits.BytesOf(pack);
		if (bytes == nullptr || size_t(row->Offset) + row->Size > bytes->size()) return false;
		const auto first = bytes->begin() + std::ptrdiff_t(row->Offset);
		out.assign(first, first + std::ptrdiff_t(row->Size));
		return true;
	}

	const char *
	WriteTerrainRegion(ecs::Store &store, const TerrainRegionKey &key, std::span<const std::byte> bytes) {
		if (!detail::InLattice(key)) return "it is outside the ground";
		LandTerrainEdits(store);
		TerrainRegion region;
		if (bytes.empty()) {
			region.X = key.X, region.Y = key.Y, region.Z = key.Z, region.Matter = key.Matter;
		} else {
			if (const char *const fault = detail::UnpackRegion(bytes, region)) return fault;
			if (detail::PlaceOf(region) != key) return "its bytes are those of another region";
		}
		return detail::PutRegions(store, {std::move(region)}, false);
	}

	bool ClearTerrainEdits(ecs::Store &store, TerrainMatter matter) {
		if (store.AdoptOnly()) return false;
		LandTerrainEdits(store);
		EditedGround &edits = EditedGround::Of(store);
		std::vector<ecs::Entity> took;
		std::vector<ecs::Entity> packs;
		for (const auto &[entity, number] : edits.Packs)
			packs.push_back(ecs::Entity{entity});
		for (const ecs::Entity entity : packs) {
			TerrainPack pack = *store.Get<TerrainPack>(entity);
			const auto goes = [&](const TerrainPack::Region &row) { return row.Place.Matter == matter; };
			if (std::ranges::none_of(pack.Regions, goes)) continue;
			took.push_back(entity);
			const std::vector<std::byte> *const bytes = edits.BytesOf(pack);
			if (bytes == nullptr || std::ranges::all_of(pack.Regions, goes)) {
				store.DestroyInstance(entity);
				continue;
			}
			// The other matter of the patch stays packed as it is.
			std::vector<std::byte> stays;
			std::erase_if(pack.Regions, goes);
			for (TerrainPack::Region &row : pack.Regions) {
				const auto first = bytes->begin() + std::ptrdiff_t(row.Offset);
				row.Offset = uint32_t(stays.size());
				stays.insert(stays.end(), first, first + std::ptrdiff_t(row.Size));
			}
			pack.Bytes = std::make_shared<const TerrainPackBytes>(std::move(stays));
			detail::SignPack(pack);
			store.Set(entity, std::move(pack));
		}
		store.Each<const TerrainRegion>([&](ecs::Entity entity, const TerrainRegion &region) {
			if (region.Matter == matter) took.push_back(entity);
		});
		for (const ecs::Entity entity : took)
			if (store.Alive(entity) && store.Has<TerrainRegion>(entity)) store.DestroyInstance(entity);
		edits.Took(store, took, true);
		return !took.empty();
	}

	uint64_t NextTerrainRegionChange(const ecs::Store &store) {
		const auto *held = store.Resource<detail::TerrainGathered>();
		if (held == nullptr || held->Edits == nullptr) return 1;
		return held->Edits->FirstTold + held->Edits->Told.size();
	}

	void
	TakeTerrainRegionChanges(const ecs::Store &store, uint64_t &next, std::vector<TerrainRegionKey> &out) {
		out.clear();
		const uint64_t end = NextTerrainRegionChange(store);
		if (next < end) {
			const EditedGround &edits = *store.Resource<detail::TerrainGathered>()->Edits;
			const uint64_t skip = std::max(next, edits.FirstTold) - edits.FirstTold;
			out.assign(edits.Told.begin() + std::ptrdiff_t(skip), edits.Told.end());
			std::ranges::sort(out);
			const auto twice = std::ranges::unique(out);
			out.erase(twice.begin(), twice.end());
		}
		next = end;
	}

	TerrainEditsStatistics TerrainEditsStatisticsOf(ecs::Store &store) {
		const EditedGround &edits = EditedGround::Of(store);
		return {
			.Bricks = edits.Bricks(),
			.Regions = edits.StandingRegions,
			.PackedBricks = edits.PackedBricks,
			.PackedRegions = edits.PackedRegions,
			.Packs = edits.Packs.size(),
			.PackedBytes = edits.PackedBytes,
			.Brought = edits.Pages.Brought,
			.Packed = edits.Pages.PutAwayTotal,
			.Waited = edits.Pages.Waited,
		};
	}
}
