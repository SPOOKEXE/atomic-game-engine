#include "TerrainChunks.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <numeric>
#include <tuple>
#include <utility>

namespace engine::render {
	namespace {
		// The first set of a world is coarse, so there is ground to stand on while
		// the fine one is made.
		constexpr float FIRST_DETAIL = 1.0f;
		// Metres round an eye that has just come to a planet that are as fine as they ever get in the
		// second set, whose rest is as coarse as the first. Over 160 m up it is five quarters of the way
		// down, and nothing is near an eye that is kilometres up.
		constexpr double FIRST_NEAR = 200.0, NOTHING_NEAR = 4096.0;

		// Metres of one frame from which on an eye was put somewhere and has not flown there.
		constexpr double LEAP = 256.0;
		double Between(const std::array<double, 3> &one, const std::array<double, 3> &two) {
			return std::hypot(one[0] - two[0], one[1] - two[1], one[2] - two[2]);
		}
		// Cells past a chunk that its vertices read, and so where a brick counts.
		constexpr int32_t EDIT_REACH = 2 * scene::TerrainColumn::MARGIN;

		// Nanoseconds a frame gives to letting old meshes go.
		constexpr uint64_t LETTING_GO = 300'000;
		// Old meshes that may wait for that. With more, a frame lets go of all above: a fast eye
		// leaves them behind quicker than a slow machine gets to them, and each has room on the
		// device.
		constexpr size_t MOST_LEAVING = 1024;
		// Columns whose heights are kept: under 2 MiB.
		constexpr size_t KEPT_HEIGHTS = 256;

		// Tasks a set may have under way. The workers take those of all views in the order they
		// were started, so the first chunks of a view wait for no more than this of any other's.
		constexpr size_t MOST_MESHING = 64;

		// Empties a vector and gives its memory back, which `= {}` and `clear` keep.
		template <class Item> void LetGoOf(std::vector<Item> &items) {
			std::vector<Item>().swap(items);
		}

		double ChunkSide(const scene::TerrainChunkKey &key, float voxel) {
			return double(scene::TERRAIN_CHUNK_CELLS) * scene::TerrainCellSize(voxel, key.Level);
		}

		// How far a chunk's box is from a place, along the axis it is furthest on.
		double ChunkAway(const scene::TerrainChunkKey &key, float voxel, const std::array<double, 3> &eye) {
			const double side = ChunkSide(key, voxel);
			const std::array<double, 3> low = scene::TerrainChunkCorner(key, voxel);
			double away = 0.0;
			for (size_t axis = 0; axis < 3; ++axis)
				away = std::max({away, low[axis] - eye[axis], eye[axis] - (low[axis] + side)});
			return away;
		}

		struct ChunkKeyHash {
			size_t operator()(const scene::TerrainChunkKey &key) const {
				uint64_t hash = scene::TerrainMix(uint32_t(key.X), uint32_t(key.Y));
				return size_t(scene::TerrainMix(hash, uint64_t(uint32_t(key.Z)) << 8 | key.Level));
			}
		};
	}

	struct TerrainEditSums {
		std::mutex Guard;
		std::shared_ptr<const scene::TerrainVolume> Volume;
		// A sum, so one brick can be taken out again. A chunk no brick is near has none.
		std::unordered_map<scene::TerrainChunkKey, uint64_t, ChunkKeyHash> Sums;
		// Another number whenever a chunk gets its first edit or loses its last.
		uint64_t Places = 0;
		uint8_t Levels = scene::TERRAIN_FLAT_LEVELS;

		// Takes in what differs between the volume it knows and this one.
		//
		// @param levels Coarser chunks have none.
		void Follow(const std::shared_ptr<const scene::TerrainVolume> &volume, uint8_t levels) {
			if (levels != Levels) {
				Levels = levels;
				Sums.clear();
				Volume.reset();
				++Places;
			}
			if (volume == Volume) return;
			static const scene::TerrainVolume NONE;
			scene::EachTerrainDifference(
				Volume != nullptr ? *Volume : NONE,
				volume != nullptr ? *volume : NONE,
				[&](const scene::TerrainPlacedBrick *before, const scene::TerrainPlacedBrick *after) {
					if (before != nullptr) Add(*before, false);
					if (after != nullptr) Add(*after, true);
				}
			);
			Volume = volume;
		}

		void Add(const scene::TerrainPlacedBrick &brick, bool in) {
			const uint64_t place = scene::TerrainMix(
				scene::TerrainMix(uint32_t(brick.Key.X), uint32_t(brick.Key.Y)), uint32_t(brick.Key.Z)
			);
			const uint64_t part = scene::TerrainMix(place, brick.Signature);
			for (uint8_t level = 0; level < Levels; ++level) {
				const int64_t side = int64_t(scene::TERRAIN_CHUNK_CELLS) << level;
				const int64_t margin = int64_t(EDIT_REACH) << level;
				const auto range = [&](int32_t key) {
					const int64_t low = int64_t(key) * scene::TERRAIN_BRICK;
					const auto chunk = [side](int64_t corner) {
						return int32_t(corner >= 0 ? corner / side : -((-corner + side - 1) / side));
					};
					return std::pair{chunk(low - margin), chunk(low + scene::TERRAIN_BRICK + margin)};
				};
				const auto [x0, x1] = range(brick.Key.X);
				const auto [y0, y1] = range(brick.Key.Y);
				const auto [z0, z1] = range(brick.Key.Z);
				for (int32_t z = z0; z <= z1; ++z)
					for (int32_t y = y0; y <= y1; ++y)
						for (int32_t x = x0; x <= x1; ++x) {
							const auto [at, first] = Sums.try_emplace({x, y, z, level}, 0);
							at->second += in ? part : uint64_t(0) - part;
							Places += first ? 1 : 0;
							if (at->second == 0) Sums.erase(at), ++Places;
						}
			}
		}
	};

