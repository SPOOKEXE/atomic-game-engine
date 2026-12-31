#include "GrownCorners.hpp"

#include <engine/core/Clock.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>

namespace engine::scene {
	namespace {
		constexpr int32_t CELLS = TERRAIN_CHUNK_CELLS;
		// Corners kept for a chunk: one cell more than its own on every side.
		constexpr int32_t CORNER_SIDE = CELLS + 3;
		// A vertex holds a cell of its own level or one above, and a parent.
		static_assert(size_t(CELLS + 2) * (CELLS + 2) * (CELLS + 2) + size_t(18) * 18 * 6 < 65536);

		int32_t FloorDivide(int32_t value, int32_t by) {
			return value >= 0 ? value / by : -((-value + by - 1) / by);
		}

		// One cell's vertex in fractions of the cell, and its look.
		struct CellVertex {
			std::array<int16_t, 3> Place{};
			std::array<int16_t, 2> Normal{};
			uint8_t Material = TERRAIN_NATURAL;
		};

		constexpr std::array<std::array<uint8_t, 2>, 12> CELL_EDGES{{
			{0, 1},
			{2, 3},
			{4, 5},
			{6, 7},
			{0, 2},
			{1, 3},
			{4, 6},
			{5, 7},
			{0, 4},
			{1, 5},
			{2, 6},
			{3, 7},
		}};

		// The vertex of the cell whose low corner is `low` and whose sides are
		// `step` voxels. Reads nothing but the field, so every chunk that needs a
		// cell gets the same vertex for it.
		//
		// `corners` are its distances, x in bit zero of the index, y in one, z in
		// two.
		//
		// @param distance The field at a corner of the lattice.
		// @param find   The brick a corner is in, or null.
		// @param edited Whether a brick may be near.
		template <class Distance, class Find>
		CellVertex PlaceVertex(
			const Distance &distance,
			const Find &find,
			const std::array<int32_t, 3> &low,
			int32_t step,
			const std::array<float, 8> &corners,
			bool edited
		) {
			// A brick forgets distances past a few voxels, and a wide cell's corners lie further
			// off than that. So where the surface crosses a side in a brick, the crossing is
			// halved out, and the slope is taken there. From the corners a gentle slope would be
			// flat, with a step of 45 degrees at each height of the lattice.
			core::Vector3 crossed;
			const auto crossing = [&](uint8_t from, uint8_t to, float a, float b) {
				const float straight = a / (a - b);
				if (!edited || step == 1) return straight;
				std::array<int32_t, 3> start{}, toward{};
				for (size_t axis = 0; axis < 3; ++axis) {
					start[axis] = low[axis] + ((from >> axis) & 1) * step;
					toward[axis] = ((to >> axis) & 1) - ((from >> axis) & 1);
				}
				const auto brick = [&](int32_t along) {
					return find(
						start[0] + toward[0] * along,
						start[1] + toward[1] * along,
						start[2] + toward[2] * along
					);
				};
				if (brick(0) == nullptr && brick(step) == nullptr) return straight;
				int32_t near = 0, far = step;
				while (far - near > 1) {
					const int32_t middle = (near + far) / 2;
					const float value = distance(
						start[0] + toward[0] * middle,
						start[1] + toward[1] * middle,
						start[2] + toward[2] * middle
					);
					if ((value < 0.0f) == (a < 0.0f)) {
						near = middle;
						a = value;
					} else {
						far = middle;
						b = value;
					}
				}
				// As far to both sides as a brick surely remembers.
				constexpr int32_t ASIDE = 2;
				const int32_t inside = a < 0.0f ? near : far;
				std::array<int32_t, 3> place{};
				for (size_t axis = 0; axis < 3; ++axis)
					place[axis] = start[axis] + toward[axis] * inside;
				std::array<float, 3> rise{};
				for (size_t axis = 0; axis < 3; ++axis) {
					std::array<int32_t, 3> before = place, after = place;
					before[axis] -= ASIDE;
					after[axis] += ASIDE;
					rise[axis] =
						distance(after[0], after[1], after[2]) - distance(before[0], before[1], before[2]);
				}
				crossed = crossed + core::Vector3{rise[0], rise[1], rise[2]}.Unit();
				return (float(near) + a / (a - b)) / float(step);
			};
			std::array<float, 3> sum{};
			int crossings = 0;
			for (const auto &[from, to] : CELL_EDGES) {
				const float a = corners[from], b = corners[to];
				if ((a < 0.0f) == (b < 0.0f)) continue;
				const float t = crossing(from, to, a, b);
				for (size_t axis = 0; axis < 3; ++axis) {
					const float start = float((from >> axis) & 1), end = float((to >> axis) & 1);
					sum[axis] += start + (end - start) * t;
				}
				++crossings;
			}
			std::array<float, 3> place{0.5f, 0.5f, 0.5f};
			std::array<float, 3> slope{};
			const auto at = [&](float x, float y, float z) {
				const float low4 =
					std::lerp(std::lerp(corners[0], corners[1], x), std::lerp(corners[2], corners[3], x), y);
				const float high4 =
					std::lerp(std::lerp(corners[4], corners[5], x), std::lerp(corners[6], corners[7], x), y);
				return std::lerp(low4, high4, z);
			};
			if (crossings != 0) {
				for (size_t axis = 0; axis < 3; ++axis)
					place[axis] = sum[axis] / float(crossings);
			} else {
				// A finer neighbour found the surface on this cell's side where its own
				// corners did not. Step from the middle to where it would be.
				constexpr float H = 0.25f;
				const float middle = at(0.5f, 0.5f, 0.5f);
				slope = {
					(at(0.5f + H, 0.5f, 0.5f) - at(0.5f - H, 0.5f, 0.5f)) / (2.0f * H),
					(at(0.5f, 0.5f + H, 0.5f) - at(0.5f, 0.5f - H, 0.5f)) / (2.0f * H),
					(at(0.5f, 0.5f, 0.5f + H) - at(0.5f, 0.5f, 0.5f - H)) / (2.0f * H),
				};
				const float steep = slope[0] * slope[0] + slope[1] * slope[1] + slope[2] * slope[2];
				if (steep > 1e-12f)
					for (size_t axis = 0; axis < 3; ++axis)
						place[axis] = std::clamp(0.5f - middle * slope[axis] / steep, 0.0f, 1.0f);
			}
			CellVertex vertex;
			for (size_t axis = 0; axis < 3; ++axis)
				vertex.Place[axis] = int16_t(std::lround(place[axis] * TERRAIN_VERTEX_STEPS));

			// The field's slope at each corner, a step to both sides, blended to where the
			// vertex is. One corner's alone would jump from cell to cell, and what grows
			// by slope would have teeth. Along one side of the cell that is its two
			// corners and one more beyond each. Not where the crossings told it.
			std::array<float, 3> along{crossed.X, crossed.Y, crossed.Z};
			const bool told = crossed.Magnitude() > 1e-3f;
			for (size_t axis = 0; axis < 3 && !told; ++axis) {
				const size_t u = (axis + 1) % 3, v = (axis + 2) % 3;
				for (size_t side = 0; side < 4; ++side) {
					const bool right = (side & 1) != 0, up = (side & 2) != 0;
					const float share =
						(right ? place[u] : 1.0f - place[u]) * (up ? place[v] : 1.0f - place[v]);
					if (share <= 0.0f) continue;
					const size_t first = (right ? size_t(1) << u : 0) | (up ? size_t(1) << v : 0);
					std::array<int32_t, 3> before = low;
					before[u] += right ? step : 0;
					before[v] += up ? step : 0;
					std::array<int32_t, 3> after = before;
					before[axis] -= step;
					after[axis] += 2 * step;
					const float here =
						corners[first | size_t(1) << axis] - distance(before[0], before[1], before[2]);
					const float there = distance(after[0], after[1], after[2]) - corners[first];
					along[axis] += share * std::lerp(here, there, place[axis]);
				}
			}
			core::Vector3 normal{along[0], along[1], along[2]};
			const float length = normal.Magnitude();
			normal = length > 1e-9f ? normal * (1.0f / length) : core::Vector3{0.0f, 1.0f, 0.0f};
			vertex.Normal = PackTerrainNormal(normal);
			// The corner just inside the ground says what it is made of.
			if (edited) {
				float nearest = -1e30f;
				for (int32_t index = 0; index < 8; ++index) {
					if (corners[size_t(index)] >= 0.0f || corners[size_t(index)] < nearest) continue;
					const int32_t x = low[0] + (index & 1) * step, y = low[1] + ((index >> 1) & 1) * step,
								  z = low[2] + ((index >> 2) & 1) * step;
					const TerrainBrick *const brick = find(x, y, z);
					nearest = corners[size_t(index)];
					vertex.Material =
						brick != nullptr ? brick->Material[TerrainCornerOf(x, y, z)] : TERRAIN_NATURAL;
				}
			}
			return vertex;
		}

