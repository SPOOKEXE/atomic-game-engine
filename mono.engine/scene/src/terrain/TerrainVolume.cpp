#include <engine/core/Bytes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>

namespace engine::scene {
	namespace {
		// Nothing at all below: how deep a world without a height function is.
		constexpr float NO_GROUND = -1.0e9f;
		// Further than this from the world's zero a corner is not addressed.
		constexpr double TERRAIN_LATTICE_REACH = double(1 << 27);

		// The nearest step, halves away from zero as `std::lround` has it. That one is a call,
		// and an edit rounds every corner it reaches. Adding a half is exact in a double.
		int8_t Quantise(float distance, float voxel) {
			const double steps = std::clamp(distance / voxel * TERRAIN_DISTANCE_STEPS, -127.0f, 127.0f);
			return int8_t(steps < 0.0 ? steps - 0.5 : steps + 0.5);
		}

		struct ByKey {
			bool operator()(const TerrainPlacedBrick &brick, const TerrainBrickKey &key) const {
				return brick.Key < key;
			}
		};

		// Joins two distances with a fillet `blend` metres wide.
		float SmoothMinimum(float a, float b, float blend) {
			if (blend <= 0.0f) return std::min(a, b);
			const float mixed = std::max(blend - std::abs(a - b), 0.0f) / blend;
			return std::min(a, b) - mixed * mixed * blend * 0.25f;
		}

		// Whether an edit has the heights its shape needs.
		bool HeightsFit(const TerrainEdit &edit) {
			if (edit.Shape != TerrainBrushShape::Heights) return true;
			const auto columns = static_cast<size_t>(std::max(edit.HeightColumns, 0));
			return columns >= 2 && edit.Heights.size() >= columns * 2 && edit.Heights.size() % columns == 0 &&
				   std::ranges::all_of(edit.Heights, [](float metres) { return std::isfinite(metres); });
		}

		// Metres over the middle of the edit where its top is, `x` and `z` metres from there.
		float TopOf(const TerrainEdit &edit, float x, float z) {
			if (edit.Shape != TerrainBrushShape::Heights) return edit.Extent.Y;
			const auto columns = static_cast<size_t>(edit.HeightColumns);
			const size_t rows = edit.Heights.size() / columns;
			const auto along = [](float share, size_t count) {
				const float place = std::clamp(share, 0.0f, 1.0f) * float(count - 1);
				const size_t low = std::min(size_t(place), count - 2);
				return std::pair(low, place - float(low));
			};
			const auto [column, across] = along((x / edit.Extent.X + 1.0f) * 0.5f, columns);
			const auto [row, down] = along((z / edit.Extent.Z + 1.0f) * 0.5f, rows);
			const float *const at = edit.Heights.data() + row * columns + column;
			return std::lerp(
					   std::lerp(at[0], at[1], across), std::lerp(at[columns], at[columns + 1], across), down
				   ) -
				   edit.Extent.Y;
		}

		// @param top `TopOf` this place.
		float BrushDistance(const TerrainEdit &edit, float x, float y, float z, float top) {
			// Straight up, as the ground of a recipe is measured, so that the surface between
			// two columns is where the heights put it however steep it is there.
			if (edit.Shape == TerrainBrushShape::Heights)
				return std::max(
					{y - top, -edit.Extent.Y - y, std::abs(x) - edit.Extent.X, std::abs(z) - edit.Extent.Z}
				);
			if (edit.Shape == TerrainBrushShape::Ball)
				return std::sqrt(x * x + y * y + z * z) - edit.Extent.X;
			const float dx = std::abs(x) - edit.Extent.X, dy = std::abs(y) - edit.Extent.Y,
						dz = std::abs(z) - edit.Extent.Z;
			const float ox = std::max(dx, 0.0f), oy = std::max(dy, 0.0f), oz = std::max(dz, 0.0f);
			return std::sqrt(ox * ox + oy * oy + oz * oz) + std::min(std::max({dx, dy, dz}), 0.0f);
		}

		// The corners of one brick as an edit measures them.
		struct EditCorners {
			std::array<float, TERRAIN_BRICK> X, Y, Z;
			// `TopOf` each column.
			std::array<float, size_t(TERRAIN_BRICK) * TERRAIN_BRICK> Tops;
		};