	float TerrainMorphStart(float detail) {
		const float width = std::max(detail, 1.0f);
		return std::min(std::max(0.7f, (width + 1.0f) / (2.0f * width) + 0.03f), 0.97f);
	}

	std::array<float, scene::TERRAIN_LEVELS> TerrainDetailsShown(
		std::span<const scene::TerrainChunkKey> chunks,
		const std::array<double, 3> &eye,
		float voxelSize,
		float most
	) {
		std::array<float, scene::TERRAIN_LEVELS> shown;
		shown.fill(most);
		for (const scene::TerrainChunkKey &key : chunks)
			if (key.Level != 0)
				shown[key.Level - 1] = std::min(
					shown[key.Level - 1], float(ChunkAway(key, voxelSize, eye) / ChunkSide(key, voxelSize))
				);
		// Where even that level is missing the finer ones are too, whose reach is half as far.
		for (size_t level = scene::TERRAIN_LEVELS - 1; level-- > 0;)
			shown[level] = std::min(shown[level], shown[level + 1] * 2.0f);
		return shown;
	}

	double TerrainAnchorStep(double clearance, float voxelSize) {
		// Fine enough that nobody sees it move, and coarse enough for 32 bits: 24 of them
		// count its steps out to 262,144 voxels.
		constexpr double LEAST = 1.0 / 64.0, SHARE = 1.0 / 65536.0;
		const double voxels = clearance / voxelSize * SHARE;
		return voxels > LEAST ? std::exp2(std::floor(std::log2(voxels))) : LEAST;
	}

	std::array<double, 3> TerrainAnchorOf(const std::array<double, 3> &eye, float voxelSize, double step) {
		std::array<double, 3> anchor{};
		for (size_t axis = 0; axis < 3; ++axis)
			anchor[axis] = std::round(eye[axis] / voxelSize / step) * step;
		return anchor;
	}

	std::array<double, 3> TerrainBaseOf(const std::array<double, 3> &anchor, double step) {
		const double whole = std::max(step * 64.0, 1.0);
		std::array<double, 3> base{};
		for (size_t axis = 0; axis < 3; ++axis)
			base[axis] = std::floor(anchor[axis] / whole) * whole;
		return base;
	}

	std::array<float, 4>
	TerrainChunkRow(const scene::TerrainChunkKey &key, const std::array<double, 3> &base) {
		const double cell = double(1u << key.Level), side = scene::TERRAIN_CHUNK_CELLS * cell;
		return {
			float(key.X * side - base[0]),
			float(key.Y * side - base[1]),
			float(key.Z * side - base[2]),
			float(cell)
		};
	}

	std::array<float, 3>
	TerrainShiftOf(const std::array<double, 3> &base, const std::array<double, 3> &anchor) {
		return {float(base[0] - anchor[0]), float(base[1] - anchor[1]), float(base[2] - anchor[2])};
	}

	TerrainChunkPool::TerrainChunkPool()
		: Scope("terrain", parallel::TaskLane::Background, core::ProfileCategory::Terrain) {}

	TerrainChunks::TerrainChunks(TerrainChunkPool &pool)
		: Pool(&pool), Edits(std::make_shared<TerrainEditSums>()),
		  Scope("terrain pick", parallel::TaskLane::Background, core::ProfileCategory::Terrain) {}

	TerrainChunks::TerrainChunks()
		: Own(std::make_unique<TerrainChunkPool>()), Pool(Own.get()),
		  Edits(std::make_shared<TerrainEditSums>()),
		  Scope("terrain pick", parallel::TaskLane::Background, core::ProfileCategory::Terrain) {}

	namespace {
		// What the recipe makes where a column of chunks reads it, so that a new road makes the
		// chunks along it again and no others.
		uint64_t
		RecipeOverColumn(const scene::TerrainSnapshot &ground, const scene::TerrainChunkKey &column) {
			// Nothing changes a part of a planet.
			if (ground.Round != nullptr) return ground.Recipe;
			// A border cell of a coarser neighbour, and the slope there, lie this far outside.
			constexpr double MORE = 6.0;
			const double cell = scene::TerrainCellSize(ground.VoxelSize, column.Level);
			const std::array<double, 2> low{
				(double(column.X) * scene::TERRAIN_CHUNK_CELLS - MORE) * cell,
				(double(column.Z) * scene::TERRAIN_CHUNK_CELLS - MORE) * cell
			};
			const double side = (scene::TERRAIN_CHUNK_CELLS + 2.0 * MORE) * cell;
			return ground.RecipeOver(low, {low[0] + side, low[1] + side});
		}
	}

	namespace {
		// What a set of round ground is picked by.
		scene::TerrainReach RoundReach(const scene::TerrainSnapshot &ground, double horizon, float detail) {
			scene::TerrainReach reach;
			reach.VoxelSize = ground.VoxelSize;
			reach.Distance = horizon;
			reach.Detail = detail;
			reach.Round = ground.Round.get();
			return reach;
		}
	}