		// What `RoundGroundSpent` gives.
		struct RoundSpent {
			std::atomic<uint64_t> Heights = 0, Nanoseconds = 0, Chunks = 0;
		};
		RoundSpent &Spent() {
			static RoundSpent spent;
			return spent;
		}

		// Round ground at the corners of one level, asked for block by block: first blocks of
		// 16 corners, then of 4, then of 2, and a corner itself only where the ground is near
		// its block.
		//
		// What a corner of a far block gets is a number on the right side of zero. Whether a
		// block is far hangs on the block alone, so all chunks of a level that have a corner
		// take it for the same, and they meet without a hole however steep the ground is.
		class RoundBlocks {
		  public:
			static constexpr int32_t TINY = 2, SMALL = 4, LARGE = 16;

			// @param step Voxels from corner to corner.
			RoundBlocks(const TerrainField &field, int32_t step)
				: Ground(*field.Round), Cell(double(step) * field.VoxelSize) {}

			// The middle of a block, or zero when the ground may be near.
			//
			// @param block Counted in blocks of `side` corners from the world's zero.
			double Far(const std::array<int32_t, 3> &block, int32_t side) {
				double away = 0.0;
				Far(std::span(&block, 1), side, std::span(&away, 1));
				return away;
			}
			// The same for many, in far less time.
			//
			// @param out As many as blocks.
			void Far(std::span<const std::array<int32_t, 3>> blocks, int32_t side, std::span<double> out) {
				// How far off the ground has to be, in blocks. A corner is at most 0.44 of a tiny
				// one from its middle, 0.65 of a small one and 0.81 of a large one, so ground of
				// 65 degrees is seen.
				const double slack = (side == TINY ? 1.0 : side == SMALL ? 1.5 : 2.0) * side * Cell;
				Middles.resize(blocks.size());
				for (size_t at = 0; at < blocks.size(); ++at)
					for (size_t axis = 0; axis < 3; ++axis)
						Middles[at][axis] = (double(blocks[at][axis]) * side + (side - 1) * 0.5) * Cell;
				Heights += blocks.size();
				Ground.RoughsAt(Middles, slack, out);
				for (size_t at = 0; at < blocks.size(); ++at) {
					const double away = out[at];
					if (!(std::abs(away) > slack) ||
						(std::abs(away) < CLIFF && Ground.IsShore(Middles[at], away) &&
						 !Holds(blocks[at], side, away)))
						out[at] = 0.0;
				}
			}

			// The same for the block of a corner, counted in corners from the world's zero. For
			// corners that lie together.
			double FarAt(const std::array<int32_t, 3> &corner) {
				for (const int32_t side : {LARGE, SMALL, TINY}) {
					std::array<int32_t, 3> block{};
					for (size_t axis = 0; axis < 3; ++axis)
						block[axis] = FloorDivide(corner[axis], side);
					// A chunk's corners lie in far fewer blocks than eight bits count.
					const uint32_t name = uint32_t(block[0] & 255) | uint32_t(block[1] & 255) << 8 |
										  uint32_t(block[2] & 255) << 16 | uint32_t(side) << 24;
					const auto [at, fresh] = Known.try_emplace(name, 0.0);
					if (fresh) at->second = Far(block, side);
					if (at->second != 0.0) return at->second;
				}
				return 0.0;
			}

		  private:
			// Metres from a place at a shore past which no cliff beside it comes near.
			static constexpr double CLIFF = 40.0;

			// Whether a small block at a shore is as far from the ground at its corners as in its
			// middle. A large one leaves that to its small ones, and a tiny one to its corners.
			bool Holds(const std::array<int32_t, 3> &block, int32_t side, double away) {
				if (side != SMALL) return false;
				std::array<PlanetPlace, 8> places;
				for (size_t corner = 0; corner < places.size(); ++corner)
					for (size_t axis = 0; axis < 3; ++axis)
						places[corner][axis] =
							double(block[axis] * side + int32_t(corner >> axis & 1) * (side - 1)) * Cell;
				Heights += places.size();
				std::array<double, 8> found;
				Ground.DistancesAt(places, found);
				return std::ranges::all_of(found, [&](double there) {
					return (there < 0.0) == (away < 0.0) && std::abs(there) >= 2.0 * Cell;
				});
			}

		  public:
			const RoundGround &Ground;
			double Cell;
			uint64_t Heights = 0;
			std::unordered_map<uint32_t, double> Known;
			// Of the blocks `Far` was asked for last.
			std::vector<PlanetPlace> Middles;
		};