		// No corner of a brick has less or more than this from the brush. The least may be too
		// low, as it is measured where the brush is nearest and no corner need be there. The
		// rest is exact: `BrushDistance` never falls, rounded or not, as a corner moves off.
		std::pair<float, float> BrushRange(const TerrainEdit &edit, const EditCorners &at) {
			const float low = at.Y.front(), high = at.Y.back();
			const float near = low > 0.0f ? low : high < 0.0f ? high : 0.0f;
			const float far = std::max(std::abs(low), std::abs(high));
			float least = std::numeric_limits<float>::max(), most = std::numeric_limits<float>::lowest();
			for (size_t z = 0; z < TERRAIN_BRICK; ++z)
				for (size_t x = 0; x < TERRAIN_BRICK; ++x) {
					const float top = at.Tops[z * TERRAIN_BRICK + x];
					if (edit.Shape == TerrainBrushShape::Heights) {
						const float side =
							std::max(std::abs(at.X[x]) - edit.Extent.X, std::abs(at.Z[z]) - edit.Extent.Z);
						least = std::min(least, std::max({low - top, -edit.Extent.Y - high, side}));
						most = std::max(most, std::max({high - top, -edit.Extent.Y - low, side}));
						continue;
					}
					least = std::min(least, BrushDistance(edit, at.X[x], near, at.Z[z], top));
					most = std::max(most, BrushDistance(edit, at.X[x], far, at.Z[z], top));
				}
			return {least, most};
		}

		// Whether an edit leaves every corner that is at least `brush` metres from it as it is
		// stored. Past four voxels a stored distance says no more than its sign.
		bool LeavesAlone(const TerrainEdit &edit, float voxel, float brush) {
			switch (edit.Kind) {
			case TerrainEditKind::Add:
			case TerrainEditKind::Subtract:
				return brush >= voxel * 4.0f + std::max(edit.Blend, 0.0f) * 2.0f;
			case TerrainEditKind::Smooth:
			case TerrainEditKind::Flatten:
			case TerrainEditKind::Paint:
				return brush > 0.0f;
			}
			return false;
		}

		// The ground of round bodies at the corners of a brick, as an edit stores it: past
		// four voxels only the side counts, so most blocks of corners cost one height.
		//
		// @param coarse Whether that may be done. A wide fillet reads further.
		void SampleRound(
			const TerrainField &field,
			const TerrainBrickKey &key,
			bool coarse,
			std::array<float, TERRAIN_BRICK_CORNERS> &out
		) {
			constexpr int32_t BLOCK = 4;
			const double voxel = field.VoxelSize;
			const double far = voxel * 14.0;
			const std::array<double, 3> low{
				double(key.X) * TERRAIN_BRICK, double(key.Y) * TERRAIN_BRICK, double(key.Z) * TERRAIN_BRICK
			};
			for (int32_t bz = 0; bz < TERRAIN_BRICK; bz += BLOCK)
				for (int32_t by = 0; by < TERRAIN_BRICK; by += BLOCK)
					for (int32_t bx = 0; bx < TERRAIN_BRICK; bx += BLOCK) {
						const double middle = coarse ? field.Round->RoughAt(
														   {(low[0] + bx + 1.5) * voxel,
															(low[1] + by + 1.5) * voxel,
															(low[2] + bz + 1.5) * voxel},
														   far
													   )
													 : 0.0;
						const bool near = std::abs(middle) <= far;
						for (int32_t z = bz; z < bz + BLOCK; ++z)
							for (int32_t y = by; y < by + BLOCK; ++y)
								for (int32_t x = bx; x < bx + BLOCK; ++x)
									out[TerrainCornerOf(x, y, z)] = near ? float(field.Round->DistanceAt(
																			   {(low[0] + x) * voxel,
																				(low[1] + y) * voxel,
																				(low[2] + z) * voxel}
																		   ))
																		 : float(middle);
					}
		}

		// A brick with every corner alike, placed nowhere.
		TerrainPlacedBrick AlikeBrick(int8_t distance, uint8_t material) {
			auto brick = std::make_shared<TerrainBrick>();
			brick->Distance.fill(distance);
			brick->Material.fill(material);
			const uint64_t signature = TerrainBrickSignature(*brick);
			return {{}, std::move(brick), signature};
		}
	}