	std::shared_ptr<const TerrainChunks::Layout> TerrainChunks::LayOut(
		const Set &set, const std::array<double, 2> &heights, const TerrainEditSums &edits
	) {
		const scene::TerrainSnapshot &ground = *set.Ground;
		const bool round = ground.Round != nullptr;
		auto out = std::make_shared<Layout>(
			Layout{ground.Recipe, set.Eye, set.Horizon, set.Detail, set.Finest, set.Near, heights, 0, {}}
		);
		std::vector<scene::TerrainChunkKey> keys;
		if (round) {
			out->Edits = edits.Places;
			scene::TerrainReach reach = RoundReach(ground, set.Horizon, set.Detail);
			reach.Finest = set.Finest;
			reach.Near = set.Near;
			if (!edits.Sums.empty())
				reach.Edited = [&](const scene::TerrainChunkKey &key) { return edits.Sums.contains(key); };
			scene::SelectTerrainChunks(set.Eye, reach, keys);
		} else
			scene::SelectTerrainChunks(
				set.Eye, {ground.VoxelSize, set.Horizon, set.Detail, heights[0], heights[1]}, keys
			);
		std::vector<Wish> wishes;
		wishes.reserve(keys.size());
		for (const scene::TerrainChunkKey &key : keys) {
			Wish wish{key, scene::TerrainSurroundingsOf(keys, key)};
			uint64_t around = 0;
			for (const uint8_t level : wish.Around.Levels)
				// Below, level with or above: two bits each.
				around = around << 2 | uint64_t(level + 1 - key.Level);
			wish.Signature = scene::TerrainMix(
				scene::TerrainMix(RecipeOverColumn(ground, key), ChunkKeyHash{}(key)), around
			);
			wishes.push_back(wish);
		}
		// Nearest first: what stands closest is meshed, sent and drawn first. The ones
		// above each other stay together, as one task meshes them.
		std::map<TerrainChunkPool::Column, double> nearest;
		for (const Wish &wish : wishes) {
			const double away = ChunkAway(wish.Key, ground.VoxelSize, set.Eye);
			const auto [at, first] = nearest.try_emplace(TerrainChunkPool::ColumnOf(wish.Key, round), away);
			if (!first) at->second = std::min(at->second, away);
		}
		std::vector<std::tuple<double, TerrainChunkPool::Column, size_t>> order(wishes.size());
		for (size_t index = 0; index < order.size(); ++index) {
			const TerrainChunkPool::Column column = TerrainChunkPool::ColumnOf(wishes[index].Key, round);
			order[index] = {nearest.at(column), column, index};
		}
		std::ranges::sort(order);
		out->Wishes.reserve(order.size());
		for (const auto &[away, column, index] : order)
			out->Wishes.push_back(wishes[index]);
		return out;
	}

	void TerrainChunks::PickChunks(Set &set, TerrainEditSums &edits) {
		ENGINE_PROFILE_CAT("pick terrain chunks", core::ProfileCategory::Terrain);
		// Edits may build above and dig below what the recipe makes.
		// They are looked for no further up and down than along the ground.
		std::array<double, 2> heights = set.Ground->Heights();
		const double extent = set.Ground->VerticalExtent;
		heights[0] = std::max(heights[0], std::min(-extent, set.Eye[1] - set.Horizon));
		heights[1] = std::min(heights[1], std::max(extent, set.Eye[1] + set.Horizon));
		const bool round = set.Ground->Round != nullptr;
		std::unique_lock lock(edits.Guard);
		edits.Follow(set.Ground->Volume, round ? scene::TERRAIN_LEVELS : scene::TERRAIN_FLAT_LEVELS);
		const Layout *const last = set.Places.get();
		const bool samePlaces =
			last != nullptr && last->Recipe == set.Ground->Recipe && last->Eye == set.Eye &&
			last->Horizon == set.Horizon && last->Detail == set.Detail && last->Finest == set.Finest &&
			last->Near == set.Near && last->Heights == heights && (!round || last->Edits == edits.Places);
		if (!samePlaces) set.Places = LayOut(set, heights, edits);
		set.Wishes = std::make_shared<std::vector<Wish>>(set.Places->Wishes);
		if (!edits.Sums.empty())
			for (Wish &wish : *set.Wishes) {
				const auto edited = edits.Sums.find(wish.Key);
				if (edited == edits.Sums.end()) continue;
				wish.Edited = true;
				wish.Signature = scene::TerrainMix(wish.Signature, edited->second);
			}
		lock.unlock();
		Compare(set, samePlaces);
		ENGINE_DELTA_ROWS("render.terrain.chunks.pick", set.Wishes->size(), set.Fresh.size());
	}

	void TerrainChunks::Compare(Set &set, bool samePlaces) {
		std::vector<Wish> &wishes = *set.Wishes;
		const auto keep = [](Wish &wish, const Wish &held) {
			wish.Held = held.Held;
			wish.Empty = held.Empty;
		};
		if (set.Before == nullptr) {
			set.Fresh.resize(wishes.size());
			std::iota(set.Fresh.begin(), set.Fresh.end(), 0u);
			return;
		}
		const std::vector<Wish> &before = *set.Before;
		if (samePlaces && before.size() == wishes.size()) {
			for (uint32_t index = 0; index < wishes.size(); ++index) {
				if (wishes[index].Signature == before[index].Signature) {
					keep(wishes[index], before[index]);
					continue;
				}
				set.Fresh.push_back(index);
				set.Gone.push_back(index);
			}
			return;
		}
		std::unordered_map<uint64_t, uint32_t> held;
		held.reserve(before.size());
		for (uint32_t index = 0; index < before.size(); ++index)
			held.emplace(before[index].Signature, index);
		std::vector<uint8_t> kept(before.size());
		for (uint32_t index = 0; index < wishes.size(); ++index) {
			const auto found = held.find(wishes[index].Signature);
			// One hold goes to one wish.
			if (found == held.end() || kept[found->second] != 0) {
				set.Fresh.push_back(index);
				continue;
			}
			kept[found->second] = 1;
			keep(wishes[index], before[found->second]);
		}
		for (uint32_t index = 0; index < before.size(); ++index)
			if (kept[index] == 0) set.Gone.push_back(index);
	}