		// The distances and vertices one chunk needs.
		class ChunkMesher {
		  public:
			ChunkMesher(
				const TerrainField &field,
				const TerrainColumn &column,
				const TerrainChunkKey &key,
				const TerrainSurroundings &around,
				bool keeps = false
			)
				: Field(field), Column(column), Around(around), Keeps(keeps), Step(1 << key.Level),
				  Origin{key.X * CELLS * Step, key.Y * CELLS * Step, key.Z * CELLS * Step}, Level(key.Level) {
			}

			// Heights of round ground that were worked out.
			uint64_t Heights() const {
				return Asked;
			}

			TerrainChunkSurface Run() {
				if (!Sample()) return {};
				CellRows.assign(size_t(CELLS + 2) * (CELLS + 2) * (CELLS + 2), UNPLACED);
				if (Field.Round != nullptr) {
					std::vector<bool> wished(CellRows.size());
					EachCrossing([&](const std::array<int32_t, 3> &at, size_t axis, bool) {
						if (const auto cells = CellsAt(at, axis))
							for (size_t index = 0; index < cells->Low.size(); ++index)
								WishCell(cells->Low[index], cells->Level[index], wished);
					});
					GrantWishes();
				}
				EachCrossing([this](const std::array<int32_t, 3> &at, size_t axis, bool inside) {
					Emit(at, axis, inside);
				});
				if (!Out.Vertices.empty()) {
					std::array<int32_t, 3> low{INT32_MAX, INT32_MAX, INT32_MAX},
						high{INT32_MIN, INT32_MIN, INT32_MIN};
					for (const TerrainVertex &vertex : Out.Vertices)
						for (size_t axis = 0; axis < 3; ++axis) {
							const auto [least, most] =
								std::minmax(vertex.Position[axis], vertex.Parent[axis]);
							low[axis] = std::min<int32_t>(low[axis], least);
							high[axis] = std::max<int32_t>(high[axis], most);
						}
					const float scale = Field.VoxelSize * float(Step) / TERRAIN_VERTEX_STEPS;
					Out.Bounds = core::AABB(
						{float(low[0]) * scale, float(low[1]) * scale, float(low[2]) * scale},
						{float(high[0]) * scale, float(high[1]) * scale, float(high[2]) * scale}
					);
				}
				return std::move(Out);
			}

		  private:
			static constexpr uint16_t UNPLACED = UINT16_MAX;
			// Metres along the shore of a lake for one up.
			static constexpr double LAKE_SHORE = 8.0;

			// Runs `with(corner, axis, inside)` for the lattice's edges the surface crosses.
			template <class With> void EachCrossing(With &&with) const {
				for (int32_t z = 0; z <= CELLS; ++z)
					for (int32_t y = 0; y <= CELLS; ++y)
						for (int32_t x = 0; x <= CELLS; ++x) {
							const bool inside = Corner(x, y, z) < 0.0f;
							if (x < CELLS && inside != (Corner(x + 1, y, z) < 0.0f))
								with(std::array{x, y, z}, size_t(0), inside);
							if (y < CELLS && inside != (Corner(x, y + 1, z) < 0.0f))
								with(std::array{x, y, z}, size_t(1), inside);
							if (z < CELLS && inside != (Corner(x, y, z + 1) < 0.0f))
								with(std::array{x, y, z}, size_t(2), inside);
						}
			}

			// Reads the corners from -1 to one past the far side. False when the
			// surface cannot be here.
			bool Sample() {
				// Wide enough for the parents of a coarser neighbour's cells and their
				// normals, so every chunk that places a vertex knows the same bricks.
				constexpr int32_t WIDE = 2 * TerrainColumn::MARGIN;
				std::array<int32_t, 3> low{}, high{};
				for (size_t axis = 0; axis < 3; ++axis) {
					low[axis] = Origin[axis] - WIDE * Step;
					high[axis] = Origin[axis] + (CELLS + WIDE) * Step;
				}
				Edited = Field.Volume != nullptr && Field.Volume->Touches(low, high);
				if (Field.Round != nullptr) return SampleRound();
				const double floor = double(Origin[1] - Step) * Field.VoxelSize;
				const double ceiling = double(Origin[1] + (CELLS + 1) * Step) * Field.VoxelSize;
				if (!Edited && (Column.Highest < floor || Column.Lowest > ceiling)) return false;
				Corners.resize(size_t(CORNER_SIDE) * CORNER_SIDE * CORNER_SIDE);
				for (int32_t z = 0; z < CORNER_SIDE; ++z)
					for (int32_t y = 0; y < CORNER_SIDE; ++y) {
						const float up = float(double(Origin[1] + (y - 1) * Step) * Field.VoxelSize);
						float *const row = &Corners[(size_t(z) * CORNER_SIDE + size_t(y)) * CORNER_SIDE];
						const float *const heights =
							&Column.Heights
								 [size_t(z - 1 + TerrainColumn::MARGIN) * TerrainColumn::SIDE +
								  size_t(TerrainColumn::MARGIN - 1)];
						for (int32_t x = 0; x < CORNER_SIDE; ++x)
							row[x] = up - heights[x];
					}
				if (Edited) Overlay();
				return true;
			}