	uint64_t TerrainBrickSignature(const TerrainBrick &brick) {
		uint64_t key = 1;
		const auto add = [&key](const auto &corners) {
			for (size_t at = 0; at < corners.size(); at += 8) {
				uint64_t word = 0;
				std::memcpy(&word, corners.data() + at, sizeof(word));
				key = TerrainMix(key, word);
			}
		};
		add(brick.Distance);
		add(brick.Material);
		return key == 0 ? 1 : key;
	}

	const TerrainBrick *TerrainVolume::Find(const TerrainBrickKey &key) const {
		const auto at = std::lower_bound(Placed.begin(), Placed.end(), key, ByKey{});
		return at != Placed.end() && at->Key == key ? at->Brick.get() : nullptr;
	}

	void TerrainVolume::Assign(std::vector<TerrainPlacedBrick> bricks) {
		std::erase_if(bricks, [](const TerrainPlacedBrick &brick) { return brick.Brick == nullptr; });
		if (!std::ranges::is_sorted(bricks, {}, &TerrainPlacedBrick::Key))
			std::ranges::stable_sort(bricks, {}, &TerrainPlacedBrick::Key);
		const auto spare = std::ranges::unique(bricks, {}, &TerrainPlacedBrick::Key);
		bricks.erase(spare.begin(), spare.end());
		if (bricks.size() > MAX_TERRAIN_BRICKS) bricks.resize(MAX_TERRAIN_BRICKS);
		for (TerrainPlacedBrick &brick : bricks)
			if (brick.Signature == 0) brick.Signature = TerrainBrickSignature(*brick.Brick);
		Placed = std::move(bricks);
	}

	bool TerrainVolume::Touches(const std::array<int32_t, 3> &low, const std::array<int32_t, 3> &high) const {
		if (Placed.empty()) return false;
		const TerrainBrickKey from = TerrainBrickOf(low[0], low[1], low[2]);
		const TerrainBrickKey to = TerrainBrickOf(high[0], high[1], high[2]);
		const auto inside = [&](const TerrainBrickKey &key) {
			return key.X >= from.X && key.X <= to.X && key.Y >= from.Y && key.Y <= to.Y && key.Z >= from.Z &&
				   key.Z <= to.Z;
		};
		const auto first = std::lower_bound(
			Placed.begin(), Placed.end(), TerrainBrickKey{from.X, INT32_MIN, INT32_MIN}, ByKey{}
		);
		for (auto at = first; at != Placed.end() && at->Key.X <= to.X; ++at)
			if (inside(at->Key)) return true;
		return false;
	}

	uint64_t
	TerrainVolume::Signature(const std::array<int32_t, 2> &low, const std::array<int32_t, 2> &high) const {
		const TerrainBrickKey from = TerrainBrickOf(low[0], 0, low[1]);
		const TerrainBrickKey to = TerrainBrickOf(high[0], 0, high[1]);
		uint64_t key = 0;
		auto at = std::lower_bound(
			Placed.begin(), Placed.end(), TerrainBrickKey{from.X, INT32_MIN, INT32_MIN}, ByKey{}
		);
		for (; at != Placed.end() && at->Key.X <= to.X; ++at) {
			if (at->Key.Z < from.Z || at->Key.Z > to.Z) continue;
			key = TerrainMix(key == 0 ? 1 : key, at->Signature);
			key = TerrainMix(key, uint64_t(uint32_t(at->Key.X)) << 32 | uint32_t(at->Key.Z));
			key = TerrainMix(key, uint32_t(at->Key.Y));
			if (key == 0) key = 1;
		}
		return key;
	}