	bool TerrainChunks::SameGround(const Set &set, const Request &request) {
		return set.Ground->Volume == request.Ground.Volume && set.Ground->Recipe == request.Ground.Recipe;
	}

	bool TerrainChunks::Wants(const Set &set, const Request &request) const {
		return !SameGround(set, request) || set.Horizon != request.Horizon || Rough(set, request) ||
			   Moved(set, request) || (Stands && set.Eye != request.Eye) || set.Finest > FinestFor(request);
	}

	bool TerrainChunks::Moved(const Set &set, const Request &request) {
		// A quarter of the finest chunk, which moves no border by more.
		const double step =
			scene::TerrainStep(set.Eye, RoundReach(request.Ground, request.Horizon, request.Detail));
		for (size_t axis = 0; axis < 3; ++axis)
			if (std::abs(set.Eye[axis] - request.Eye[axis]) > step) return true;
		return false;
	}

	void TerrainChunks::Plan(const Request &request, const std::array<double, 3> &eye) {
		ENGINE_PROFILE_CAT("ask for terrain chunks", core::ProfileCategory::Terrain);
		Leave(Back);
		Set set;
		set.Ground = std::make_shared<const scene::TerrainSnapshot>(request.Ground);
		set.Eye = eye;
		set.Horizon = request.Horizon;
		set.Detail = request.Detail;
		// Flat ground is never elsewhere: only its very first set is coarse.
		if (!Front || (request.Ground.Round != nullptr && !Arrived && Elsewhere(request, eye)))
			set.Detail = std::min(FIRST_DETAIL, request.Detail);
		else {
			// All of it can take a busy machine ten seconds, so an eye that has just come sees under
			// half of that first: what is near it, or a quarter of the detail when nothing is.
			if (request.Ground.Round != nullptr && !Arrived && Front->Detail < request.Detail * 0.5f) {
				if (const double down = request.Ground.Round->DistanceAt(eye); down < NOTHING_NEAR)
					set.Near = std::max(FIRST_NEAR, down * 1.25);
				else
					set.Detail = request.Detail * 0.5f;
			}
			set.Finest = FinestFor(request);
			// A vertex slides over one level, so only one more or less can take over unseen.
			if (Arrived)
				set.Finest = uint8_t(std::clamp(int(set.Finest), int(Front->Finest) - 1, Front->Finest + 1));
		}
		AskedAt = Now;
		if (Front) {
			set.Places = Front->Places;
			set.Before = Front->Wishes;
		}
		Asked = set;
		Picking = Scope.Start("terrain.pick", [set = std::move(set), edits = Edits]() mutable {
			PickChunks(set, *edits);
			return std::move(set);
		});
	}

	void TerrainChunks::MeshMissing(Set &set, uint64_t starting) {
		if (set.Started == set.Fresh.size()) return;
		ENGINE_PROFILE_CAT("start terrain meshes", core::ProfileCategory::Terrain);
		const uint64_t until = core::Clock::Nanoseconds() + starting;
		std::vector<Wish> &all = *set.Wishes;
		const bool round = set.Ground->Round != nullptr;
		// A task a column, so the height function is read once for the chunks that
		// lie above each other.
		for (size_t columns = 1; set.Started < set.Fresh.size(); ++columns) {
			if (set.Meshing->load(std::memory_order_relaxed) >= MOST_MESHING) break;
			if (columns % 4 == 0 && core::Clock::Nanoseconds() > until) break;
			std::vector<Wish> wishes;
			const TerrainChunkPool::Column column =
				TerrainChunkPool::ColumnOf(all[set.Fresh[set.Started]].Key, round);
			for (; set.Started < set.Fresh.size(); ++set.Started) {
				Wish &wish = all[set.Fresh[set.Started]];
				if (TerrainChunkPool::ColumnOf(wish.Key, round) != column) break;
				if (Pool->Hold(wish)) wishes.push_back(wish);
			}
			if (!wishes.empty()) Pool->Mesh(set.Ground, std::move(wishes), set.Meshing);
		}
	}

	bool TerrainChunkPool::Hold(Wish &wish) {
		const auto [held, made] = Held.try_emplace(wish.Signature);
		wish.Held = &held->second;
		++wish.Held->Sets;
		if (!made) return false;
		wish.Held->Key = wish.Key;
		wish.Held->Unwanted = std::make_shared<std::atomic<bool>>(false);
		return true;
	}