			// `Sample` for round ground.
			bool SampleRound() {
				const double cell = double(Step) * Field.VoxelSize;
				PlanetPlace middle{};
				for (size_t axis = 0; axis < 3; ++axis)
					middle[axis] = (double(Origin[axis] / Step) + CELLS * 0.5) * cell;
				// Half the way across the corners read.
				const double around = double(CELLS + 3) * 0.5 * 1.7320509 * cell;
				if (!Edited && !Field.Round->MayPass(middle, around)) return false;
				Corners.resize(size_t(CORNER_SIDE) * CORNER_SIDE * CORNER_SIDE);
				Exact.assign(
					size_t(EXACT_SIDE) * EXACT_SIDE * EXACT_SIDE, std::numeric_limits<float>::quiet_NaN()
				);

				// Edited ground is meshed again with every edit.
				Keeps = Level == 0 && (Keeps || Edited);
				const std::array<int32_t, 3> chunk{Origin[0] / CELLS, Origin[1] / CELLS, Origin[2] / CELLS};
				if (Keeps)
					if (const auto kept =
							detail::GrownSidesOf(Field.Round->Signature(), Field.VoxelSize, chunk)) {
						EachSide([&](size_t at, float &corner) { corner = kept->Inside[at] ? -1.0f : 1.0f; });
						const bool isCut = kept->IsNear || (kept->Inside.any() && !kept->Inside.all());
						if (!Edited && !isCut) return false;
						if (Edited) Overlay();
						return true;
					}

				RoundBlocks blocks(Field, Step);
				using Row = std::array<int32_t, 3>;
				const Row first{Origin[0] / Step, Origin[1] / Step, Origin[2] / Step};
				bool inside = false, outside = false;
				const auto fill = [&](const Row &low, const Row &high, float away) {
					(away < 0.0f ? inside : outside) = true;
					for (int32_t z = low[2]; z <= high[2]; ++z)
						for (int32_t y = low[1]; y <= high[1]; ++y) {
							float *const row =
								&Corners[(size_t(z + 1) * CORNER_SIDE + size_t(y + 1)) * CORNER_SIDE + 1];
							std::fill(row + low[0], row + high[0] + 1, away);
						}
				};
				// Corners the ground may be near, counted from the chunk's low one. Only the chunk's
				// own say where the surface is. A vertex asks for the values it needs itself.
				struct Piece {
					Row Low, High;
				};
				std::vector<Piece> near{{{0, 0, 0}, {CELLS, CELLS, CELLS}}}, parts;
				std::vector<Row> names;
				std::vector<double> aways;
				for (const int32_t side : {RoundBlocks::LARGE, RoundBlocks::SMALL, RoundBlocks::TINY}) {
					parts.clear(), names.clear();
					for (const Piece &piece : near)
						EachBlock(piece.Low, piece.High, first, side, [&](const Row &block) {
							Piece &part = parts.emplace_back();
							for (size_t axis = 0; axis < 3; ++axis) {
								part.Low[axis] = std::max(piece.Low[axis], block[axis] * side - first[axis]);
								part.High[axis] =
									std::min(piece.High[axis], (block[axis] + 1) * side - 1 - first[axis]);
							}
							names.push_back(block);
						});
					aways.resize(names.size());
					blocks.Far(names, side, aways);
					near.clear();
					for (size_t at = 0; at < parts.size(); ++at) {
						if (aways[at] != 0.0)
							fill(parts[at].Low, parts[at].High, float(aways[at]));
						else
							near.push_back(parts[at]);
					}
				}
				bool any = !near.empty();
				const auto corners = [&](const auto &with) {
					for (const auto &[low, high] : near)
						for (int32_t z = low[2]; z <= high[2]; ++z)
							for (int32_t y = low[1]; y <= high[1]; ++y)
								for (int32_t x = low[0]; x <= high[0]; ++x)
									with(x, y, z);
				};
				corners([&](int32_t x, int32_t y, int32_t z) { Wish(x, y, z); });
				GrantWishes();
				corners([&](int32_t x, int32_t y, int32_t z) {
					Corners[(size_t(z + 1) * CORNER_SIDE + size_t(y + 1)) * CORNER_SIDE + size_t(x + 1)] =
						GrownAt(x, y, z);
				});
				Asked += blocks.Heights;
				SideWithFiner(any);
				if (Keeps) {
					auto sides = std::make_shared<detail::GrownSides>();
					sides->IsNear = any;
					EachSide([&](size_t at, float corner) { sides->Inside[at] = corner < 0.0f; });
					detail::KeepGrownSides(
						Field.Round->Signature(), Field.VoxelSize, chunk, std::move(sides)
					);
				}
				if (!Edited && !any && !(inside && outside)) return false;
				if (Edited) Overlay();
				return true;
			}

			// Runs `with(block)` for the blocks of `side` corners that hold those from `low` to `high`.
			//
			// @param first The corner both are counted from, and the blocks from the world's zero.
			template <class With>
			static void EachBlock(
				const std::array<int32_t, 3> &low,
				const std::array<int32_t, 3> &high,
				const std::array<int32_t, 3> &first,
				int32_t side,
				With &&with
			) {
				std::array<int32_t, 3> from{}, to{}, block{};
				for (size_t axis = 0; axis < 3; ++axis) {
					from[axis] = FloorDivide(first[axis] + low[axis], side);
					to[axis] = FloorDivide(first[axis] + high[axis], side);
				}
				for (block[2] = from[2]; block[2] <= to[2]; ++block[2])
					for (block[1] = from[1]; block[1] <= to[1]; ++block[1])
						for (block[0] = from[0]; block[0] <= to[0]; ++block[0])
							with(block);
			}

			// Runs `with(index, corner)` for the chunk's own corners, as `GrownSides` counts them.
			template <class With> void EachSide(With &&with) {
				size_t at = 0;
				for (int32_t z = 0; z <= CELLS; ++z)
					for (int32_t y = 0; y <= CELLS; ++y) {
						float *const row =
							&Corners[(size_t(z + 1) * CORNER_SIDE + size_t(y + 1)) * CORNER_SIDE + 1];
						for (int32_t x = 0; x <= CELLS; ++x)
							with(at++, row[x]);
					}
			}

			// Takes the corners shared with finer chunks for what those take them for: with
			// blocks of another size a corner under a cliff may be on the other side there.
			//
			// @param any Set where one was not far.
			void SideWithFiner(bool &any) {
				if (Level == 0) return;
				std::optional<RoundBlocks> blocks;
				const auto sides = [](int32_t at) {
					return std::pair{at == 0 ? -1 : 0, at == CELLS ? 1 : 0};
				};
				for (int32_t z = 0; z <= CELLS; ++z)
					for (int32_t y = 0; y <= CELLS; ++y)
						for (int32_t x = 0; x <= CELLS; ++x) {
							const bool inner = x != 0 && x != CELLS && y != 0 && y != CELLS;
							if (inner && z != 0 && z != CELLS) {
								x = CELLS - 1;
								continue;
							}
							const auto [x0, x1] = sides(x);
							const auto [y0, y1] = sides(y);
							const auto [z0, z1] = sides(z);
							uint8_t finest = Level;
							for (int32_t dz = z0; dz <= z1; ++dz)
								for (int32_t dy = y0; dy <= y1; ++dy)
									for (int32_t dx = x0; dx <= x1; ++dx)
										finest = std::min(finest, Around.At(dx, dy, dz));
							if (finest >= Level) continue;
							if (!blocks) blocks.emplace(Field, Step / 2);
							const double away = blocks->FarAt(
								{(Origin[0] / Step + x) * 2,
								 (Origin[1] / Step + y) * 2,
								 (Origin[2] / Step + z) * 2}
							);
							float &corner = Corners
								[(size_t(z + 1) * CORNER_SIDE + size_t(y + 1)) * CORNER_SIDE + size_t(x + 1)];
							const float before =
								std::exchange(corner, away != 0.0 ? float(away) : GrownAt(x, y, z));
							any = any || away == 0.0 || (before < 0.0f) != (corner < 0.0f);
						}
				if (blocks) Asked += blocks->Heights;
			}