	uint64_t TerrainVolume::SignatureInBox(
		const std::array<int32_t, 3> &low, const std::array<int32_t, 3> &high
	) const {
		const TerrainBrickKey from = TerrainBrickOf(low[0], low[1], low[2]);
		const TerrainBrickKey to = TerrainBrickOf(high[0], high[1], high[2]);
		uint64_t key = 0;
		auto at = std::lower_bound(Placed.begin(), Placed.end(), from, ByKey{});
		while (at != Placed.end() && at->Key.X <= to.X) {
			// Steps over the rows outside the box, as its bricks are few of many.
			const TerrainBrickKey &here = at->Key;
			if (here.Y < from.Y || here.Y > to.Y || here.Z < from.Z || here.Z > to.Z) {
				TerrainBrickKey next{here.X, from.Y, from.Z};
				if (here.Y > to.Y || (here.Y == to.Y && here.Z > to.Z))
					next = {here.X + 1, from.Y, from.Z};
				else if (here.Y >= from.Y)
					next = {here.X, here.Z > to.Z ? here.Y + 1 : here.Y, from.Z};
				at = std::lower_bound(at, Placed.end(), next, ByKey{});
				continue;
			}
			key = TerrainMix(key == 0 ? 1 : key, at->Signature);
			key = TerrainMix(key, uint64_t(uint32_t(here.X)) << 32 | uint32_t(here.Z));
			key = TerrainMix(key, uint32_t(here.Y));
			if (key == 0) key = 1;
			++at;
		}
		return key;
	}

	void TerrainVolume::Column(int32_t x, int32_t z, std::vector<int32_t> &heights) const {
		const auto first =
			std::lower_bound(Placed.begin(), Placed.end(), TerrainBrickKey{x, INT32_MIN, INT32_MIN}, ByKey{});
		for (auto at = first; at != Placed.end() && at->Key.X == x; ++at)
			if (at->Key.Z == z) heights.push_back(at->Key.Y);
	}

	float TerrainField::HeightAt(int32_t x, int32_t z) const {
		if (Ground == nullptr) return NO_GROUND;
		const float height = Ground(Context, double(x) * VoxelSize, double(z) * VoxelSize);
		return std::isfinite(height) ? height : NO_GROUND;
	}

	float TerrainField::DistanceAt(int32_t x, int32_t y, int32_t z, float height) const {
		if (Volume != nullptr && !Volume->Empty())
			if (const TerrainBrick *const brick = Volume->Find(TerrainBrickOf(x, y, z)))
				return float(brick->Distance[TerrainCornerOf(x, y, z)]) * VoxelSize / TERRAIN_DISTANCE_STEPS;
		if (Round != nullptr)
			return float(
				Round->DistanceAt({double(x) * VoxelSize, double(y) * VoxelSize, double(z) * VoxelSize})
			);
		return float(double(y) * VoxelSize) - height;
	}

	uint8_t TerrainField::MaterialAt(int32_t x, int32_t y, int32_t z) const {
		if (Volume == nullptr || Volume->Empty()) return TERRAIN_NATURAL;
		const TerrainBrick *const brick = Volume->Find(TerrainBrickOf(x, y, z));
		return brick != nullptr ? brick->Material[TerrainCornerOf(x, y, z)] : TERRAIN_NATURAL;
	}

	bool TerrainEditReach(
		const TerrainEdit &edit, float voxelSize, std::array<int32_t, 3> &low, std::array<int32_t, 3> &high
	) {
		const std::array<float, 3> half = edit.Shape == TerrainBrushShape::Ball
											  ? std::array{edit.Extent.X, edit.Extent.X, edit.Extent.X}
											  : std::array{edit.Extent.X, edit.Extent.Y, edit.Extent.Z};
		if (!(voxelSize > 0.0f) || !std::isfinite(edit.Blend) || !std::isfinite(edit.Strength) ||
			!HeightsFit(edit))
			return false;
		// Distances are written a few voxels past the shape, so the new surface has
		// true ones on both sides.
		const double margin = std::max(edit.Blend, 0.0f) + voxelSize * 4.0;
		for (size_t axis = 0; axis < 3; ++axis) {
			if (!std::isfinite(edit.Centre[axis]) || !std::isfinite(half[axis]) || half[axis] <= 0.0f)
				return false;
			const double from = (edit.Centre[axis] - half[axis] - margin) / voxelSize;
			const double to = (edit.Centre[axis] + half[axis] + margin) / voxelSize;
			if (from < -TERRAIN_LATTICE_REACH || to > TERRAIN_LATTICE_REACH) return false;
			low[axis] = int32_t(std::floor(from));
			high[axis] = int32_t(std::ceil(to));
			const bool isWide = edit.Shape == TerrainBrushShape::Heights && axis != 1;
			if (high[axis] - low[axis] >= (isWide ? MAX_TERRAIN_HEIGHT_CORNERS : MAX_TERRAIN_EDIT_CORNERS))
				return false;
		}
		return true;
	}