	void TerrainChunkPool::Mesh(
		std::shared_ptr<const scene::TerrainSnapshot> ground,
		std::vector<Wish> wishes,
		std::shared_ptr<std::atomic<size_t>> meshing
	) {
		const bool round = ground->Round != nullptr;
		const bool edited = !round && std::ranges::any_of(wishes, &Wish::Edited);
		std::shared_ptr<const scene::TerrainColumn> heights;
		if (edited) {
			const scene::TerrainChunkKey &first = wishes.front().Key;
			const auto kept = Heights.find({RecipeOverColumn(*ground, first), ColumnOf(first, false)});
			if (kept != Heights.end()) heights = kept->second;
		}
		// The chunks may be gone when a worker comes to it, so what it asks them is a copy.
		std::vector<std::shared_ptr<std::atomic<bool>>> unwanted;
		unwanted.reserve(wishes.size());
		for (const Wish &wish : wishes)
			unwanted.push_back(wish.Held->Unwanted);
		// arch-waiver delta-name: only chunks that are not there yet are wished for
		ENGINE_DELTA_ROWS("render.terrain.chunks.mesh", wishes.size(), wishes.size());
		meshing->fetch_add(1, std::memory_order_relaxed);
		Meshing.push_back(Scope.Start(
			"terrain.mesh",
			[ground = std::move(ground),
			 wishes = std::move(wishes),
			 unwanted = std::move(unwanted),
			 heights = std::move(heights),
			 meshing = std::move(meshing),
			 edited,
			 round]() mutable {
				ENGINE_PROFILE_CAT("mesh terrain column", core::ProfileCategory::Terrain);
				const scene::TerrainField field = ground->Field();
				const scene::TerrainChunkKey &first = wishes.front().Key;
				Made made;
				made.Recipe = RecipeOverColumn(*ground, first);
				made.Surfaces.reserve(wishes.size());
				for (size_t index = 0; index < wishes.size(); ++index) {
					if (unwanted[index]->load(std::memory_order_relaxed)) continue;
					if (heights == nullptr && !round)
						heights = std::make_shared<const scene::TerrainColumn>(
							scene::SampleTerrainColumn(field, first.X, first.Z, first.Level)
						);
					const Wish &wish = wishes[index];
					Made::Mesh &mesh = made.Surfaces.emplace_back(
						wish.Signature,
						std::move(unwanted[index]),
						round ? scene::MeshTerrainChunk(field, wish.Key, wish.Around)
							  : scene::MeshTerrainChunk(field, *heights, wish.Key, wish.Around)
					);
					if (round) TellMovedGround(field, wish.Key, mesh.Surface);
					mesh.Indices = uint32_t(mesh.Surface.Indices.size());
					for (const scene::TerrainVertex &vertex : mesh.Surface.Vertices)
						if (vertex.Material < scene::MAXIMUM_TERRAIN_LAYERS)
							mesh.Painted |= 1u << vertex.Material;
					const std::vector<uint16_t> parents = TerrainParentIndices(mesh.Surface);
					mesh.Surface.Indices.insert(mesh.Surface.Indices.end(), parents.begin(), parents.end());
				}
				if (edited) made.Heights = std::move(heights);
				meshing->fetch_sub(1, std::memory_order_relaxed);
				return made;
			}
		));
	}

	void TellMovedGround(
		const scene::TerrainField &field,
		const scene::TerrainChunkKey &key,
		scene::TerrainChunkSurface &surface
	) {
		if (field.Volume == nullptr || field.Volume->Empty()) return;
		// `MOVED` of the vegetation, and what a mesh of wider cells is off by itself.
		constexpr double MOVED = 0.35, MISSED = 0.25;
		const double step = double(int64_t{1} << key.Level), cell = step * field.VoxelSize;
		const std::array<int64_t, 3> low{
			int64_t(key.X) * scene::TERRAIN_CHUNK_CELLS,
			int64_t(key.Y) * scene::TERRAIN_CHUNK_CELLS,
			int64_t(key.Z) * scene::TERRAIN_CHUNK_CELLS
		};
		for (scene::TerrainVertex &vertex : surface.Vertices) {
			if (vertex.Material != scene::TERRAIN_NATURAL) continue;
			std::array<double, 3> place{};
			std::array<int32_t, 3> corner{};
			for (size_t axis = 0; axis < 3; ++axis) {
				const double at =
					double(low[axis]) + double(vertex.Position[axis]) / scene::TERRAIN_VERTEX_STEPS;
				place[axis] = at * cell;
				corner[axis] = int32_t(std::floor(at * step + 0.5));
			}
			if (field.Volume->Find(scene::TerrainBrickOf(corner[0], corner[1], corner[2])) == nullptr)
				continue;
			if (std::abs(field.Round->DistanceAt(place)) > MOVED + MISSED * cell)
				vertex.Material = TERRAIN_MOVED;
		}
	}

	std::vector<uint16_t> TerrainParentIndices(const scene::TerrainChunkSurface &surface) {
		// The first vertex of each parent, by where that is. Two parents in one place are one.
		std::unordered_map<uint64_t, uint16_t> firsts;
		firsts.reserve(surface.Vertices.size() / 2);
		std::vector<uint16_t> stands(surface.Vertices.size());
		for (size_t index = 0; index < stands.size(); ++index) {
			const std::array<int16_t, 3> &parent = surface.Vertices[index].Parent;
			const uint64_t name = uint64_t(uint16_t(parent[0])) | uint64_t(uint16_t(parent[1])) << 16 |
								  uint64_t(uint16_t(parent[2])) << 32;
			stands[index] = firsts.try_emplace(name, uint16_t(index)).first->second;
		}
		std::vector<uint16_t> out;
		out.reserve(surface.Indices.size() / 3);
		for (size_t at = 0; at < surface.Indices.size(); at += 3) {
			const uint16_t a = stands[surface.Indices[at]], b = stands[surface.Indices[at + 1]],
						   c = stands[surface.Indices[at + 2]];
			if (a != b && b != c && c != a) out.insert(out.end(), {a, b, c});
		}
		return out;
	}