			// The round ground at a corner without the edits, worked out once. Counted from the
			// chunk's low corner, no further out than `TerrainColumn::MARGIN`.
			float GrownAt(int32_t x, int32_t y, int32_t z) const {
				float &held = Exact[ExactOf(x, y, z)];
				if (std::isnan(held))
					held = GrownFrom(Origin[0] + x * Step, Origin[1] + y * Step, Origin[2] + z * Step);
				return held;
			}
			float GrownFrom(int32_t x, int32_t y, int32_t z) const {
				detail::GrownBrick *const kept = GrownBrickAt(x, y, z);
				if (kept != nullptr)
					if (const float held = kept->At(TerrainCornerOf(x, y, z)); !std::isnan(held)) return held;
				++Asked;
				const double voxel = Field.VoxelSize;
				const auto grown =
					float(Field.Round->DistanceAt({double(x) * voxel, double(y) * voxel, double(z) * voxel}));
				if (kept != nullptr) kept->Set(TerrainCornerOf(x, y, z), grown);
				return grown;
			}
			static size_t ExactOf(int32_t x, int32_t y, int32_t z) {
				constexpr int32_t MARGIN = TerrainColumn::MARGIN;
				return (size_t(z + MARGIN) * EXACT_SIDE + size_t(y + MARGIN)) * EXACT_SIDE +
					   size_t(x + MARGIN);
			}

			// Says that `GrownAt` will be asked for a corner. Many worked out together by
			// `GrantWishes` cost less than half of what they do one by one, and what was not
			// wished for is still answered.
			//@{
			void Wish(int32_t x, int32_t y, int32_t z) {
				float &held = Exact[ExactOf(x, y, z)];
				if (!std::isnan(held)) return;
				const std::array<int32_t, 3> at{
					Origin[0] + x * Step, Origin[1] + y * Step, Origin[2] + z * Step
				};
				if (const detail::GrownBrick *const kept = GrownBrickAt(at[0], at[1], at[2]))
					if (const float known = kept->At(TerrainCornerOf(at[0], at[1], at[2]));
						!std::isnan(known)) {
						held = known;
						return;
					}
				// No distance, so it is not wished for twice.
				held = std::numeric_limits<float>::infinity();
				Wishes.push_back({x, y, z});
			}
			void GrantWishes() {
				if (Wishes.empty()) return;
				const auto corner = [&](const std::array<int32_t, 3> &wish, size_t axis) {
					return Origin[axis] + wish[axis] * Step;
				};
				std::vector<PlanetPlace> places(Wishes.size());
				for (size_t row = 0; row < places.size(); ++row)
					for (size_t axis = 0; axis < 3; ++axis)
						places[row][axis] = double(corner(Wishes[row], axis)) * double(Field.VoxelSize);
				std::vector<double> found(places.size());
				Field.Round->DistancesAt(places, found);
				Asked += places.size();
				for (size_t row = 0; row < places.size(); ++row) {
					const std::array<int32_t, 3> &wish = Wishes[row];
					Exact[ExactOf(wish[0], wish[1], wish[2])] = float(found[row]);
					const std::array<int32_t, 3> at{corner(wish, 0), corner(wish, 1), corner(wish, 2)};
					if (detail::GrownBrick *const kept = GrownBrickAt(at[0], at[1], at[2]))
						kept->Set(TerrainCornerOf(at[0], at[1], at[2]), float(found[row]));
				}
				Wishes.clear();
			}
			//@}

			// Wishes for the corners that the vertex of a cell and its parent will read.
			//
			// @param wished The chunk's own cells that were.
			void WishCell(const std::array<int32_t, 3> &cell, uint8_t level, std::vector<bool> &wished) {
				const int32_t size = level == Level ? 1 : 2;
				if (size == 1) {
					auto &&was = wished
						[(size_t(cell[2] + 1) * (CELLS + 2) + size_t(cell[1] + 1)) * (CELLS + 2) +
						 size_t(cell[0] + 1)];
					if (was) return;
					was = true;
				}
				WishWide(size == 1 ? cell : Rounded(cell, 2), size);
				WishWide(Rounded(cell, size * 2), size * 2);
			}
			// The corners `PlaceWide` reads: the cell's own, and one more beyond each.
			void WishWide(const std::array<int32_t, 3> &low, int32_t size) {
				const auto wish = [&](const std::array<int32_t, 3> &at) {
					if (TerrainColumn::Holds(at[0], at[2]) && TerrainColumn::Holds(at[1], at[1]) &&
						BrickAt(
							Origin[0] + at[0] * Step, Origin[1] + at[1] * Step, Origin[2] + at[2] * Step
						) == nullptr)
						Wish(at[0], at[1], at[2]);
				};
				for (int32_t index = 0; index < 8; ++index) {
					const std::array<int32_t, 3> at{
						low[0] + (index & 1) * size,
						low[1] + (index >> 1 & 1) * size,
						low[2] + (index >> 2 & 1) * size
					};
					wish(at);
					for (size_t axis = 0; axis < 3; ++axis) {
						std::array<int32_t, 3> beyond = at;
						beyond[axis] += (index >> axis & 1) != 0 ? size : -size;
						wish(beyond);
					}
				}
			}

			// What is kept of the brick a corner is in, or null where nothing is to be.
			detail::GrownBrick *GrownBrickAt(int32_t x, int32_t y, int32_t z) const {
				if (!Keeps) return nullptr;
				const TerrainBrickKey key = TerrainBrickOf(x, y, z);
				size_t at = 0;
				const std::array<int32_t, 3> brick{key.X, key.Y, key.Z};
				for (size_t axis = 0; axis < 3; ++axis) {
					const int32_t from = brick[axis] - (Origin[axis] >> 4) + 1;
					if (from < 0 || from >= GROWN_SIDE) return nullptr;
					at = at * size_t(GROWN_SIDE) + size_t(from);
				}
				if (Grown[at] == nullptr)
					Grown[at] = detail::GrownBrickOf(Field.Round->Signature(), Field.VoxelSize, key, true);
				return Grown[at].get();
			}

			// `DistanceAt` for round ground, whose corners in `Corners` may know only their side.
			float RoundDistanceAt(int32_t x, int32_t y, int32_t z) const {
				if (const TerrainBrick *const brick = BrickAt(x, y, z))
					return float(brick->Distance[TerrainCornerOf(x, y, z)]) * Field.VoxelSize /
						   TERRAIN_DISTANCE_STEPS;
				const int32_t ox = x - Origin[0], oy = y - Origin[1], oz = z - Origin[2];
				const int32_t cx = ox >> Level, cy = oy >> Level, cz = oz >> Level;
				const bool kept = ((ox | oy | oz) & (Step - 1)) == 0 && TerrainColumn::Holds(cx, cz) &&
								  TerrainColumn::Holds(cy, cy);
				return kept ? GrownAt(cx, cy, cz) : GrownFrom(x, y, z);
			}

