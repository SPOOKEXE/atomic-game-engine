#include "GrownCorners.hpp"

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
#include <optional>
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

		// Whether an edit asks of ground more than four voxels from its surface only on which side
		// of it a corner is. Ground of its own material also asks which of the two is deeper.
		bool AsksSides(const TerrainEdit &edit) {
			return edit.Kind == TerrainEditKind::Subtract ||
				   (edit.Kind == TerrainEditKind::Add && edit.Material == TERRAIN_NATURAL);
		}

		// The ground of round bodies as it grew at the corners of one brick, read a block of
		// corners at a time and only where somebody asks, for each corner costs a height.
		class RoundCorners {
		  public:
			static constexpr int32_t BLOCK = 4;
			static constexpr size_t BLOCKS = TERRAIN_BRICK_CORNERS / (BLOCK * BLOCK * BLOCK);

			// @param keeps Whether what is read is kept for whoever asks next.
			RoundCorners(
				const TerrainField &field, const TerrainEdit &edit, const TerrainBrickKey &key, bool keeps
			)
				: Ground(*field.Round), Voxel(field.VoxelSize), Key(key),
				  // A wide fillet reads further.
				  Coarse(edit.Blend <= field.VoxelSize * 8.0f),
				  Sides(
					  Coarse && AsksSides(edit) ? Voxel * 5.5 + double(std::max(edit.Blend, 0.0f)) * 1.25
												: 0.0
				  ),
				  Kept(detail::GrownBrickOf(Ground.Signature(), field.VoxelSize, key, keeps)) {}

			static size_t BlockOf(int32_t x, int32_t y, int32_t z) {
				return size_t(
					x / BLOCK + (y / BLOCK + z / BLOCK * (TERRAIN_BRICK / BLOCK)) * (TERRAIN_BRICK / BLOCK)
				);
			}
			// Runs `with(x, y, z)` for the corners of a block.
			template <class With> static void Each(size_t block, With &&with) {
				constexpr int32_t SIDE = TERRAIN_BRICK / BLOCK;
				const auto at = int32_t(block);
				const int32_t bx = at % SIDE * BLOCK, by = at / SIDE % SIDE * BLOCK,
							  bz = at / SIDE / SIDE * BLOCK;
				for (int32_t z = bz; z < bz + BLOCK; ++z)
					for (int32_t y = by; y < by + BLOCK; ++y)
						for (int32_t x = bx; x < bx + BLOCK; ++x)
							with(x, y, z);
			}

			// Reads a block. Several threads may read one brick as long as each has blocks of its own;
			// `Took` then says that they are there.
			void Read(size_t block) {
				constexpr int32_t SIDE = TERRAIN_BRICK / BLOCK, FAR = BLOCK - 1;
				const auto at = int32_t(block);
				const std::array<int32_t, 3> low{
					at % SIDE * BLOCK, at / SIDE % SIDE * BLOCK, at / SIDE / SIDE * BLOCK
				};
				const double far = Voxel * 14.0;
				const auto fill = [&](float value) {
					Each(block, [&](int32_t x, int32_t y, int32_t z) {
						Values[TerrainCornerOf(x, y, z)] = value;
					});
				};
				double middle = 0.0;
				if (Coarse) {
					middle = Ground.RoughAt(PlaceOf(low[0] + 1.5, low[1] + 1.5, low[2] + 1.5), far);
					if (std::abs(middle) > far) return fill(float(middle));
				}
				// Off the ground at its eight ends, a block is off it in between: those are never more
				// than two corners away.
				uint32_t ends = 0;
				if (Sides > 0.0 && std::abs(middle) > Voxel * 4.0) {
					bool isOff = true;
					for (; ends < 8 && isOff; ++ends) {
						const int32_t x = low[0] + int32_t(ends & 1) * FAR,
									  y = low[1] + int32_t(ends >> 1 & 1) * FAR,
									  z = low[2] + int32_t(ends >> 2) * FAR;
						const float value = Values[TerrainCornerOf(x, y, z)] = At(x, y, z);
						isOff = std::abs(value) >= Sides && (value < 0.0f) == (middle < 0.0);
					}
					if (isOff) return fill(middle < 0.0 ? -float(far) : float(far));
				}
				Each(block, [&](int32_t x, int32_t y, int32_t z) {
					const auto end = [](int32_t place) { return (place & (BLOCK - 1)) % FAR == 0; };
					const uint32_t which = uint32_t((x & FAR) != 0) | uint32_t((y & FAR) != 0) << 1 |
										   uint32_t((z & FAR) != 0) << 2;
					if (end(x) && end(y) && end(z) && which < ends) return;
					Values[TerrainCornerOf(x, y, z)] = At(x, y, z);
				});
			}
			void Took(uint64_t blocks) {
				Known |= blocks;
			}

			// The blocks of a set, a bit for each, are there from now on.
			void Need(uint64_t blocks) {
				for (uint64_t left = blocks & ~Known; left != 0; left &= left - 1)
					Read(size_t(std::countr_zero(left)));
				Known |= blocks;
			}
			// Metres from the ground, right to within four voxels of it and on the right side past that.
			float Get(int32_t x, int32_t y, int32_t z) {
				Need(uint64_t(1) << BlockOf(x, y, z));
				return Values[TerrainCornerOf(x, y, z)];
			}
			const std::array<float, TERRAIN_BRICK_CORNERS> &All() {
				Need(~uint64_t(0));
				return Values;
			}
			uint64_t Has() const {
				return Known;
			}
			const TerrainBrickKey &Of() const {
				return Key;
			}

		  private:
			PlanetPlace PlaceOf(double x, double y, double z) const {
				return {
					(double(Key.X) * TERRAIN_BRICK + x) * Voxel,
					(double(Key.Y) * TERRAIN_BRICK + y) * Voxel,
					(double(Key.Z) * TERRAIN_BRICK + z) * Voxel
				};
			}
			float At(int32_t x, int32_t y, int32_t z) const {
				const size_t corner = TerrainCornerOf(x, y, z);
				if (Kept != nullptr)
					if (const float held = Kept->At(corner); !std::isnan(held)) return held;
				const auto grown = float(Ground.DistanceAt(PlaceOf(x, y, z)));
				if (Kept != nullptr) Kept->Set(corner, grown);
				return grown;
			}

			const RoundGround &Ground;
			double Voxel;
			TerrainBrickKey Key;
			// Whether a block far from the ground is read as one.
			bool Coarse;
			// Metres from the ground past which only the side counts, or zero.
			double Sides;
			std::shared_ptr<detail::GrownBrick> Kept;
			uint64_t Known = 0;
			std::array<float, TERRAIN_BRICK_CORNERS> Values;
		};
		static_assert(RoundCorners::BLOCKS == 64);

		// The blocks of a brick whose stored distances hang on the ground that is there. Where a
		// shape is added or taken away more than four voxels deep they do not.
		uint64_t BlocksOnGround(const TerrainEdit &edit, float voxel, const EditCorners &at) {
			if (!AsksSides(edit)) return ~uint64_t(0);
			// A list of heights may be deepest anywhere, and the others are the less deep the
			// further a corner is from the middle along any axis.
			const bool all = edit.Shape == TerrainBrushShape::Heights;
			const auto isFurther = [](const std::array<float, TERRAIN_BRICK> &along, int32_t corner) {
				const auto first = size_t(corner & ~(RoundCorners::BLOCK - 1));
				const float low = std::abs(along[first]),
							high = std::abs(along[first + RoundCorners::BLOCK - 1]);
				return size_t(corner) == (low > high ? first : first + RoundCorners::BLOCK - 1);
			};
			uint64_t blocks = 0;
			for (size_t block = 0; block < RoundCorners::BLOCKS; ++block)
				RoundCorners::Each(block, [&](int32_t x, int32_t y, int32_t z) {
					if (!all && !(isFurther(at.X, x) && isFurther(at.Y, y) && isFurther(at.Z, z))) return;
					const float top = at.Tops[size_t(z) * TERRAIN_BRICK + size_t(x)];
					if (BrushDistance(edit, at.X[size_t(x)], at.Y[size_t(y)], at.Z[size_t(z)], top) >
						voxel * -4.0f)
						blocks |= uint64_t(1) << block;
				});
			return blocks;
		}

		// Whether the ground grew just as solid, or as open, at every corner of a brick.
		//
		// @param up Which way is out of the ground.
		bool GrewAlike(RoundCorners &round, const std::array<float, 3> &up, float voxel, bool solid) {
			// The first to be otherwise is the one furthest out, or in.
			const auto end = [&](size_t axis) { return (up[axis] >= 0.0f) == solid ? TERRAIN_BRICK - 1 : 0; };
			const auto is = [&](float distance) { return Quantise(distance, voxel) == (solid ? -127 : 127); };
			if (!is(round.Get(end(0), end(1), end(2)))) return false;
			for (size_t block = 0; block < RoundCorners::BLOCKS; ++block) {
				bool all = true;
				RoundCorners::Each(block, [&](int32_t x, int32_t y, int32_t z) {
					all = all && is(round.Get(x, y, z));
				});
				if (!all) return false;
			}
			return true;
		}

		// Whether a brick stores what grew there. Most of those asked about do not, so the corners
		// that would show it come first.
		//
		// @param adds Whether ground was added, and not taken away.
		bool IsAsGrown(
			const TerrainBrick &brick,
			RoundCorners &round,
			const std::array<float, 3> &up,
			float voxel,
			bool adds
		) {
			const auto is = [&](size_t block) {
				bool all = true;
				RoundCorners::Each(block, [&](int32_t x, int32_t y, int32_t z) {
					all = all &&
						  brick.Distance[TerrainCornerOf(x, y, z)] == Quantise(round.Get(x, y, z), voxel);
				});
				return all;
			};
			const uint64_t had = round.Has();
			for (uint64_t left = had; left != 0; left &= left - 1)
				if (!is(size_t(std::countr_zero(left)))) return false;
			// The deepest open corner was ground once, and the highest solid one was not.
			size_t best = 0;
			float furthest = std::numeric_limits<float>::lowest();
			for (size_t corner = 0; corner < TERRAIN_BRICK_CORNERS; ++corner) {
				if ((brick.Distance[corner] < 0) != adds) continue;
				const float out = float(corner % TERRAIN_BRICK) * up[0] +
								  float(corner / TERRAIN_BRICK % TERRAIN_BRICK) * up[1] +
								  float(corner / TERRAIN_BRICK / TERRAIN_BRICK) * up[2];
				if (const float far = adds ? out : -out; far > furthest) best = corner, furthest = far;
			}
			const auto first = int32_t(best);
			if (!is(RoundCorners::BlockOf(
					first % TERRAIN_BRICK,
					first / TERRAIN_BRICK % TERRAIN_BRICK,
					first / TERRAIN_BRICK / TERRAIN_BRICK
				)))
				return false;
			for (uint64_t left = ~had; left != 0; left &= left - 1)
				if (!is(size_t(std::countr_zero(left)))) return false;
			return true;
		}

		// Sets the corners of an edit to those of a brick.
		//@{
		void SetAcross(const TerrainEdit &edit, float voxel, int32_t bx, int32_t bz, EditCorners &at) {
			for (int32_t part = 0; part < TERRAIN_BRICK; ++part) {
				at.X[size_t(part)] = float(double(bx * TERRAIN_BRICK + part) * voxel - edit.Centre[0]);
				at.Z[size_t(part)] = float(double(bz * TERRAIN_BRICK + part) * voxel - edit.Centre[2]);
			}
			for (size_t z = 0; z < TERRAIN_BRICK; ++z)
				for (size_t x = 0; x < TERRAIN_BRICK; ++x)
					at.Tops[z * TERRAIN_BRICK + x] = TopOf(edit, at.X[x], at.Z[z]);
		}
		void SetUp(const TerrainEdit &edit, float voxel, int32_t by, EditCorners &at) {
			for (int32_t y = 0; y < TERRAIN_BRICK; ++y)
				at.Y[size_t(y)] = float(double(by * TERRAIN_BRICK + y) * voxel - edit.Centre[1]);
		}
		//@}

		// Reads the round ground a small edit will ask for on every thread, a few blocks to each: it
		// is nearly all of the work and lies in a handful of bricks.
		std::vector<RoundCorners> ReadGroundAhead(
			const TerrainField &field,
			const TerrainEdit &edit,
			const TerrainBrickKey &first,
			const TerrainBrickKey &last
		) {
			const float voxel = field.VoxelSize;
			const bool fills = edit.Kind == TerrainEditKind::Add || edit.Kind == TerrainEditKind::Subtract;
			std::vector<RoundCorners> bricks;
			// The bricks' blocks: one for each bit.
			std::vector<uint64_t> asked;
			std::vector<std::pair<uint32_t, uint32_t>> blocks;
			// They stay where they are, for they are large.
			bricks.reserve(
				size_t(last.X - first.X + 1) * size_t(last.Y - first.Y + 1) * size_t(last.Z - first.Z + 1)
			);
			EditCorners at;
			for (int32_t bz = first.Z; bz <= last.Z; ++bz)
				for (int32_t bx = first.X; bx <= last.X; ++bx) {
					SetAcross(edit, voxel, bx, bz, at);
					for (int32_t by = first.Y; by <= last.Y; ++by) {
						SetUp(edit, voxel, by, at);
						const auto [least, most] = BrushRange(edit, at);
						if (LeavesAlone(edit, voxel, least) || (fills && most <= voxel * -4.0f)) continue;
						// What was edited before hides the ground.
						if (field.Volume != nullptr && field.Volume->Find({bx, by, bz}) != nullptr) continue;
						for (uint64_t left = asked.emplace_back(BlocksOnGround(edit, voxel, at)); left != 0;
							 left &= left - 1)
							blocks.emplace_back(uint32_t(bricks.size()), uint32_t(std::countr_zero(left)));
						bricks.emplace_back(field, edit, TerrainBrickKey{bx, by, bz}, true);
					}
				}
			parallel::Jobs::For(
				blocks.size(),
				2,
				[&](size_t from, size_t to) {
					for (size_t index = from; index < to; ++index)
						bricks[blocks[index].first].Read(blocks[index].second);
				},
				2
			);
			for (size_t index = 0; index < bricks.size(); ++index)
				bricks[index].Took(asked[index]);
			return bricks;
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

	const TerrainPlacedBrick *TerrainVolume::FindPlaced(const TerrainBrickKey &key) const {
		const auto after = std::ranges::upper_bound(Firsts, key);
		if (after == Firsts.begin()) return nullptr;
		const Leaf &leaf = *Leaves[size_t(after - Firsts.begin()) - 1];
		const auto at = std::ranges::lower_bound(leaf, key, {}, &TerrainPlacedBrick::Key);
		return at != leaf.end() && at->Key == key ? &*at : nullptr;
	}

	TerrainVolume::Iterator TerrainVolume::From(const TerrainBrickKey &key) const {
		const auto *const first = Leaves.data();
		const auto after = std::ranges::upper_bound(Firsts, key);
		if (after == Firsts.begin()) return {first, 0};
		const size_t index = size_t(after - Firsts.begin()) - 1;
		const Leaf &leaf = *Leaves[index];
		const auto at = std::ranges::lower_bound(leaf, key, {}, &TerrainPlacedBrick::Key);
		if (at == leaf.end()) return {first + index + 1, 0};
		return {first + index, size_t(at - leaf.begin())};
	}

	void TerrainVolume::Append(std::vector<TerrainPlacedBrick> bricks) {
		if (bricks.empty()) return;
		Count += bricks.size();
		if (bricks.size() <= LEAF) {
			Firsts.push_back(bricks.front().Key);
			Leaves.push_back(std::make_shared<const Leaf>(std::move(bricks)));
			return;
		}
		// Three quarters full, so the next few that come do not cut them again.
		const size_t parts = (bricks.size() + LEAF * 3 / 4 - 1) / (LEAF * 3 / 4);
		for (size_t part = 0; part < parts; ++part) {
			const auto from = bricks.begin() + std::ptrdiff_t(bricks.size() * part / parts);
			const auto to = bricks.begin() + std::ptrdiff_t(bricks.size() * (part + 1) / parts);
			Firsts.push_back(from->Key);
			Leaves.push_back(
				std::make_shared<const Leaf>(std::make_move_iterator(from), std::make_move_iterator(to))
			);
		}
	}

	void TerrainVolume::Limit() {
		while (Count > MAX_TERRAIN_BRICKS) {
			Leaf last = *Leaves.back();
			Count -= last.size();
			Leaves.pop_back();
			Firsts.pop_back();
			if (Count >= MAX_TERRAIN_BRICKS) continue;
			last.resize(MAX_TERRAIN_BRICKS - Count);
			Append(std::move(last));
		}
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
		Leaves.clear();
		Firsts.clear();
		Count = 0;
		Append(std::move(bricks));
	}

	void TerrainVolume::Replace(std::span<const TerrainPlacedBrick> changes) {
		if (changes.empty()) return;
		TerrainVolume made;
		made.Leaves.reserve(Leaves.size() + 1);
		made.Firsts.reserve(Leaves.size() + 1);
		size_t leaf = 0;
		const auto keep = [&](size_t to) {
			for (; leaf < to; ++leaf) {
				made.Count += Leaves[leaf]->size();
				made.Firsts.push_back(Firsts[leaf]);
				made.Leaves.push_back(std::move(Leaves[leaf]));
			}
		};
		static const Leaf NONE;
		for (size_t next = 0; next < changes.size();) {
			// The leaf the change belongs in, and all others that do.
			const auto after = std::ranges::upper_bound(Firsts, changes[next].Key);
			const size_t at = after == Firsts.begin() ? 0 : size_t(after - Firsts.begin()) - 1;
			keep(std::min(at, Leaves.size()));
			size_t last = next + 1;
			while (last < changes.size() && (at + 1 >= Firsts.size() || changes[last].Key < Firsts[at + 1]))
				++last;
			const Leaf &old = at < Leaves.size() ? *Leaves[at] : NONE;
			Leaf mixed;
			mixed.reserve(old.size() + last - next);
			auto stays = old.begin();
			for (; next < last; ++next) {
				const TerrainPlacedBrick &change = changes[next];
				for (; stays != old.end() && stays->Key < change.Key; ++stays)
					mixed.push_back(*stays);
				if (stays != old.end() && stays->Key == change.Key) ++stays;
				if (change.Brick == nullptr) continue;
				mixed.push_back(change);
				if (change.Signature == 0) mixed.back().Signature = TerrainBrickSignature(*change.Brick);
			}
			mixed.insert(mixed.end(), stays, old.end());
			made.Append(std::move(mixed));
			leaf = std::min(at + 1, Leaves.size());
		}
		keep(Leaves.size());
		*this = std::move(made);
		Limit();
		// Leaves that lost most of theirs are joined, or a search would go over many for few.
		if (Leaves.size() > 16 && Leaves.size() > Count / (LEAF / 8)) {
			std::vector<TerrainPlacedBrick> all;
			all.reserve(Count);
			for (const TerrainPlacedBrick &brick : Bricks())
				all.push_back(brick);
			Assign(std::move(all));
		}
	}

	bool TerrainVolume::Touches(const std::array<int32_t, 3> &low, const std::array<int32_t, 3> &high) const {
		if (Count == 0) return false;
		const TerrainBrickKey from = TerrainBrickOf(low[0], low[1], low[2]);
		const TerrainBrickKey to = TerrainBrickOf(high[0], high[1], high[2]);
		bool any = false;
		EachIn(from, to, [&](const TerrainPlacedBrick &) { return !(any = true); });
		return any;
	}

	uint64_t
	TerrainVolume::Signature(const std::array<int32_t, 2> &low, const std::array<int32_t, 2> &high) const {
		const TerrainBrickKey from = TerrainBrickOf(low[0], 0, low[1]);
		const TerrainBrickKey to = TerrainBrickOf(high[0], 0, high[1]);
		uint64_t key = 0;
		const auto end = Bricks().end();
		for (auto at = From({from.X, INT32_MIN, INT32_MIN}); at != end && at->Key.X <= to.X; ++at) {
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
		uint64_t key = 0;
		EachIn(
			TerrainBrickOf(low[0], low[1], low[2]),
			TerrainBrickOf(high[0], high[1], high[2]),
			[&](const TerrainPlacedBrick &brick) {
				key = TerrainMix(key == 0 ? 1 : key, brick.Signature);
				key = TerrainMix(key, uint64_t(uint32_t(brick.Key.X)) << 32 | uint32_t(brick.Key.Z));
				key = TerrainMix(key, uint32_t(brick.Key.Y));
				if (key == 0) key = 1;
				return true;
			}
		);
		return key;
	}

	void TerrainVolume::Column(int32_t x, int32_t z, std::vector<int32_t> &heights) const {
		const auto end = Bricks().end();
		for (auto at = From({x, INT32_MIN, INT32_MIN}); at != end && at->Key.X == x; ++at)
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
		// A large edit has a column for every thread.
		constexpr int32_t FEW_COLUMNS = 25;
		std::vector<RoundCorners> ahead;
		if (field.Round != nullptr && columns <= FEW_COLUMNS)
			ahead = ReadGroundAhead(field, edit, first, last);
		const auto column = [&](int32_t index) {
			const int32_t bx = first.X + index % across, bz = first.Z + index / across;
			std::vector<TerrainPlacedBrick> &out = found[size_t(index)];
			EditCorners at;
			SetAcross(edit, voxel, bx, bz, at);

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
			std::optional<RoundCorners> own;
			for (int32_t by = first.Y; by <= last.Y; ++by) {
				const TerrainBrickKey key{bx, by, bz};
				std::array<float, TERRAIN_BRICK> ups;
				for (int32_t y = 0; y < TERRAIN_BRICK; ++y)
					ups[size_t(y)] = float(double(by * TERRAIN_BRICK + y) * voxel);
				SetUp(edit, voxel, by, at);
				const auto [least, most] = BrushRange(edit, at);
				if (LeavesAlone(edit, voxel, least)) continue;
				sample();
				RoundCorners *round = nullptr;
				if (field.Round != nullptr) {
					const auto made = std::ranges::find(ahead, key, &RoundCorners::Of);
					round = made != ahead.end() ? &*made : &own.emplace(field, edit, key, false);
				}
				const TerrainBrick *const old = field.Volume != nullptr ? field.Volume->Find(key) : nullptr;
				// Added ground is the edit's own material except where the ground as it grew is
				// deeper than the shape, and removed ground keeps what was built there.
				bool alike = fills && most <= voxel * -4.0f;
				// No corner of the ground as it grew is further in than the one, nor further out
				// than the other.
				const float deepest = ups.front() - highest, clearest = ups.back() - lowest;
				if (alike && !adds) alike = old == nullptr;
				if (alike && adds && old == nullptr && edit.Material != TERRAIN_NATURAL)
					alike = most < (round != nullptr ? std::ranges::min(round->All()) : deepest) + voxel;
				if (alike) {
					if (old != nullptr && *old == *within.Brick) continue;
					// Whether the ground grew just as solid, or as open, over all of the brick.
					const auto grown = [&] {
						if (round != nullptr) return GrewAlike(*round, upward, voxel, adds);
						return adds ? Quantise(clearest, voxel) == -127 : Quantise(deepest, voxel) == 127;
					};
					const bool natural = within.Brick->Material.front() == TERRAIN_NATURAL && grown();
					if (!natural)
						out.push_back({key, within.Brick, within.Signature});
					else if (old != nullptr)
						out.push_back({key, nullptr, 0});
					continue;
				}

				size_t corner = 0;
				const auto grew = [&](int32_t x, int32_t y, int32_t z) {
					return ups[size_t(y)] - height(x, z);
				};
				if (old == nullptr && round != nullptr) {
					// Deep in the shape it makes no difference what stands there.
					const uint64_t reads = BlocksOnGround(edit, voxel, at);
					round->Need(reads);
					for (size_t block = 0; block < RoundCorners::BLOCKS; ++block)
						RoundCorners::Each(block, [&](int32_t x, int32_t y, int32_t z) {
							stands[TerrainCornerOf(x, y, z)] =
								(reads >> block & 1) != 0 ? round->Get(x, y, z) : 0.0f;
						});
				} else
					for (int32_t z = 0; z < TERRAIN_BRICK; ++z)
						for (int32_t y = 0; y < TERRAIN_BRICK; ++y)
							for (int32_t x = 0; x < TERRAIN_BRICK; ++x, ++corner)
								stands[corner] = old != nullptr ? float(old->Distance[corner]) * voxel /
																	  TERRAIN_DISTANCE_STEPS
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
									  (round != nullptr || stored == Quantise(grew(x, y, z), voxel));
						}
					}
				}
				if (old != nullptr && brick == *old) continue;
				if (natural && round != nullptr) natural = IsAsGrown(brick, *round, upward, voxel, adds);
				if (!natural)
					out.push_back(
						{key, std::make_shared<const TerrainBrick>(brick), TerrainBrickSignature(brick)}
					);
				else if (old != nullptr)
					out.push_back({key, nullptr, 0});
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
