#include "GroundBounds.hpp"
#include "GrownCorners.hpp"
#include "LargeEdit.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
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

		// A brick with every corner alike, placed nowhere.
		TerrainPlacedBrick AlikeBrick(int8_t distance, uint8_t material) {
			auto brick = std::make_shared<TerrainBrick>();
			brick->Distance.fill(distance);
			brick->Material.fill(material);
			const uint64_t signature = TerrainBrickSignature(*brick);
			return {{}, std::move(brick), signature};
		}

		// What a corner stores.
		struct Stored {
			int8_t Distance = 0;
			uint8_t Material = TERRAIN_NATURAL;
			bool operator==(const Stored &) const = default;
		};
		// What an edit makes of a corner. With more ground there is never less after it: whoever
		// knows what `before` and `around()` lie between knows what comes out when both ends give
		// the same.
		//
		// @param end    Which end of what `before` lies between it is: -1, 1, or 0 for `before`
		//               itself. Sums are rounded, so an end is moved out by more than that.
		// @param level  Metres over the middle of the edit.
		// @param around The mean of the six corners beside it. Asked for only where it counts.
		template <class Around>
		Stored EditCorner(
			int end,
			const TerrainEdit &edit,
			float voxel,
			float strength,
			float level,
			float brush,
			float before,
			uint8_t material,
			Around &&around
		) {
			// One inside the brush and falling to nothing at its edge.
			const auto inside = [&] {
				return std::clamp(-brush / std::max(edit.Extent.X * 0.5f, voxel), 0.0f, 1.0f);
			};
			// What the sum was made of, in all.
			float summed = edit.Blend > 0.0f ? std::abs(brush) + edit.Blend * 2.0f : 0.0f;
			float after = before;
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
				const float mean = around();
				after = before + (mean - before) * strength * share;
				summed = std::abs(before) + std::abs(mean);
				break;
			}
			case TerrainEditKind::Flatten:
				after = before + (level - before) * strength * inside();
				summed = std::abs(before) + std::abs(level);
				break;
			case TerrainEditKind::Paint:
				if (brush <= 0.0f) material = edit.Material;
				break;
			}
			if (end != 0) after += float(end) * summed * std::numeric_limits<float>::epsilon() * 8.0f;
			return {Quantise(after, voxel), material};
		}

		// What an edit does to all bricks alike.
		struct EditNumbers {
			const TerrainField &Field;
			const TerrainEdit &Edit;
			float Voxel, Strength;
			// Out of the ground. Level ground lies across it.
			std::array<float, 3> Up;
			// The inside of an added or removed shape, far from its side. Most of a large edit is
			// that, so it is one brick for all of them, signed once.
			TerrainPlacedBrick Within;
		};

		// One brick of round ground under an edit. There every corner costs a height of its own, so
		// one is read only where what is stored hangs on it.
		class RoundEdit {
		  public:
			static constexpr int32_t BLOCK = 4, ACROSS = TERRAIN_BRICK / BLOCK;
			static constexpr size_t BLOCKS = size_t(ACROSS) * ACROSS * ACROSS;

			// @param at    The corners of its column. Its own height is set here.
			// @param keeps Whether what is read is kept for whoever digs here next.
			RoundEdit(
				const EditNumbers &numbers, const TerrainBrickKey &key, const EditCorners &at, bool keeps
			)
				: Of(numbers), Ground(*numbers.Field.Round), Key(key), At(at),
				  Old(numbers.Field.Volume != nullptr ? numbers.Field.Volume->Find(key) : nullptr),
				  Bounds(Ground, numbers.Voxel, key, numbers.Edit.Kind == TerrainEditKind::Smooth ? 1 : 0),
				  Kept(detail::GrownBrickOf(Ground.Signature(), numbers.Voxel, key, keeps)) {
				if (Kept == nullptr) Kept = std::make_shared<detail::GrownBrick>();
			}

			detail::GroundBounds &Lattice() {
				return Bounds;
			}

			// Whether the shape holds all of the brick, so that `Cut` has nothing to do.
			//
			// @param most Metres from the edge of the shape of the corner furthest out.
			bool IsWithin(float most) const {
				const TerrainEdit &edit = Of.Edit;
				const bool adds = edit.Kind == TerrainEditKind::Add;
				if ((!adds && edit.Kind != TerrainEditKind::Subtract) || most > Of.Voxel * -4.0f)
					return false;
				// What was built there stays its own material when it is taken away.
				if (!adds) return Old == nullptr;
				if (Old != nullptr || edit.Material == TERRAIN_NATURAL) return true;
				// Added ground is the edit's own material but where the ground as it grew is deeper
				// than the shape.
				bool all = true;
				for (size_t block = 0; block < BLOCKS && all; ++block)
					Each(
						block,
						[&](const detail::GroundBounds::Block &ground, int32_t x, int32_t y, int32_t z) {
							all = all && most < Bounds.At(ground, x, y, z).Least + Of.Voxel;
						}
					);
				return all;
			}

			// Works out the corners of a block. Several threads may as long as each has blocks of
			// its own.
			void Cut(size_t block) {
				const TerrainEdit &edit = Of.Edit;
				if (CutWhole(block)) return;
				bool isGrown = true, isApart = false;
				Each(block, [&](const detail::GroundBounds::Block &ground, int32_t x, int32_t y, int32_t z) {
					const size_t corner = TerrainCornerOf(x, y, z);
					const float px = At.X[size_t(x)], py = At.Y[size_t(y)], pz = At.Z[size_t(z)];
					const float brush =
						BrushDistance(edit, px, py, pz, At.Tops[size_t(z) * TERRAIN_BRICK + size_t(x)]);
					const float level = px * Of.Up[0] + py * Of.Up[1] + pz * Of.Up[2];
					const uint8_t material = Old != nullptr ? Old->Material[corner] : TERRAIN_NATURAL;
					// @param from Gives the distance at a corner, or one end of what it lies between.
					const auto make = [&](int end, const auto &from) {
						return EditCorner(
							end, edit, Of.Voxel, Of.Strength, level, brush, from(x, y, z), material, [&] {
								return (from(x - 1, y, z) + from(x + 1, y, z) + from(x, y - 1, z) +
										from(x, y + 1, z) + from(x, y, z - 1) + from(x, y, z + 1)) /
									   6.0f;
							}
						);
					};
					const auto least = [&](int32_t cx, int32_t cy, int32_t cz) {
						return Between(ground, cx, cy, cz).Least;
					};
					const auto most = [&](int32_t cx, int32_t cy, int32_t cz) {
						return Between(ground, cx, cy, cz).Most;
					};
					// Far from the shape a corner stays as it is.
					const bool isLeft = Old == nullptr && LeavesAlone(edit, Of.Voxel, brush);
					const auto keep = [&](int end, const auto &from) {
						return isLeft ? Stored{Quantise(from(x, y, z), Of.Voxel), material} : make(end, from);
					};
					Stored stored = keep(-1, least);
					bool isSure = stored == keep(1, most);
					if (!isSure && Old == nullptr && edit.Kind != TerrainEditKind::Smooth) {
						const detail::GroundBounds::Range close = Bounds.Close(x, y, z);
						stored = keep(-1, [&](int32_t, int32_t, int32_t) { return close.Least; });
						isSure = stored == keep(1, [&](int32_t, int32_t, int32_t) { return close.Most; });
					}
					if (!isSure)
						stored =
							keep(0, [&](int32_t cx, int32_t cy, int32_t cz) { return Stands(cx, cy, cz); });
					Made.Distance[corner] = stored.Distance;
					Made.Material[corner] = stored.Material;
					if (Old != nullptr)
						isApart = isApart || IsApart(ground, x, y, z, stored);
					else
						isGrown = isGrown && (isLeft || IsGrown(ground, x, y, z, stored));
				});
				if (Old != nullptr)
					Grew[block] = isApart ? Growth::Apart : Growth::Unknown;
				else
					Grew[block] = isGrown ? Growth::Same : Growth::Apart;
			}

			// Reads every height that hangs on whether an edit reaches this brick, for those to come.
			void ReadAhead() {
				Bounds.Lay();
				for (size_t block = 0; block < BLOCKS; ++block)
					Each(
						block,
						[&](const detail::GroundBounds::Block &ground, int32_t x, int32_t y, int32_t z) {
							const auto [least, most] = StoredGrown(ground, x, y, z);
							if (least != most) (void)Grown(x, y, z);
						}
					);
			}

			// Whether one height already shows that a brick the shape holds all of is not as it grew,
			// which for most of a large hole it does.
			//
			// @param most As for `IsWithin`.
			static bool IsPlainlyWithin(const EditNumbers &of, const TerrainBrickKey &key, float most) {
				const bool adds = of.Edit.Kind == TerrainEditKind::Add;
				if ((adds ? of.Edit.Material != TERRAIN_NATURAL
						  : of.Edit.Kind != TerrainEditKind::Subtract) ||
					most > of.Voxel * -4.0f ||
					(of.Field.Volume != nullptr && of.Field.Volume->Find(key) != nullptr))
					return false;
				// The corner furthest down for a hole, and furthest up for a heap.
				const std::array<int32_t, 3> brick{key.X, key.Y, key.Z};
				PlanetPlace corner{};
				for (size_t axis = 0; axis < 3; ++axis) {
					const bool isHigh = (of.Up[axis] > 0.0f) == adds;
					corner[axis] =
						(double(brick[axis]) * TERRAIN_BRICK + (isHigh ? TERRAIN_BRICK - 1 : 0)) * of.Voxel;
				}
				return Quantise(float(of.Field.Round->DistanceAt(corner)), of.Voxel) !=
					   of.Within.Brick->Distance.front();
			}
			static TerrainPlacedBrick WithinAt(const EditNumbers &of, const TerrainBrickKey &key) {
				return {key, of.Within.Brick, of.Within.Signature};
			}

			// What came of it, or nothing if that is what was there.
			std::optional<TerrainPlacedBrick> Finish(bool isWithin) {
				const TerrainBrick &made = isWithin ? *Of.Within.Brick : Made;
				if (Old != nullptr && made == *Old) return std::nullopt;
				// Whoever cut it has mostly seen a corner that is not.
				const auto has = [&](Growth growth) { return std::ranges::find(Grew, growth) != Grew.end(); };
				const bool isGrown = isWithin
										 ? IsAsGrown(made)
										 : !has(Growth::Apart) && (!has(Growth::Unknown) || IsAsGrown(made));
				if (isGrown)
					return Old != nullptr ? std::optional(TerrainPlacedBrick{Key, nullptr, 0}) : std::nullopt;
				if (isWithin) return WithinAt(Of, Key);
				return TerrainPlacedBrick{
					Key, std::make_shared<const TerrainBrick>(Made), TerrainBrickSignature(Made)
				};
			}

		  private:
			// Works out a block whose corners all come to the same, which most of a large edit are.
			//
			// @return False where they may not, and then nothing is done.
			bool CutWhole(size_t block) {
				const TerrainEdit &edit = Of.Edit;
				if (edit.Shape == TerrainBrushShape::Heights) return false;
				const std::array<int32_t, 3> low = LowOf(block);
				constexpr double HALF = (BLOCK - 1) * 0.5;
				// No corner is further from the middle, and no distance changes by more than the way.
				const float around = Of.Voxel * float(HALF * 1.7320509 + 0.01);
				const auto middle = [&](const std::array<float, TERRAIN_BRICK> &along, size_t axis) {
					return (along[size_t(low[axis])] + along[size_t(low[axis] + BLOCK - 1)]) * 0.5f;
				};
				const float brush =
					BrushDistance(edit, middle(At.X, 0), middle(At.Y, 1), middle(At.Z, 2), 0.0f);
				const bool isLeft = LeavesAlone(edit, Of.Voxel, brush - around);
				if (!isLeft &&
					(edit.Kind == TerrainEditKind::Smooth || edit.Kind == TerrainEditKind::Flatten))
					return false;
				if (Old != nullptr) {
					if (!isLeft) return false;
					EachRow(low, [&](size_t corner) {
						for (size_t at = corner; at < corner + BLOCK; ++at)
							Made.Distance[at] = std::max(Old->Distance[at], int8_t(-127)),
							Made.Material[at] = Old->Material[at];
					});
					Grew[block] = Growth::Unknown;
					return true;
				}
				const detail::GroundBounds::Range grown =
					Bounds.At(Bounds.Of(low, BLOCK), low[0] + HALF, low[1] + HALF, low[2] + HALF);
				const float least = grown.Least - around, most = grown.Most + around;
				// With more of the brush there is never less, or never more, so the four ends will do.
				const auto make = [&](float before, float from) {
					return EditCorner(
						0, edit, Of.Voxel, Of.Strength, 0.0f, from, before, TERRAIN_NATURAL, [&] {
							return before;
						}
					);
				};
				const Stored stored = make(least, brush - around);
				if (stored != make(least, brush + around) || stored != make(most, brush - around) ||
					stored != make(most, brush + around))
					return false;
				const int8_t from = Quantise(least, Of.Voxel), to = Quantise(most, Of.Voxel);
				const bool isApart =
					stored.Material != TERRAIN_NATURAL || stored.Distance < from || stored.Distance > to;
				if (!isApart && from != to) return false;
				Grew[block] = isApart ? Growth::Apart : Growth::Same;
				EachRow(low, [&](size_t corner) {
					std::fill_n(Made.Distance.data() + corner, BLOCK, stored.Distance);
					std::fill_n(Made.Material.data() + corner, BLOCK, stored.Material);
				});
				return true;
			}
			// Runs `with(corner)` for the first of each row of a block.
			template <class With> static void EachRow(const std::array<int32_t, 3> &low, With &&with) {
				for (int32_t z = low[2]; z < low[2] + BLOCK; ++z)
					for (int32_t y = low[1]; y < low[1] + BLOCK; ++y)
						with(TerrainCornerOf(low[0], y, z));
			}
			// The low corner of a block.
			static std::array<int32_t, 3> LowOf(size_t block) {
				const auto at = int32_t(block);
				return {at % ACROSS * BLOCK, at / ACROSS % ACROSS * BLOCK, at / ACROSS / ACROSS * BLOCK};
			}
			// Runs `with(ground, x, y, z)` for the corners of a block.
			template <class With> void Each(size_t block, With &&with) const {
				const std::array<int32_t, 3> low = LowOf(block);
				const detail::GroundBounds::Block ground = Bounds.Of(low, BLOCK);
				for (int32_t z = low[2]; z < low[2] + BLOCK; ++z)
					for (int32_t y = low[1]; y < low[1] + BLOCK; ++y)
						for (int32_t x = low[0]; x < low[0] + BLOCK; ++x)
							with(ground, x, y, z);
			}
			static bool IsHere(int32_t x, int32_t y, int32_t z) {
				return ((x | y | z) & ~(TERRAIN_BRICK - 1)) == 0;
			}
			static float StoredAt(const TerrainBrick &brick, size_t corner, float voxel) {
				return float(brick.Distance[corner]) * voxel / TERRAIN_DISTANCE_STEPS;
			}
			// What the distance that stands at a corner lies between, for what costs no height. The
			// corner may be one past the brick.
			detail::GroundBounds::Range
			Between(const detail::GroundBounds::Block &ground, int32_t x, int32_t y, int32_t z) const {
				if (IsHere(x, y, z)) {
					const size_t corner = TerrainCornerOf(x, y, z);
					const float known = Old != nullptr ? StoredAt(*Old, corner, Of.Voxel) : Kept->At(corner);
					if (!std::isnan(known)) return {known, known};
				} else if (Of.Field.Volume != nullptr &&
						   Of.Field.Volume->Find(TerrainBrickOf(
							   Key.X * TERRAIN_BRICK + x, Key.Y * TERRAIN_BRICK + y, Key.Z * TERRAIN_BRICK + z
						   )) != nullptr) {
					const float known = Stands(x, y, z);
					return {known, known};
				}
				return Bounds.At(ground, x, y, z);
			}
			// The distance that stands at a corner.
			float Stands(int32_t x, int32_t y, int32_t z) const {
				if (!IsHere(x, y, z))
					return Of.Field.DistanceAt(
						Key.X * TERRAIN_BRICK + x, Key.Y * TERRAIN_BRICK + y, Key.Z * TERRAIN_BRICK + z, 0.0f
					);
				if (Old != nullptr) return StoredAt(*Old, TerrainCornerOf(x, y, z), Of.Voxel);
				return Grown(x, y, z);
			}
			// The distance as it grew, worked out once. Those beside it come with it: where one is asked
			// for they mostly are as well, and eight cost what three do.
			float Grown(int32_t x, int32_t y, int32_t z) const {
				const size_t corner = TerrainCornerOf(x, y, z);
				if (const float held = Kept->At(corner); !std::isnan(held)) return held;
				std::array<size_t, 8> corners;
				std::array<PlanetPlace, 8> places;
				std::array<double, 8> distances;
				size_t count = 0;
				for (int32_t beside = 0; beside < 8; ++beside) {
					const int32_t atX = (x & ~1) + (beside & 1), atY = (y & ~1) + (beside >> 1 & 1),
								  atZ = (z & ~1) + (beside >> 2);
					corners[count] = TerrainCornerOf(atX, atY, atZ);
					if (!std::isnan(Kept->At(corners[count]))) continue;
					places[count++] = {
						(double(Key.X) * TERRAIN_BRICK + atX) * Of.Voxel,
						(double(Key.Y) * TERRAIN_BRICK + atY) * Of.Voxel,
						(double(Key.Z) * TERRAIN_BRICK + atZ) * Of.Voxel,
					};
				}
				Ground.DistancesAt(std::span(places).first(count), std::span(distances).first(count));
				for (size_t at = 0; at < count; ++at)
					Kept->Set(corners[at], float(distances[at]));
				return Kept->At(corner);
			}

			// Between which stored distances what grew at a corner is, for what costs no height.
			std::pair<int8_t, int8_t>
			StoredGrown(const detail::GroundBounds::Block &ground, int32_t x, int32_t y, int32_t z) const {
				const float known = Kept->At(TerrainCornerOf(x, y, z));
				const detail::GroundBounds::Range grown = std::isnan(known)
															  ? Bounds.At(ground, x, y, z)
															  : detail::GroundBounds::Range{known, known};
				return {Quantise(grown.Least, Of.Voxel), Quantise(grown.Most, Of.Voxel)};
			}
			// Whether what a corner stores is surely not what grew there.
			bool IsApart(
				const detail::GroundBounds::Block &ground,
				int32_t x,
				int32_t y,
				int32_t z,
				const Stored &stored
			) const {
				if (stored.Material != TERRAIN_NATURAL) return true;
				const auto [least, most] = StoredGrown(ground, x, y, z);
				return stored.Distance < least || stored.Distance > most;
			}
			// Whether it is just that. Mostly this shows without a height.
			bool IsGrown(
				const detail::GroundBounds::Block &ground,
				int32_t x,
				int32_t y,
				int32_t z,
				const Stored &stored
			) const {
				if (stored.Material != TERRAIN_NATURAL) return false;
				const auto [least, most] = StoredGrown(ground, x, y, z);
				if (stored.Distance < least || stored.Distance > most) return false;
				return least == most || stored.Distance == Quantise(Grown(x, y, z), Of.Voxel);
			}
			// Whether all of the brick is so far from the ground that it stores one distance.
			bool IsAllAsGrown(int8_t distance) const {
				constexpr double HALF = (TERRAIN_BRICK - 1) * 0.5;
				const float around = Of.Voxel * float(HALF * 1.7320509 + 0.01);
				const detail::GroundBounds::Range grown =
					Bounds.At(Bounds.Of({0, 0, 0}, TERRAIN_BRICK), HALF, HALF, HALF);
				return Quantise(grown.Least - around, Of.Voxel) == distance &&
					   Quantise(grown.Most + around, Of.Voxel) == distance;
			}
			bool IsAsGrown(const TerrainBrick &brick) const {
				if (&brick == Of.Within.Brick.get() && brick.Material.front() == TERRAIN_NATURAL &&
					IsAllAsGrown(brick.Distance.front()))
					return true;
				bool all = true;
				for (size_t block = 0; block < BLOCKS && all; ++block)
					Each(
						block,
						[&](const detail::GroundBounds::Block &ground, int32_t x, int32_t y, int32_t z) {
							const size_t corner = TerrainCornerOf(x, y, z);
							all = all &&
								  IsGrown(ground, x, y, z, {brick.Distance[corner], brick.Material[corner]});
						}
					);
				return all;
			}

			const EditNumbers &Of;
			const RoundGround &Ground;
			TerrainBrickKey Key;
			EditCorners At;
			const TerrainBrick *Old;
			detail::GroundBounds Bounds;
			std::shared_ptr<detail::GrownBrick> Kept;
			TerrainBrick Made;
			// Whether a block that was cut is as it grew.
			enum class Growth : uint8_t { Same, Apart, Unknown };
			std::array<Growth, BLOCKS> Grew;
		};
		static_assert(RoundEdit::BLOCKS == 64);

		// A brick an edit may change.
		struct Reached {
			TerrainBrickKey Key;
			// Metres from the edge of the shape of the corner furthest out.
			float Most = 0.0f;
		};
		// Adds those of one column of bricks, lowest first.
		void AddReached(
			const EditNumbers &numbers,
			int32_t bx,
			int32_t bz,
			int32_t firstY,
			int32_t lastY,
			std::vector<Reached> &out
		) {
			EditCorners at;
			SetAcross(numbers.Edit, numbers.Voxel, bx, bz, at);
			for (int32_t by = firstY; by <= lastY; ++by) {
				SetUp(numbers.Edit, numbers.Voxel, by, at);
				const auto [least, most] = BrushRange(numbers.Edit, at);
				if (!LeavesAlone(numbers.Edit, numbers.Voxel, least)) out.push_back({{bx, by, bz}, most});
			}
		}
		std::unique_ptr<RoundEdit> BeginRound(const EditNumbers &numbers, const Reached &one, bool keeps) {
			EditCorners at;
			SetAcross(numbers.Edit, numbers.Voxel, one.Key.X, one.Key.Z, at);
			SetUp(numbers.Edit, numbers.Voxel, one.Key.Y, at);
			return std::make_unique<RoundEdit>(numbers, one.Key, at, keeps);
		}
		// One brick of many, on the calling thread alone.
		std::optional<TerrainPlacedBrick>
		CutRound(const EditNumbers &numbers, const Reached &one, bool keeps) {
			if (RoundEdit::IsPlainlyWithin(numbers, one.Key, one.Most))
				return RoundEdit::WithinAt(numbers, one.Key);
			const std::unique_ptr<RoundEdit> brick = BeginRound(numbers, one, keeps);
			brick->Lattice().Lay();
			const bool isWithin = brick->IsWithin(one.Most);
			for (size_t block = 0; block < RoundEdit::BLOCKS && !isWithin; ++block)
				brick->Cut(block);
			return brick->Finish(isWithin);
		}
		// What is dug by hand is dug again beside it. A large hole would only push that out.
		constexpr size_t KEPT_BRICKS = 128;

		// `WorkOutTerrainEdit` for round ground, from the first brick in reach to the last.
		void WorkOutRoundEdit(
			const EditNumbers &numbers,
			const TerrainBrickKey &first,
			const TerrainBrickKey &last,
			std::vector<TerrainPlacedBrick> &made
		) {
			// Runs `with(index)` for each of so many, on every thread where it is worth waking them.
			const auto share = [](size_t count, size_t few, const auto &with) {
				parallel::Jobs::For(
					count,
					1,
					[&](size_t from, size_t to) {
						for (size_t index = from; index < to; ++index)
							with(index);
					},
					few
				);
			};

			// A column after the other.
			const auto across = size_t(last.X - first.X + 1), columns = across * size_t(last.Z - first.Z + 1);
			std::vector<std::vector<Reached>> found(columns);
			share(columns, 65, [&](size_t index) {
				const int32_t bx = first.X + int32_t(index % across), bz = first.Z + int32_t(index / across);
				AddReached(numbers, bx, bz, first.Y, last.Y, found[index]);
			});
			std::vector<Reached> reached;
			for (const std::vector<Reached> &column : found)
				reached.insert(reached.end(), column.begin(), column.end());
			std::vector<std::optional<TerrainPlacedBrick>> done(reached.size());

			constexpr size_t FEW = 24;
			if (reached.size() > FEW) {
				share(reached.size(), 2, [&](size_t index) {
					done[index] = CutRound(numbers, reached[index], reached.size() <= KEPT_BRICKS);
				});
			} else {
				// So few that a thread for each would wait for the slowest. They share the parts: first
				// what heights lie round the bricks, and then the corners.
				std::vector<std::unique_ptr<RoundEdit>> bricks;
				std::vector<detail::GrownHeights *> lattice;
				for (const Reached &one : reached) {
					bricks.push_back(BeginRound(numbers, one, true));
					for (const std::shared_ptr<detail::GrownHeights> &part : bricks.back()->Lattice().Wants())
						if (!part->Has()) lattice.push_back(part.get());
				}
				std::ranges::sort(lattice);
				lattice.erase(std::ranges::unique(lattice).begin(), lattice.end());
				share(lattice.size(), 4, [&](size_t index) { (void)lattice[index]->All(); });
				std::vector<uint8_t> isWithin(bricks.size());
				std::vector<uint32_t> cuts;
				for (size_t index = 0; index < bricks.size(); ++index) {
					bricks[index]->Lattice().Lay();
					isWithin[index] = bricks[index]->IsWithin(reached[index].Most) ? 1 : 0;
					if (isWithin[index] == 0) cuts.push_back(uint32_t(index));
				}
				parallel::Jobs::For(
					cuts.size() * RoundEdit::BLOCKS,
					4,
					[&](size_t from, size_t to) {
						for (size_t index = from; index < to; ++index)
							bricks[cuts[index / RoundEdit::BLOCKS]]->Cut(index % RoundEdit::BLOCKS);
					},
					2
				);
				for (size_t index = 0; index < bricks.size(); ++index)
					done[index] = bricks[index]->Finish(isWithin[index] != 0);
			}
			for (std::optional<TerrainPlacedBrick> &brick : done)
				if (brick) made.push_back(std::move(*brick));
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

	namespace {
		EditNumbers NumbersOf(const TerrainField &field, const TerrainEdit &edit) {
			const bool adds = edit.Kind == TerrainEditKind::Add;
			const bool fills = adds || edit.Kind == TerrainEditKind::Subtract;
			const PlanetPlace up =
				field.Round != nullptr ? field.Round->UpAt(edit.Centre) : PlanetPlace{0.0, 1.0, 0.0};
			return {
				field,
				edit,
				field.VoxelSize,
				std::clamp(edit.Strength, 0.0f, 1.0f),
				{float(up[0]), float(up[1]), float(up[2])},
				fills ? AlikeBrick(adds ? int8_t(-127) : int8_t(127), adds ? edit.Material : TERRAIN_NATURAL)
					  : TerrainPlacedBrick{},
			};
		}
		// The first and the last brick of the box round an edit, or false where it reaches too far.
		bool BoxOf(const TerrainEdit &edit, float voxel, TerrainBrickKey &first, TerrainBrickKey &last) {
			std::array<int32_t, 3> low{}, high{};
			if (!TerrainEditReach(edit, voxel, low, high)) return false;
			first = TerrainBrickOf(low[0], low[1], low[2]);
			last = TerrainBrickOf(high[0], high[1], high[2]);
			return true;
		}
	}

	struct detail::LargeEdit::Parts {
		Parts(TerrainSnapshot ground, const TerrainEdit &edit)
			: Ground(std::move(ground)), Field(Ground.Field()), Edit(edit), Numbers(NumbersOf(Field, Edit)) {}

		TerrainSnapshot Ground;
		TerrainField Field;
		TerrainEdit Edit;
		// Reads the two above.
		EditNumbers Numbers;
		std::once_flag Found;
		std::vector<Reached> Bricks;
		std::vector<std::optional<TerrainPlacedBrick>> Done;
		std::atomic<size_t> Next = 0, Finished = 0;
	};

	detail::LargeEdit::LargeEdit(TerrainSnapshot ground, const TerrainEdit &edit)
		: Held(std::make_unique<Parts>(std::move(ground), edit)) {}
	detail::LargeEdit::~LargeEdit() = default;

	size_t detail::LargeEdit::BricksOf(const TerrainEdit &edit, float voxelSize) {
		TerrainBrickKey first, last;
		if (!BoxOf(edit, voxelSize, first, last)) return 0;
		return size_t(last.X - first.X + 1) * size_t(last.Y - first.Y + 1) * size_t(last.Z - first.Z + 1);
	}

	const TerrainSnapshot &detail::LargeEdit::Ground() const {
		return Held->Ground;
	}

	void detail::LargeEdit::Help() {
		Parts &parts = *Held;
		std::call_once(parts.Found, [&] {
			TerrainBrickKey first, last;
			if (!BoxOf(parts.Edit, parts.Field.VoxelSize, first, last)) return;
			for (int32_t z = first.Z; z <= last.Z; ++z)
				for (int32_t x = first.X; x <= last.X; ++x)
					AddReached(parts.Numbers, x, z, first.Y, last.Y, parts.Bricks);
			parts.Done.resize(parts.Bricks.size());
		});
		const size_t count = parts.Bricks.size();
		for (size_t index; (index = parts.Next.fetch_add(1, std::memory_order_relaxed)) < count;) {
			parts.Done[index] = CutRound(parts.Numbers, parts.Bricks[index], count <= KEPT_BRICKS);
			if (parts.Finished.fetch_add(1, std::memory_order_acq_rel) + 1 == count)
				parts.Finished.notify_all();
		}
	}

	std::vector<TerrainPlacedBrick> detail::LargeEdit::Take() {
		Help();
		Parts &parts = *Held;
		for (size_t done; (done = parts.Finished.load(std::memory_order_acquire)) < parts.Bricks.size();)
			parts.Finished.wait(done, std::memory_order_acquire);
		std::vector<TerrainPlacedBrick> made;
		for (std::optional<TerrainPlacedBrick> &brick : parts.Done)
			if (brick) made.push_back(std::move(*brick));
		return made;
	}

	bool detail::IsDugByHand(const TerrainEdit &edit, float voxelSize) {
		// Two bricks along a side, or three where it lies across one.
		return edit.Shape != TerrainBrushShape::Heights && LargeEdit::BricksOf(edit, voxelSize) <= 27;
	}

	void detail::GrowBeside(const TerrainSnapshot &ground, const TerrainEdit &edit) {
		const TerrainField field = ground.Field();
		TerrainBrickKey first, last;
		if (field.Round == nullptr || !BoxOf(edit, field.VoxelSize, first, last)) return;
		// An edit that changes nothing reads every height its bricks would store.
		TerrainEdit none = edit;
		none.Kind = TerrainEditKind::Paint;
		none.Extent = {};
		const EditNumbers numbers = NumbersOf(field, none);
		const auto isWithin = [](int32_t at, int32_t low, int32_t high) { return at >= low && at <= high; };
		for (int32_t z = first.Z - 1; z <= last.Z + 1; ++z)
			for (int32_t y = first.Y - 1; y <= last.Y + 1; ++y)
				for (int32_t x = first.X - 1; x <= last.X + 1; ++x) {
					if (isWithin(x, first.X, last.X) && isWithin(y, first.Y, last.Y) &&
						isWithin(z, first.Z, last.Z))
						continue;
					BeginRound(numbers, {{x, y, z}}, true)->ReadAhead();
				}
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
		const TerrainBrickKey first = TerrainBrickOf(low[0], low[1], low[2]);
		const TerrainBrickKey last = TerrainBrickOf(high[0], high[1], high[2]);

		const EditNumbers numbers = NumbersOf(field, edit);
		if (field.Round != nullptr) {
			WorkOutRoundEdit(numbers, first, last, made);
			return true;
		}
		const float voxel = numbers.Voxel, strength = numbers.Strength;
		const TerrainPlacedBrick &within = numbers.Within;
		const bool adds = edit.Kind == TerrainEditKind::Add;

		// The bricks above and below each other share their heights, which are most of
		// the cost, and each such column is worked out by itself.
		const int32_t across = last.X - first.X + 1, columns = across * (last.Z - first.Z + 1);
		std::vector<std::vector<TerrainPlacedBrick>> found{size_t(columns)};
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
				if (std::exchange(sampled, true)) return;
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
			for (int32_t by = first.Y; by <= last.Y; ++by) {
				const TerrainBrickKey key{bx, by, bz};
				std::array<float, TERRAIN_BRICK> ups;
				for (int32_t y = 0; y < TERRAIN_BRICK; ++y)
					ups[size_t(y)] = float(double(by * TERRAIN_BRICK + y) * voxel);
				SetUp(edit, voxel, by, at);
				const auto [least, most] = BrushRange(edit, at);
				if (LeavesAlone(edit, voxel, least)) continue;
				sample();
				const TerrainBrick *const old = field.Volume != nullptr ? field.Volume->Find(key) : nullptr;
				// Added ground is the edit's own material except where the ground as it grew is
				// deeper than the shape, and removed ground keeps what was built there.
				bool alike = within.Brick != nullptr && most <= voxel * -4.0f;
				// No corner of the ground as it grew is further in than the one, nor further out
				// than the other.
				const float deepest = ups.front() - highest, clearest = ups.back() - lowest;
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
					return ups[size_t(y)] - height(x, z);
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
						bx * TERRAIN_BRICK + x, by * TERRAIN_BRICK + y, bz * TERRAIN_BRICK + z, height(x, z)
					);
				};
				bool natural = true;
				corner = 0;
				for (int32_t z = 0; z < TERRAIN_BRICK; ++z) {
					for (int32_t y = 0; y < TERRAIN_BRICK; ++y) {
						for (int32_t x = 0; x < TERRAIN_BRICK; ++x, ++corner) {
							const float brush = BrushDistance(
								edit,
								at.X[size_t(x)],
								at.Y[size_t(y)],
								at.Z[size_t(z)],
								at.Tops[size_t(z) * TERRAIN_BRICK + size_t(x)]
							);
							const Stored stored = EditCorner(
								0,
								edit,
								voxel,
								strength,
								at.Y[size_t(y)],
								brush,
								stands[corner],
								old != nullptr ? old->Material[corner] : TERRAIN_NATURAL,
								[&] {
									return (beside(x - 1, y, z) + beside(x + 1, y, z) + beside(x, y - 1, z) +
											beside(x, y + 1, z) + beside(x, y, z - 1) + beside(x, y, z + 1)) /
										   6.0f;
								}
							);
							brick.Distance[corner] = stored.Distance;
							brick.Material[corner] = stored.Material;
							natural = natural && stored == Stored{Quantise(grew(x, y, z), voxel)};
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