			// Writes the bricks' distances over the ground's.
			void Overlay() {
				const std::array<int32_t, 3> low{Origin[0] - Step, Origin[1] - Step, Origin[2] - Step};
				const int32_t wide = (CORNER_SIDE - 1) * Step;
				const TerrainBrickKey from = TerrainBrickOf(low[0], low[1], low[2]);
				const TerrainBrickKey to = TerrainBrickOf(low[0] + wide, low[1] + wide, low[2] + wide);
				Field.Volume->EachIn(from, to, [&](const TerrainPlacedBrick &brick) {
					Write(brick, low);
					return true;
				});
			}

			// Writes those corners of a brick that are the chunk's too.
			//
			// @param low Of the corners the chunk keeps.
			void Write(const TerrainPlacedBrick &placed, const std::array<int32_t, 3> &low) {
				const std::array<int32_t, 3> key{placed.Key.X, placed.Key.Y, placed.Key.Z};
				std::array<int32_t, 3> first{}, last{};
				for (size_t axis = 0; axis < 3; ++axis) {
					const int32_t begin = key[axis] * TERRAIN_BRICK - low[axis];
					first[axis] = std::max(0, (begin + Step - 1) >> Level);
					last[axis] = std::min(CORNER_SIDE - 1, (begin + TERRAIN_BRICK - 1) >> Level);
				}
				for (int32_t z = first[2]; z <= last[2]; ++z)
					for (int32_t y = first[1]; y <= last[1]; ++y)
						for (int32_t x = first[0]; x <= last[0]; ++x)
							Corners[(size_t(z) * CORNER_SIDE + size_t(y)) * CORNER_SIDE + size_t(x)] =
								float(placed.Brick->Distance[TerrainCornerOf(
									low[0] + x * Step, low[1] + y * Step, low[2] + z * Step
								)]) *
								Field.VoxelSize / TERRAIN_DISTANCE_STEPS;
			}

			// The brick a corner is in, or null. A vertex reads corners close together, so the
			// last found of each eight neighbours are kept.
			const TerrainBrick *BrickAt(int32_t x, int32_t y, int32_t z) const {
				if (!Edited) return nullptr;
				const TerrainBrickKey key = TerrainBrickOf(x, y, z);
				Found &found = Near[size_t(key.X & 1) | size_t(key.Y & 1) << 1 | size_t(key.Z & 1) << 2];
				if (!found.Known || found.Key != key) found = {key, Field.Volume->Find(key), true};
				return found.Brick;
			}

			// The field at any corner a vertex reads.
			float DistanceAt(int32_t x, int32_t y, int32_t z) const {
				if (Field.Round != nullptr) return RoundDistanceAt(x, y, z);
				const int32_t ox = x - Origin[0], oy = y - Origin[1], oz = z - Origin[2];
				// A step is a power of two, and this is read for every vertex many times.
				const int32_t part = Step - 1, cx = ox >> Level, cz = oz >> Level;
				const bool kept = ((ox | oz) & part) == 0 && TerrainColumn::Holds(cx, cz);
				// Most are corners `Sample` has read already.
				if (kept && (oy & part) == 0) {
					const int32_t cy = oy >> Level;
					if (std::min({cx, cy, cz}) >= -1 && std::max({cx, cy, cz}) < CORNER_SIDE - 1)
						return Corner(cx, cy, cz);
				}
				if (const TerrainBrick *const brick = BrickAt(x, y, z))
					return float(brick->Distance[TerrainCornerOf(x, y, z)]) * Field.VoxelSize /
						   TERRAIN_DISTANCE_STEPS;
				const float height = kept ? Column.At(cx, cz) : Field.HeightAt(x, z);
				return float(double(y) * Field.VoxelSize) - height;
			}

			CellVertex Place(
				const std::array<int32_t, 3> &low, int32_t step, const std::array<float, 8> &corners
			) const {
				const auto distance = [this](int32_t x, int32_t y, int32_t z) { return DistanceAt(x, y, z); };
				const auto find = [this](int32_t x, int32_t y, int32_t z) { return BrickAt(x, y, z); };
				return PlaceVertex(distance, find, low, step, corners, Edited);
			}

			// A cell `size` of the chunk's own wide, from its own corners.
			CellVertex PlaceWide(const std::array<int32_t, 3> &cell, int32_t size) const {
				const std::array<int32_t, 3> low{
					Origin[0] + cell[0] * Step, Origin[1] + cell[1] * Step, Origin[2] + cell[2] * Step
				};
				std::array<float, 8> corners{};
				for (int32_t index = 0; index < 8; ++index)
					corners[size_t(index)] = DistanceAt(
						low[0] + (index & 1) * Step * size,
						low[1] + ((index >> 1) & 1) * Step * size,
						low[2] + ((index >> 2) & 1) * Step * size
					);
				return Place(low, Step * size, corners);
			}

			float Corner(int32_t x, int32_t y, int32_t z) const {
				return Corners[(size_t(z + 1) * CORNER_SIDE + size_t(y + 1)) * CORNER_SIDE + size_t(x + 1)];
			}

			static int32_t Side(int32_t cell) {
				return cell < 0 ? -1 : cell >= CELLS ? 1 : 0;
			}

			// The vertex of whatever cell covers one of this chunk's lattice.
			uint16_t VertexOf(const std::array<int32_t, 3> &cell, uint8_t level) {
				if (level == Level) {
					uint16_t &row = CellRows
						[(size_t(cell[2] + 1) * (CELLS + 2) + size_t(cell[1] + 1)) * (CELLS + 2) +
						 size_t(cell[0] + 1)];
					if (row != UNPLACED) return row;
					if (Field.Round != nullptr) return row = Append(PlaceWide(cell, 1), cell, 1);
					std::array<float, 8> corners{};
					for (int32_t index = 0; index < 8; ++index)
						corners[size_t(index)] = Corner(
							cell[0] + (index & 1), cell[1] + ((index >> 1) & 1), cell[2] + ((index >> 2) & 1)
						);
					const std::array<int32_t, 3> low{
						Origin[0] + cell[0] * Step, Origin[1] + cell[1] * Step, Origin[2] + cell[2] * Step
					};
					return row = Append(Place(low, Step, corners), cell, 1);
				}
				// A coarser neighbour's cell, found from its own corners as it will.
				const std::array<int32_t, 3> wide = Rounded(cell, 2);
				const auto [found, made] = Coarse.try_emplace(NameOf(wide), uint16_t(0));
				if (!made) return found->second;
				return found->second = Append(PlaceWide(wide, 2), wide, 2);
			}