	void TerrainChunkPool::Collect() {
		ENGINE_PROFILE_CAT("collect terrain meshes", core::ProfileCategory::Terrain);
		std::erase_if(Meshing, [&](const parallel::Arrival<Made> &arrival) {
			if (!arrival.Ready()) return false;
			Made made = arrival.Take();
			if (made.Heights != nullptr) {
				if (Heights.size() >= KEPT_HEIGHTS) Heights.clear();
				const Column column{made.Heights->Level, made.Heights->X, made.Heights->Z, 0};
				Heights.insert_or_assign({made.Recipe, column}, std::move(made.Heights));
			}
			for (Made::Mesh &mesh : made.Surfaces) {
				const auto held = Held.find(mesh.Signature);
				// Given up since, or given up and wanted again, which another task meshes.
				if (held == Held.end() || held->second.Unwanted != mesh.Unwanted) continue;
				Chunk &chunk = held->second;
				chunk.Meshed = true;
				chunk.Vertices = uint32_t(mesh.Surface.Vertices.size());
				chunk.Indices = mesh.Indices;
				chunk.ParentIndices = uint32_t(mesh.Surface.Indices.size()) - mesh.Indices;
				chunk.Painted = mesh.Painted;
				chunk.Surface = std::move(mesh.Surface);
				if (chunk.Indices == 0)
					chunk.Placed = true;
				else
					Ready.push_back(&chunk);
			}
			return true;
		});
	}

	void TerrainChunkPool::Drop(const Wish &wish) {
		Chunk &chunk = *wish.Held;
		if (--chunk.Sets != 0) return;
		if (!chunk.Meshed)
			chunk.Unwanted->store(true, std::memory_order_relaxed);
		else if (!chunk.Placed)
			std::erase(Ready, &chunk);
		else if (chunk.Indices != 0)
			Dropped.push_back(std::move(chunk));
		Held.erase(wish.Signature);
	}

	void TerrainChunkPool::DropSome(std::vector<Wish> &wishes) {
		if (wishes.empty()) return;
		ENGINE_PROFILE_CAT("let terrain chunks go", core::ProfileCategory::Terrain);
		ENGINE_DELTA("render.terrain.chunks.drop");
		const uint64_t until = core::Clock::Nanoseconds() + LETTING_GO;
		for (size_t index = 1; !wishes.empty(); ++index) {
			if (index % 64 == 0 && wishes.size() < MOST_LEAVING && core::Clock::Nanoseconds() > until) return;
			Drop(wishes.back());
			wishes.pop_back();
		}
	}

	void TerrainChunkPool::Tend() {
		Scope.Poll();
		Collect();
		DropSome(Orphans);
	}

	namespace {
		// Of every set of any view.
		uint64_t NextSerial() {
			static std::atomic<uint64_t> sets = 0;
			return ++sets;
		}
	}

	void TerrainChunks::ShowIfWhole() {
		if (!Back) return;
		std::vector<Wish> &wishes = *Back->Wishes;
		for (; Back->Checked < Back->Started; ++Back->Checked) {
			Wish &wish = wishes[Back->Fresh[Back->Checked]];
			if (!wish.Held->Placed) return;
			wish.Empty = wish.Held->Indices == 0;
		}
		if (Back->Checked < Back->Fresh.size()) return;
		ENGINE_PROFILE_CAT("show terrain chunks", core::ProfileCategory::Terrain);
		ENGINE_DELTA_ROWS("render.terrain.chunks.show", wishes.size(), Back->Fresh.size());
		for (const Wish &wish : wishes)
			if (!wish.Empty) Back->Drawn.push_back(wish.Held);
		if (Back->Ground->Round != nullptr)
			for (const Chunk *const chunk : Back->Drawn)
				Back->Keys.push_back(chunk->Key);
		// Whatever both want changes hands, and only the rest is given up.
		if (Front)
			for (const uint32_t index : Back->Gone)
				Leaving.push_back((*Front->Wishes)[index]);
		Takes = std::lerp(double(Now - AskedAt) * 1.0e-9, Takes, Takes > 0.0 ? 0.5 : 0.0);
		Front = std::move(Back);
		Back.reset();
		Front->Before.reset();
		LetGoOf(Front->Fresh);
		LetGoOf(Front->Gone);
		FrontSerial = NextSerial();
	}

	// Gives up a set that is not to be shown any more. Its chunks go over the next frames, but
	// for those a later set wants.
	void TerrainChunks::Leave(std::optional<Set> &set) {
		if (!set) return;
		// One that never was shown holds only what it asked for itself.
		if (&set == &Front)
			Leaving.insert(Leaving.end(), set->Wishes->begin(), set->Wishes->end());
		else
			for (size_t index = 0; index < set->Started; ++index)
				Leaving.push_back((*set->Wishes)[set->Fresh[index]]);
		set.reset();
	}

	void TerrainChunks::LetGo() {
		// A set that has not said yet what it wants may want one of these.
		const bool asking = Picking || (Back && Back->Started < Back->Fresh.size());
		if (asking && Leaving.size() < MOST_LEAVING) return;
		Pool->DropSome(Leaving);
	}

	bool TerrainChunks::TakeOver(const TerrainChunks &other, const Request &request) {
		if (&other == this || other.Pool != Pool || !other.Front || request.Ground.Round == nullptr)
			return false;
		if (Front && Between(LastEye, request.Eye) < LEAP) return false;
		const Set &theirs = *other.Front;
		if (!SameGround(theirs, request) || theirs.Horizon != request.Horizon || theirs.Finest != 0 ||
			Moved(theirs, request) || (Front && !Elsewhere(request, request.Eye)))
			return false;
		// A chunk is held by each set that wants it, shown or not.
		for (const Wish &wish : *theirs.Wishes)
			++wish.Held->Sets;
		Set taken = theirs;
		Leave(Front);
		Leave(Back);
		Picking.reset();
		Asked.reset();
		Front = std::move(taken);
		FrontSerial = NextSerial();
		Current = Arrived = false;
		return true;
	}