	bool WorkOutTerrainEdit(
		const TerrainField &field, const TerrainEdit &edit, std::vector<TerrainPlacedBrick> &made
	) {
		made.clear();
		// These fall off from the middle of a ball or a box, and a list of heights has none.
		if (edit.Shape == TerrainBrushShape::Heights &&
			(edit.Kind == TerrainEditKind::Smooth || edit.Kind == TerrainEditKind::Flatten))
			return false;
		std::array<int32_t, 3> low{}, high{};
		if (!TerrainEditReach(edit, field.VoxelSize, low, high)) return false;
		const float voxel = field.VoxelSize;
		const float strength = std::clamp(edit.Strength, 0.0f, 1.0f);
		const TerrainBrickKey first = TerrainBrickOf(low[0], low[1], low[2]);
		const TerrainBrickKey last = TerrainBrickOf(high[0], high[1], high[2]);

		// What the inside of an added or removed shape is, far from its side. Most of a large
		// edit is that, so it is one brick for all of them, signed once.
		const bool adds = edit.Kind == TerrainEditKind::Add;
		const bool fills = adds || edit.Kind == TerrainEditKind::Subtract;
		const TerrainPlacedBrick within =
			fills ? AlikeBrick(adds ? int8_t(-127) : int8_t(127), adds ? edit.Material : TERRAIN_NATURAL)
				  : TerrainPlacedBrick{};

		// Level ground lies across this way.
		const PlanetPlace way =
			field.Round != nullptr ? field.Round->UpAt(edit.Centre) : PlanetPlace{0.0, 1.0, 0.0};
		const std::array<float, 3> upward{float(way[0]), float(way[1]), float(way[2])};

		// The bricks above and below each other share their heights, which are most of
		// the cost, and each such column is worked out by itself.
		const int32_t across = last.X - first.X + 1, columns = across * (last.Z - first.Z + 1);
		std::vector<std::vector<TerrainPlacedBrick>> found{size_t(columns)};
		const auto column = [&](int32_t index) {
			const int32_t bx = first.X + index % across, bz = first.Z + index / across;
			std::vector<TerrainPlacedBrick> &out = found[size_t(index)];
			EditCorners at;
			for (int32_t part = 0; part < TERRAIN_BRICK; ++part) {
				at.X[size_t(part)] = float(double(bx * TERRAIN_BRICK + part) * voxel - edit.Centre[0]);
				at.Z[size_t(part)] = float(double(bz * TERRAIN_BRICK + part) * voxel - edit.Centre[2]);
			}
			for (size_t z = 0; z < TERRAIN_BRICK; ++z)
				for (size_t x = 0; x < TERRAIN_BRICK; ++x)
					at.Tops[z * TERRAIN_BRICK + x] = TopOf(edit, at.X[x], at.Z[z]);

			// The ground's heights, with one more on every side for what evens it out. Only
			// asked for when a brick of this column needs them.
			constexpr int32_t WIDE = TERRAIN_BRICK + 2;
			std::array<float, size_t(WIDE) * WIDE> heights;
			const auto height = [&](int32_t x, int32_t z) {
				return heights[size_t(z + 1) * WIDE + size_t(x + 1)];
			};
			bool sampled = false;
			float lowest = std::numeric_limits<float>::max(), highest = std::numeric_limits<float>::lowest();
			const auto sample = [&] {
				if (std::exchange(sampled, true) || field.Round != nullptr) return;
				const int32_t more = edit.Kind == TerrainEditKind::Smooth ? 1 : 0;
				for (int32_t z = -more; z < TERRAIN_BRICK + more; ++z)
					for (int32_t x = -more; x < TERRAIN_BRICK + more; ++x) {
						const float up = field.HeightAt(bx * TERRAIN_BRICK + x, bz * TERRAIN_BRICK + z);
						heights[size_t(z + 1) * WIDE + size_t(x + 1)] = up;
						lowest = std::min(lowest, up);
						highest = std::max(highest, up);
					}
			};

			// Where a brick is worked out, and only those that are new are copied from.
			TerrainBrick brick;
			std::array<float, TERRAIN_BRICK_CORNERS> stands;
			// The ground as it grew, where it is round.
			std::array<float, TERRAIN_BRICK_CORNERS> round;
			for (int32_t by = first.Y; by <= last.Y; ++by) {
				const TerrainBrickKey key{bx, by, bz};
				std::array<float, TERRAIN_BRICK> ups;
				for (int32_t y = 0; y < TERRAIN_BRICK; ++y) {
					const double up = double(by * TERRAIN_BRICK + y) * voxel;
					ups[size_t(y)] = float(up);
					at.Y[size_t(y)] = float(up - edit.Centre[1]);
				}
				const auto [least, most] = BrushRange(edit, at);
				if (LeavesAlone(edit, voxel, least)) continue;
				sample();
				if (field.Round != nullptr) SampleRound(field, key, edit.Blend <= voxel * 8.0f, round);
				const TerrainBrick *const old = field.Volume != nullptr ? field.Volume->Find(key) : nullptr;
				// Added ground is the edit's own material except where the ground as it grew is
				// deeper than the shape, and removed ground keeps what was built there.
				bool alike = fills && most <= voxel * -4.0f;
				// No corner of the ground as it grew is further in than the one, nor further out
				// than the other.
				float deepest = ups.front() - highest, clearest = ups.back() - lowest;
				if (alike && field.Round != nullptr) {
					const auto [inmost, outmost] = std::ranges::minmax(round);
					deepest = inmost, clearest = outmost;
				}
				if (alike && !adds) alike = old == nullptr;
				if (alike && adds && old == nullptr && edit.Material != TERRAIN_NATURAL)
					alike = most < deepest + voxel;
				if (alike) {
					if (old != nullptr && *old == *within.Brick) continue;
					// Whether the ground grew just as solid, or as open, over all of the brick.
					const bool grown =
						adds ? Quantise(clearest, voxel) == -127 : Quantise(deepest, voxel) == 127;
					const bool natural = grown && within.Brick->Material.front() == TERRAIN_NATURAL;
					if (!natural)
						out.push_back({key, within.Brick, within.Signature});
					else if (old != nullptr)
						out.push_back({key, nullptr, 0});
					continue;
				}

				size_t corner = 0;
				const auto grew = [&](int32_t x, int32_t y, int32_t z) {
					return field.Round != nullptr ? round[TerrainCornerOf(x, y, z)]
												  : ups[size_t(y)] - height(x, z);
				};
				for (int32_t z = 0; z < TERRAIN_BRICK; ++z)
					for (int32_t y = 0; y < TERRAIN_BRICK; ++y)
						for (int32_t x = 0; x < TERRAIN_BRICK; ++x, ++corner)
							stands[corner] =
								old != nullptr ? float(old->Distance[corner]) * voxel / TERRAIN_DISTANCE_STEPS
											   : grew(x, y, z);
				// The ground beside a corner, which is mostly in this brick too.
				const auto beside = [&](int32_t x, int32_t y, int32_t z) {
					if (((x | y | z) & ~(TERRAIN_BRICK - 1)) == 0) return stands[TerrainCornerOf(x, y, z)];
					return field.DistanceAt(
						bx * TERRAIN_BRICK + x,
						by * TERRAIN_BRICK + y,
						bz * TERRAIN_BRICK + z,
						field.Round != nullptr ? 0.0f : height(x, z)
					);
				};
				bool natural = true;
				corner = 0;
				for (int32_t z = 0; z < TERRAIN_BRICK; ++z) {
					for (int32_t y = 0; y < TERRAIN_BRICK; ++y) {
						for (int32_t x = 0; x < TERRAIN_BRICK; ++x, ++corner) {
							const float before = stands[corner];
							uint8_t material = old != nullptr ? old->Material[corner] : TERRAIN_NATURAL;
							float after = before;
							const float brush = BrushDistance(
								edit,
								at.X[size_t(x)],
								at.Y[size_t(y)],
								at.Z[size_t(z)],
								at.Tops[size_t(z) * TERRAIN_BRICK + size_t(x)]
							);
							// One inside the brush and falling to nothing at its edge.
							const auto inside = [&] {
								return std::clamp(-brush / std::max(edit.Extent.X * 0.5f, voxel), 0.0f, 1.0f);
							};
							switch (edit.Kind) {
							case TerrainEditKind::Add:
								after = SmoothMinimum(before, brush, edit.Blend);
								if (brush < before + voxel && brush < voxel) material = edit.Material;
								break;
							case TerrainEditKind::Subtract:
								after = -SmoothMinimum(-before, brush, edit.Blend);
								break;
							case TerrainEditKind::Smooth: {
								const float share = inside();
								if (share <= 0.0f) break;
								const float around =
									(beside(x - 1, y, z) + beside(x + 1, y, z) + beside(x, y - 1, z) +
									 beside(x, y + 1, z) + beside(x, y, z - 1) + beside(x, y, z + 1)) /
									6.0f;
								after = before + (around - before) * strength * share;
								break;
							}
							case TerrainEditKind::Flatten:
								after = before + (at.X[size_t(x)] * upward[0] + at.Y[size_t(y)] * upward[1] +
												  at.Z[size_t(z)] * upward[2] - before) *
													 strength * inside();
								break;
							case TerrainEditKind::Paint:
								if (brush <= 0.0f) material = edit.Material;
								break;
							}
							const int8_t stored = Quantise(after, voxel);
							brick.Distance[corner] = stored;
							brick.Material[corner] = material;
							natural = natural && material == TERRAIN_NATURAL &&
									  stored == Quantise(grew(x, y, z), voxel);
						}
					}
				}
				if (old != nullptr ? brick == *old : natural) continue;
				if (natural)
					out.push_back({key, nullptr, 0});
				else
					out.push_back(
						{key, std::make_shared<const TerrainBrick>(brick), TerrainBrickSignature(brick)}
					);
			}
		};
		parallel::Jobs::For(
			size_t(columns),
			1,
			[&](size_t from, size_t to) {
				for (size_t index = from; index < to; ++index)
					column(int32_t(index));
			},
			2
		);
		for (std::vector<TerrainPlacedBrick> &rows : found)
			std::ranges::move(rows, std::back_inserter(made));
		return true;
	}