			// How far from a river's edge a vertex is, as it stores that.
			int16_t ShoreAt(const std::array<int16_t, 3> &position) const {
				if (Field.Rivers == nullptr && Field.Round == nullptr) return INT16_MAX;
				const auto along = [&](size_t axis) {
					return (double(Origin[axis]) + double(position[axis]) * Step / TERRAIN_VERTEX_STEPS) *
						   Field.VoxelSize;
				};
				if (Field.Round != nullptr) {
					const PlanetPlace place{along(0), along(1), along(2)};
					const RoundGround::Body &body = Field.Round->Nearest(place);
					if (body.Land == nullptr) return INT16_MAX;
					const PlanetPlace up = Field.Round->UpAt(place);
					double away = double(INT16_MAX);
					if (PlanetRiver river; body.Land->RiverAt(up, double(RiverNetwork::SHORE), river))
						away = river.Away;
					// A lake tells only how high it stands, and its shores are gentle.
					if (const PlanetLake lake = body.Land->LakeAt(up); lake.Share > 0.0) {
						const double x = place[0] - body.Middle[0], y = place[1] - body.Middle[1],
									 z = place[2] - body.Middle[2];
						const double over = std::sqrt(x * x + y * y + z * z) - body.Radius - lake.Level;
						away = std::min(away, over * LAKE_SHORE);
					}
					return int16_t(std::clamp(float(away) * TERRAIN_SHORE_STEPS, -32767.0f, 32767.0f));
				}
				RiverShore shore;
				if (!Field.Rivers->ShoreAt(along(0), along(2), shore)) return INT16_MAX;
				return int16_t(std::clamp(shore.Away * TERRAIN_SHORE_STEPS, -32767.0f, 32767.0f));
			}

			// The low corner of the cell `size` wide that holds a cell. A chunk starts
			// on whole cells of the next levels only down to its own size, so this
			// counts from the world's zero.
			std::array<int32_t, 3> Rounded(const std::array<int32_t, 3> &cell, int32_t size) const {
				std::array<int32_t, 3> low{};
				for (size_t axis = 0; axis < 3; ++axis) {
					const int32_t first = Origin[axis] / Step;
					low[axis] = FloorDivide(first + cell[axis], size) * size - first;
				}
				return low;
			}

			static uint32_t NameOf(const std::array<int32_t, 3> &cell) {
				return uint32_t(cell[0] + 8) | uint32_t(cell[1] + 8) << 8 | uint32_t(cell[2] + 8) << 16;
			}

			uint16_t Append(const CellVertex &from, const std::array<int32_t, 3> &cell, int32_t size) {
				const auto place = [](const CellVertex &at, const std::array<int32_t, 3> &low, int32_t wide) {
					std::array<int16_t, 3> position{};
					for (size_t axis = 0; axis < 3; ++axis)
						position[axis] = int16_t(
							low[axis] * int32_t(TERRAIN_VERTEX_STEPS) + int32_t(at.Place[axis]) * wide
						);
					return position;
				};
				TerrainVertex vertex;
				vertex.Position = place(from, cell, size);
				vertex.Normal = from.Normal;
				vertex.Material = from.Material;
				vertex.Above = uint8_t(size - 1);
				const std::array<int32_t, 3> low = Rounded(cell, size * 2);
				auto &parents = Parents[size_t(size - 1)];
				auto found = parents.find(NameOf(low));
				if (found == parents.end())
					found = parents.emplace(NameOf(low), PlaceWide(low, size * 2)).first;
				vertex.Parent = place(found->second, low, size * 2);
				vertex.ParentNormal = found->second.Normal;
				vertex.Shore = ShoreAt(vertex.Position);
				Out.Vertices.push_back(vertex);
				return uint16_t(Out.Vertices.size() - 1);
			}

			// The four cells round an edge, each as the lattice of this chunk counts it.
			struct EdgeCells {
				std::array<std::array<int32_t, 3>, 4> Low;
				std::array<uint8_t, 4> Level;
			};
			// Those of the edge that leaves `at` along `axis`, when its quad is this chunk's to make.
			std::optional<EdgeCells> CellsAt(const std::array<int32_t, 3> &at, size_t axis) const {
				const size_t u = (axis + 1) % 3, v = (axis + 2) % 3;
				std::array<std::array<int32_t, 3>, 4> cells{at, at, at, at};
				// Round the edge, so neighbours in the list share a side.
				--cells[0][u], --cells[0][v];
				--cells[1][v];
				--cells[3][u];
				const bool border = at[u] == 0 || at[u] == CELLS || at[v] == 0 || at[v] == CELLS;
				std::array<uint8_t, 4> levels{Level, Level, Level, Level};
				if (border) {
					size_t owner = 4;
					// The last of the finest, in an order every chunk agrees on.
					for (const size_t index : {size_t(0), size_t(1), size_t(3), size_t(2)}) {
						const auto &cell = cells[index];
						levels[index] = Around.At(Side(cell[0]), Side(cell[1]), Side(cell[2]));
						if (owner == 4 || levels[index] <= levels[owner]) owner = index;
					}
					const auto &cell = cells[owner];
					if (Side(cell[0]) != 0 || Side(cell[1]) != 0 || Side(cell[2]) != 0) return std::nullopt;
				}
				return EdgeCells{cells, levels};
			}

			// Makes that quad.
			void Emit(const std::array<int32_t, 3> &at, size_t axis, bool inside) {
				const std::optional<EdgeCells> cells = CellsAt(at, axis);
				if (!cells) return;
				std::array<uint16_t, 4> corners{};
				for (size_t index = 0; index < 4; ++index)
					corners[index] = VertexOf(cells->Low[index], cells->Level[index]);
				if (!inside) std::swap(corners[1], corners[3]);
				// The shorter diagonal folds less.
				const auto apart = [&](size_t a, size_t b) {
					int64_t sum = 0;
					for (size_t part = 0; part < 3; ++part) {
						const int64_t across = int64_t(Out.Vertices[corners[a]].Position[part]) -
											   Out.Vertices[corners[b]].Position[part];
						sum += across * across;
					}
					return sum;
				};
				const auto triangle = [&](size_t a, size_t b, size_t c) {
					if (corners[a] == corners[b] || corners[b] == corners[c] || corners[c] == corners[a])
						return;
					Out.Indices.insert(Out.Indices.end(), {corners[a], corners[b], corners[c]});
				};
				if (apart(0, 2) <= apart(1, 3)) {
					triangle(0, 1, 2);
					triangle(0, 2, 3);
				} else {
					triangle(0, 1, 3);
					triangle(1, 2, 3);
				}
			}