	void TerrainChunks::Retire() {
		Leave(Front);
		Leave(Back);
		Pool->Orphans.insert(Pool->Orphans.end(), Leaving.begin(), Leaving.end());
		Leaving.clear();
		Scope.Cancel();
		Picking.reset();
		Asked.reset();
		Current = false;
	}

	void TerrainChunks::Measure(const Request &request) {
		if (request.Ground.Round == nullptr) return;
		// What the ground of the whole process has cost since any view last told.
		static std::atomic<uint64_t> toldHeights = 0, toldTime = 0;
		const scene::RoundGroundCost spent = scene::RoundGroundSpent();
		const uint64_t heights = spent.Heights - std::min(toldHeights.exchange(spent.Heights), spent.Heights);
		const uint64_t time =
			spent.Nanoseconds - std::min(toldTime.exchange(spent.Nanoseconds), spent.Nanoseconds);
		core::FrameGraph::Count("planet.heights", core::ProfileCategory::Terrain, double(heights));
		if (heights != 0)
			core::FrameGraph::Count(
				"planet.height-time", core::ProfileCategory::Terrain, double(time) / double(heights)
			);

		// An eye that has not moved lacks nothing, but for the first set, which is coarse.
		Late.Levels =
			Front && (Rough(*Front, request) || Front->Finest != 0 || Moved(*Front, request))
				? scene::TerrainLevelsBehind(
					  Front->Keys, request.Eye, RoundReach(request.Ground, request.Horizon, request.Detail)
				  )
				: 0;
		if (Late.Levels == 0) {
			// Counts are of one frame, so for a run without a window the log keeps the long waits.
			constexpr double TOLD = 1000.0;
			if (Late.Milliseconds >= TOLD)
				ENGINE_INFO(
					"terrain: the ground under the eye was up to {} levels behind for {:.0f} ms",
					LateMost,
					Late.Milliseconds
				);
			LateSince = LateMost = 0;
		} else if (LateSince == 0)
			LateSince = Now;
		LateMost = std::max(LateMost, uint64_t(Late.Levels));
		Late.Milliseconds = LateSince == 0 ? 0.0 : double(Now - LateSince) * 1.0e-6;
		core::FrameGraph::Count("planet.levels-behind", core::ProfileCategory::Terrain, double(Late.Levels));
		core::FrameGraph::Count("planet.behind-time", core::ProfileCategory::Terrain, Late.Milliseconds);
	}

	std::array<double, 3> TerrainChunks::Ahead(const Request &request) const {
		if (request.Ground.Round == nullptr || !Arrived || Stands) return request.Eye;
		// Half as long again as a set takes, for it is shown until the one after it comes.
		const double seconds = std::min(Takes, 2.0) * 1.5;
		const double metres = std::hypot(Going[0], Going[1], Going[2]) * seconds;
		// A set leaves out what is behind the horizon of its place, with room for no more than this.
		const double clearance = request.Ground.Round->ClearanceAt(request.Eye);
		const double most = clearance * 0.25 + 256.0;
		const double share = metres > most ? most / metres : 1.0;
		const scene::PlanetPlace up = request.Ground.Round->UpAt(request.Eye);
		std::array<double, 3> step{};
		double rise = 0.0;
		for (size_t axis = 0; axis < 3; ++axis) {
			step[axis] = Going[axis] * seconds * share;
			rise += step[axis] * up[axis];
		}
		// Not into the ground, from where there is no horizon.
		const double lift = std::max(-clearance * 0.25 - rise, 0.0);
		std::array<double, 3> ahead = request.Eye;
		for (size_t axis = 0; axis < 3; ++axis)
			ahead[axis] += step[axis] + up[axis] * lift;
		return ahead;
	}

	uint8_t TerrainChunks::FinestFor(const Request &request) const {
		if (request.Ground.Round == nullptr || Stands) return 0;
		// Chunks of a level are kept to where the eye is their width off, times the detail. When it
		// goes half as far while a set is made, most of what is made of that level is never seen.
		const double metres = std::hypot(Going[0], Going[1], Going[2]) * Takes * 2.0;
		const double reach =
			double(request.Detail) * scene::TERRAIN_CHUNK_CELLS * double(request.Ground.VoxelSize);
		uint8_t level = 0;
		while (level + 1 < scene::TERRAIN_LEVELS && reach * double(1u << level) < metres)
			++level;
		return level;
	}

	bool TerrainChunks::Strange(const Request &request) const {
		if (Front->Ground->Round == nullptr) return true;
		const scene::RoundGround::Body *nearest = nullptr;
		double least = 0.0;
		for (const scene::RoundGround::Body &body : request.Ground.Round->Bodies()) {
			const double away = std::hypot(
									request.Eye[0] - body.Middle[0],
									request.Eye[1] - body.Middle[1],
									request.Eye[2] - body.Middle[2]
								) -
								body.Outer;
			if (nearest == nullptr || away < least) nearest = &body, least = away;
		}
		return nearest != nullptr &&
			   std::ranges::none_of(
				   Front->Ground->Round->Bodies(), [&](const scene::RoundGround::Body &body) {
					   return body.Land->Signature() == nearest->Land->Signature() &&
							  body.Middle == nearest->Middle;
				   }
			   );
	}

	bool TerrainChunks::Elsewhere(const Request &request, const std::array<double, 3> &eye) const {
		constexpr uint32_t LEVELS = 3;
		return Strange(request) ||
			   scene::TerrainLevelsBehind(
				   Front->Keys, eye, RoundReach(request.Ground, request.Horizon, FIRST_DETAIL)
			   ) >= LEVELS;
	}