	// Runs of (length - 1, value) that cover the brick: its distances, then its
	// materials.
	namespace {
		template <class T>
		void WriteRuns(core::ByteWriter &writer, const std::array<T, TERRAIN_BRICK_CORNERS> &corners) {
			static_assert(sizeof(T) == 1 && std::endian::native == std::endian::little);
			std::array<uint8_t, TERRAIN_BRICK_CORNERS * 2> runs;
			size_t made = 0;
			for (size_t at = 0; at < corners.size();) {
				const auto value = uint8_t(corners[at]);
				const size_t most = std::min<size_t>(256, corners.size() - at);
				// Eight corners at a time, as most of a brick is long runs.
				size_t length = 1;
				while (length < most) {
					if (most - length < sizeof(uint64_t)) {
						if (corners[at + length] != corners[at]) break;
						++length;
						continue;
					}
					uint64_t next = 0;
					std::memcpy(&next, corners.data() + at + length, sizeof(next));
					next ^= 0x0101010101010101ull * value;
					if (next != 0) {
						length += size_t(std::countr_zero(next)) / 8;
						break;
					}
					length += sizeof(next);
				}
				runs[made++] = uint8_t(length - 1);
				runs[made++] = value;
				at += length;
			}
			writer.WriteRaw(runs.data(), made);
		}

		template <class T>
		bool ReadRuns(core::ByteReader &reader, std::array<T, TERRAIN_BRICK_CORNERS> &corners) {
			for (size_t corner = 0; corner < corners.size();) {
				const size_t length = size_t(reader.ReadUInt8()) + 1;
				const uint8_t value = reader.ReadUInt8();
				if (reader.Failed() || length > corners.size() - corner) return false;
				std::fill_n(corners.begin() + std::ptrdiff_t(corner), length, T(value));
				corner += length;
			}
			return true;
		}
	}

	void WriteTerrainBrick(core::ByteWriter &writer, const TerrainBrick &brick) {
		WriteRuns(writer, brick.Distance);
		WriteRuns(writer, brick.Material);
	}

	bool ReadTerrainBrick(core::ByteReader &reader, TerrainBrick &out) {
		// A layer nobody can name would be read past the end of the list.
		return ReadRuns(reader, out.Distance) && ReadRuns(reader, out.Material) &&
			   std::ranges::all_of(out.Material, [](uint8_t layer) {
				   return layer == TERRAIN_NATURAL || layer < MAXIMUM_TERRAIN_LAYERS;
			   });
	}
}