			const TerrainField &Field;
			const TerrainColumn &Column;
			const TerrainSurroundings &Around;
			// Whether what is read of round ground is kept for the next one who asks.
			bool Keeps;
			int32_t Step;
			std::array<int32_t, 3> Origin;
			uint8_t Level;
			bool Edited = false;
			struct Found {
				TerrainBrickKey Key;
				const TerrainBrick *Brick = nullptr;
				bool Known = false;
			};
			// By whether each part of the key is odd.
			mutable std::array<Found, 8> Near{};
			std::vector<float> Corners;
			// Of round ground, see `GrownAt`: what is not worked out yet is not a number.
			//@{
			static constexpr int32_t EXACT_SIDE = TerrainColumn::SIDE;
			mutable std::vector<float> Exact;
			// The bricks the chunk and what it reads round it lie in, for those that keep them.
			static constexpr int32_t GROWN_SIDE = CELLS / TERRAIN_BRICK + 2;
			mutable std::
				array<std::shared_ptr<detail::GrownBrick>, size_t(GROWN_SIDE) * GROWN_SIDE * GROWN_SIDE>
					Grown;
			mutable uint64_t Asked = 0;
			std::vector<std::array<int32_t, 3>> Wishes;
			//@}
			std::vector<uint16_t> CellRows;
			std::unordered_map<uint32_t, uint16_t> Coarse;
			// By how wide the child is, one or two of the chunk's cells.
			std::array<std::unordered_map<uint32_t, CellVertex>, 2> Parents;
			TerrainChunkSurface Out;
		};
	}

	std::array<double, 3> TerrainChunkCorner(const TerrainChunkKey &key, float voxelSize) {
		const double side = double(CELLS) * double(1u << key.Level) * voxelSize;
		return {double(key.X) * side, double(key.Y) * side, double(key.Z) * side};
	}

	std::array<int16_t, 2> PackTerrainNormal(const core::Vector3 &normal) {
		const float sum = std::abs(normal.X) + std::abs(normal.Y) + std::abs(normal.Z);
		if (!(sum > 0.0f)) return {};
		float x = normal.X / sum, z = normal.Z / sum;
		// Up is the middle of the square, so ordinary ground never crosses a fold.
		if (normal.Y < 0.0f) {
			const float across = (1.0f - std::abs(z)) * (x < 0.0f ? -1.0f : 1.0f);
			z = (1.0f - std::abs(x)) * (z < 0.0f ? -1.0f : 1.0f);
			x = across;
		}
		return {int16_t(std::lround(x * 32767.0f)), int16_t(std::lround(z * 32767.0f))};
	}

	core::Vector3 UnpackTerrainNormal(const std::array<int16_t, 2> &packed) {
		float x = float(packed[0]) / 32767.0f, z = float(packed[1]) / 32767.0f;
		const float y = 1.0f - std::abs(x) - std::abs(z);
		if (y < 0.0f) {
			const float across = (1.0f - std::abs(z)) * (x < 0.0f ? -1.0f : 1.0f);
			z = (1.0f - std::abs(x)) * (z < 0.0f ? -1.0f : 1.0f);
			x = across;
		}
		return core::Vector3{x, y, z}.Unit();
	}

	TerrainColumn SampleTerrainColumn(const TerrainField &field, int32_t x, int32_t z, uint8_t level) {
		TerrainColumn column{x, z, level, {}, 1e30f, -1e30f};
		column.Heights.resize(size_t(TerrainColumn::SIDE) * TerrainColumn::SIDE);
		const int32_t step = 1 << level;
		size_t at = 0;
		for (int32_t row = -TerrainColumn::MARGIN; row < TerrainColumn::SIDE - TerrainColumn::MARGIN; ++row)
			for (int32_t cell = -TerrainColumn::MARGIN; cell < TerrainColumn::SIDE - TerrainColumn::MARGIN;
				 ++cell) {
				const float height = field.HeightAt((x * CELLS + cell) * step, (z * CELLS + row) * step);
				column.Heights[at++] = height;
				column.Lowest = std::min(column.Lowest, height);
				column.Highest = std::max(column.Highest, height);
			}
		return column;
	}

	TerrainChunkSurface MeshTerrainChunk(
		const TerrainField &field,
		const TerrainColumn &column,
		const TerrainChunkKey &key,
		const TerrainSurroundings &around
	) {
		return ChunkMesher(field, column, key, around).Run();
	}

	TerrainChunkSurface MeshTerrainChunk(
		const TerrainField &field, const TerrainChunkKey &key, const TerrainSurroundings &around, bool keeps
	) {
		if (field.Round == nullptr)
			return MeshTerrainChunk(field, SampleTerrainColumn(field, key.X, key.Z, key.Level), key, around);
		const uint64_t began = core::Clock::Nanoseconds();
		static const TerrainColumn NONE;
		ChunkMesher mesher(field, NONE, key, around, keeps);
		TerrainChunkSurface surface = mesher.Run();
		RoundSpent &spent = Spent();
		spent.Heights.fetch_add(mesher.Heights(), std::memory_order_relaxed);
		spent.Nanoseconds.fetch_add(core::Clock::Nanoseconds() - began, std::memory_order_relaxed);
		spent.Chunks.fetch_add(1, std::memory_order_relaxed);
		return surface;
	}

	bool RoundGroundIn(const TerrainField &field, const TerrainChunkKey &key) {
		const int32_t step = 1 << key.Level;
		const double cell = double(step) * field.VoxelSize;
		const std::array<int32_t, 3> chunk{key.X, key.Y, key.Z};
		PlanetPlace middle{};
		for (size_t axis = 0; axis < 3; ++axis)
			middle[axis] = (double(chunk[axis]) + 0.5) * CELLS * cell;
		// As steep as the blocks see.
		const double slack = 2.0 * CELLS * cell;
		if (!field.Round->MayPass(middle, CELLS * cell) ||
			std::abs(field.Round->RoughAt(middle, slack)) > slack)
			return false;
		RoundBlocks blocks(field, step);
		constexpr int32_t LARGE = RoundBlocks::LARGE / RoundBlocks::SMALL, SIDE = CELLS / RoundBlocks::LARGE;
		bool inside = false, outside = false;
		for (int32_t large = 0; large < SIDE * SIDE * SIDE; ++large) {
			const std::array<int32_t, 3> at{
				chunk[0] * SIDE + large % SIDE,
				chunk[1] * SIDE + large / SIDE % SIDE,
				chunk[2] * SIDE + large / SIDE / SIDE
			};
			const double away = blocks.Far(at, RoundBlocks::LARGE);
			if (away != 0.0) {
				(away < 0.0 ? inside : outside) = true;
				continue;
			}
			for (int32_t small = 0; small < LARGE * LARGE * LARGE; ++small)
				if (blocks.Far(
						{at[0] * LARGE + small % LARGE,
						 at[1] * LARGE + small / LARGE % LARGE,
						 at[2] * LARGE + small / LARGE / LARGE},
						RoundBlocks::SMALL
					) == 0.0)
					return true;
		}
		return inside && outside;
	}

	RoundGroundCost RoundGroundSpent() {
		const RoundSpent &spent = Spent();
		return {
			spent.Heights.load(std::memory_order_relaxed),
			spent.Nanoseconds.load(std::memory_order_relaxed),
			spent.Chunks.load(std::memory_order_relaxed)
		};
	}
}