	bool TerrainChunks::Glide(const Request &request) {
		const double since = double(Now - std::exchange(LastAt, Now)) * 1.0e-9;
		// A long frame does not make up for the picture nobody saw.
		const double passed = std::min(since, 0.1);
		const std::array<double, 3> before = std::exchange(LastEye, request.Eye);
		Asks = request.Detail;
		const bool fine = Front && Front->Detail == Asks && Front->Finest == 0 && !Moved(*Front, request);
		Fine = !fine ? 0.0 : Front->Near > 0.0 ? Front->Near : ALL_FINE;
		if (before != request.Eye) MovedAt = Now;
		constexpr uint64_t STILL = 300'000'000;
		Stands = request.Ground.Round != nullptr && Now - MovedAt > STILL;
		Sliding = request.Ground.Round != nullptr && Front;
		if (!Sliding) {
			Shares.fill(1.0f);
			Arrived = false;
			return false;
		}
		// An eye that went further in one frame than the ground is away has not flown there. Nobody
		// sees one picture turn into the other.
		const bool leapt =
			Between(request.Eye, before) > std::max(LEAP, request.Ground.Round->ClearanceAt(request.Eye));
		const bool elsewhere = leapt || !Arrived ? Elsewhere(request, request.Eye) : Strange(request);
		if (elsewhere) Arrived = false, Fine = 0.0;
		// How far it was put says nothing of where it goes from here.
		if (leapt) Going = {}, ++Landed;
		// Seconds in which the detail shown doubles, in which it goes from none to all if that is
		// sooner, in which it halves, and over which the way of the eye is evened out.
		constexpr double UP = 0.5, LINE = 2.0, DOWN = 0.2, EVEN = 0.15;
		const double share = 1.0 - std::exp(-passed / EVEN);
		for (size_t axis = 0; axis < 3 && since > 0.0 && !leapt; ++axis)
			Going[axis] += ((request.Eye[axis] - before[axis]) / since - Going[axis]) * share;

		// A planet shows thousands of chunks, so an eye that stands asks none of them again.
		if (Reached.Set != FrontSerial || Reached.Eye != request.Eye ||
			Reached.VoxelSize != request.Ground.VoxelSize) {
			Reached.Set = FrontSerial;
			Reached.Eye = request.Eye;
			Reached.VoxelSize = request.Ground.VoxelSize;
			Reached.Details =
				TerrainDetailsShown(Front->Keys, request.Eye, request.Ground.VoxelSize, Front->Detail);
			ENGINE_DELTA("render.terrain.chunks.reach");
		}
		const std::array<float, scene::TERRAIN_LEVELS> &shown = Reached.Details;
		// The next set may lack the finest of them, and has to be able to go on from here.
		const size_t finest = !Arrived ? 0 : Picking ? Asked->Finest : Back ? Back->Finest : 0;
		for (size_t level = 0; level < shown.size(); ++level) {
			// None is zero, or the shader would divide by it.
			const float wanted = std::max(level < finest ? 0.0f : shown[level] / Asks, 1.0e-3f);
			float &held = Shares[level];
			held = Arrived ? std::clamp(
								 wanted,
								 held * float(std::exp2(-passed / DOWN)),
								 std::max(held * float(std::exp2(passed / UP)), held + float(passed / LINE))
							 )
						   : wanted;
		}
		Arrived = Arrived || (!elsewhere && !Rough(*Front, request));
		return leapt && elsewhere;
	}

	void TerrainChunks::Update(const Request &request) {
		Now = request.Now != 0 ? request.Now : core::Clock::Nanoseconds();
		Scope.Poll();
		Pool->Tend();
		if (Picking && Picking->Ready()) {
			Back = Picking->Take();
			Picking.reset();
			Asked.reset();
		}
		if (Back) MeshMissing(*Back, request.Starting);
		ShowIfWhole();
		const bool leapt = Glide(request);
		Measure(request);
		LetGo();
		if (leapt && (Picking || Back)) {
			// Nobody will see what is under way for the place the eye was at.
			Current = false;
			Plan(request, request.Eye);
			return;
		}
		if (!Picking && !Back) {
			const bool wanted = Front && !Wants(*Front, request);
			// What lacks its finest levels gets them as soon as the eye slows down.
			Current = wanted && Front->Finest == 0;
			// An edit alone keeps the eye, and with it which chunks there are.
			if (!wanted)
				Plan(request, Front && !Stands && !Moved(*Front, request) ? Front->Eye : Ahead(request));
			return;
		}
		Current = false;
		// A stroke does not wait for a walk's chunks: the set under way starts again
		// with the new ground, and keeps what is meshed. One already on its way for
		// a stroke is let finish, or a steady stroke would never show.
		const Set &next = Picking ? *Asked : *Back;
		if (Front && !SameGround(next, request) && next.Ground->Volume == Front->Ground->Volume)
			Plan(request, next.Eye);
	}

	void TerrainChunkPool::Place(size_t count) {
		count = std::min(count, Ready.size());
		for (size_t index = 0; index < count; ++index) {
			Ready[index]->Placed = true;
			LetGoOf(Ready[index]->Surface.Vertices);
			LetGoOf(Ready[index]->Surface.Indices);
		}
		Ready.erase(Ready.begin(), Ready.begin() + std::ptrdiff_t(count));
	}

	std::vector<TerrainChunkPool::Chunk> TerrainChunkPool::TakeDropped() {
		return std::exchange(Dropped, {});
	}

	void TerrainChunks::Place(size_t count) {
		Pool->Place(count);
		ShowIfWhole();
	}
}
