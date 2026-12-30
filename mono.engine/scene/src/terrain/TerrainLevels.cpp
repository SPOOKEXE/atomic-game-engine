#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/TerrainLevels.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

namespace engine::scene {
	namespace {
		struct LevelWalk {
			const std::array<double, 3> &Eye;
			const TerrainReach &Reach;
			std::vector<TerrainChunkKey> &Out;

			void Visit(const TerrainChunkKey &key) const {
				const double side = double(TERRAIN_CHUNK_CELLS) * TerrainCellSize(Reach.VoxelSize, key.Level);
				const std::array<double, 3> low{key.X * side, key.Y * side, key.Z * side};
				// A cell of slack, because a chunk makes the edges on its border.
				const double slack = side / TERRAIN_CHUNK_CELLS;
				if (low[1] > Reach.Highest + slack || low[1] + side < Reach.Lowest - slack) return;
				double away = 0.0, across = 0.0;
				for (size_t axis = 0; axis < 3; ++axis) {
					const double off = std::max({low[axis] - Eye[axis], Eye[axis] - (low[axis] + side), 0.0});
					away = std::max(away, off);
					if (axis != 1) across = std::max(across, off);
				}
				if (across > Reach.Distance) return;
				if (key.Level <= Reach.Finest || away >= double(std::max(Reach.Detail, 1.0f)) * side) {
					Out.push_back(key);
					return;
				}
				for (int32_t part = 0; part < 8; ++part)
					Visit(
						{key.X * 2 + (part & 1),
						 key.Y * 2 + ((part >> 1) & 1),
						 key.Z * 2 + ((part >> 2) & 1),
						 uint8_t(key.Level - 1)}
					);
			}
		};

		// A body is nowhere cut coarser than into this many cells from its middle out, so a moon
		// is round however far it is. Under a pixel it is left out.
		//@{
		constexpr double LEAST_CELLS = 40.0;
		constexpr double LEAST_SEEN = 1.0 / 8192.0;
		//@}
		// How many of its widths a chunk's middle has to be off the ground for the chunk to be left
		// out. Its corner is 0.87 of one away, so that is no chunk but one beside a wall that
		// stands higher than two of them.
		constexpr double CLEAR = 2.5;
		// Metres an eye may at least rise before it sees past what was chosen for it.
		constexpr double RISE = 500.0;
		// Smaller ones are kept whole, as somebody may dig a tunnel through and see the far side.
		constexpr double TUNNELLED = 4096.0;
		// The craters of such a small body are its whole shape, and there is little of it. So its chunks
		// are cut as if they were this much nearer.
		constexpr double CRATERED = 0.4;

		// How far two boxes are apart along the axis they are furthest apart on.
		double Apart(
			const std::array<double, 3> &low, double side, const std::array<double, 3> &middle, double half
		) {
			double apart = 0.0;
			for (size_t axis = 0; axis < 3; ++axis)
				apart = std::max(
					{apart, low[axis] - (middle[axis] + half), middle[axis] - half - (low[axis] + side)}
				);
			return apart;
		}

		// The same walk over round bodies: what lies between the lowest and the highest ground of
		// one, on this side of its horizon.
		struct RoundWalk {
			struct Body {
				PlanetPlace Middle{};
				double Inner = 0.0, Outer = 0.0;
				// Metres from the eye at which its coarsest chunks would be chosen.
				double Coarsest = 0.0;
				// How far off its chunks count as, for each metre they are.
				double Counts = 1.0;
				// From the middle to the eye, of length one, and the widest angle between that and
				// a place that can be seen.
				PlanetPlace ToEye{};
				double Widest = std::numbers::pi;
			};
			std::array<double, 3> Eye;
			double VoxelSize, Detail, Furthest, Near;
			uint8_t Finest;
			const RoundGround &Ground;
			// Metres between the lowest and the highest ground of any body.
			double Thickest = 0.0;
			const std::function<bool(const TerrainChunkKey &)> *Edited = nullptr;
			std::vector<Body> Bodies;

			RoundWalk(const std::array<double, 3> &eye, const TerrainReach &reach)
				: Eye(eye), VoxelSize(reach.VoxelSize), Detail(std::max(reach.Detail, 1.0f)),
				  Furthest(reach.Distance), Near(reach.Near), Finest(reach.Finest), Ground(*reach.Round),
				  Edited(&reach.Edited) {
				for (const RoundGround::Body &from : reach.Round->Bodies()) {
					Body body{from.Middle, from.Inner, from.Outer};
					Thickest = std::max(Thickest, from.Outer - from.Inner);
					double away = 0.0;
					for (size_t axis = 0; axis < 3; ++axis)
						away += (eye[axis] - from.Middle[axis]) * (eye[axis] - from.Middle[axis]);
					away = std::sqrt(away);
					if (from.Outer < away * LEAST_SEEN) continue;
					uint8_t level = 0;
					while (level + 2 < TERRAIN_LEVELS && CellOf(level + 1) * LEAST_CELLS <= from.Radius)
						++level;
					body.Coarsest = Detail * SideOf(level);
					if (away > 1.0)
						for (size_t axis = 0; axis < 3; ++axis)
							body.ToEye[axis] = (eye[axis] - from.Middle[axis]) / away;
					if (from.Radius <= TUNNELLED && from.Land->Planet().Craters > 0.0f)
						body.Counts = CRATERED;
					if (from.Radius > TUNNELLED && away > 1.0) {
						// What is solid for certain stands in the way. In a shaft that is what is
						// under the eye.
						const double solid = std::max(std::min(from.Inner, away), 0.0);
						// As if it stood twice as high over that, for it may rise before the next
						// set is there.
						const double raised = away + std::max(away - solid, RISE);
						body.Widest = std::acos(solid / raised) + std::acos(solid / from.Outer);
					}
					Bodies.push_back(body);
				}
			}

			double CellOf(uint8_t level) const {
				return VoxelSize * double(1u << level);
			}
			double SideOf(uint8_t level) const {
				return double(TERRAIN_CHUNK_CELLS) * CellOf(level);
			}

			// How far off a chunk counts as: no nearer than what the finest level is for, and no further
			// than what a body's coarsest is for, or a fast eye would see a far moon as a few flat faces.
			// Grows by no more than a metre for each metre one goes,
			// which is what keeps neighbours within a level of each other.
			double AwayOf(const std::array<double, 3> &low, double side) const {
				double off = Apart(low, side, Eye, 0.0);
				// In widths of a chunk that is no more than one for each a place is off, as for a detail
				// of one, so neighbours stay within a level of each other here as well.
				if (Near > 0.0 && off > Near) off = Detail * off - (Detail - 1.0) * Near;
				double away = std::max(off, Detail * SideOf(Finest));
				for (const Body &body : Bodies) {
					const double beside = Apart(low, side, body.Middle, body.Outer);
					away = std::min(away, body.Coarsest + beside);
					if (body.Counts < 1.0)
						away = std::min(away, off * body.Counts + beside * (1.0 - body.Counts));
				}
				return away;
			}

			bool Stands(const std::array<double, 3> &low, double side) const {
				// A cell of slack, because a chunk makes the edges on its border.
				const double slack = side / TERRAIN_CHUNK_CELLS;
				return std::ranges::any_of(Bodies, [&](const Body &body) {
					double near = 0.0, far = 0.0, middle = 0.0, along = 0.0;
					for (size_t axis = 0; axis < 3; ++axis) {
						const double from = low[axis] - slack - body.Middle[axis],
									 to = from + side + slack * 2.0;
						const double least = std::max({from, -to, 0.0}), most = std::max(-from, to);
						near += least * least;
						far += most * most;
						const double centre = (from + to) * 0.5;
						middle += centre * centre;
						along += centre * body.ToEye[axis];
					}
					if (near > body.Outer * body.Outer || (body.Inner > 0.0 && far < body.Inner * body.Inner))
						return false;
					if (body.Widest >= std::numbers::pi) return true;
					middle = std::sqrt(middle);
					const double round = (side * 0.5 + slack) * std::numbers::sqrt3;
					if (middle <= round) return true;
					const double angle = std::acos(std::clamp(along / middle, -1.0, 1.0));
					return angle - std::asin(round / middle) <= body.Widest;
				});
			}

			// Whether the ground is far from all of a chunk. Costs a height, and most of what lies
			// between the lowest and the highest land is far from it.
			bool Clear(const std::array<double, 3> &low, double side) const {
				const double slack = CLEAR * side;
				if (slack * 2.0 > Thickest) return false;
				const double half = side * 0.5;
				return std::abs(Ground.RoughAt({low[0] + half, low[1] + half, low[2] + half}, slack)) > slack;
			}

			void Visit(const TerrainChunkKey &key, std::vector<TerrainChunkKey> &out) const {
				const double side = SideOf(key.Level);
				const std::array<double, 3> low{key.X * side, key.Y * side, key.Z * side};
				if (Apart(low, side, Eye, 0.0) > Furthest) return;
				if ((!Stands(low, side) || Clear(low, side)) && (!*Edited || !(*Edited)(key))) return;
				if (key.Level == 0 || AwayOf(low, side) >= Detail * side) {
					out.push_back(key);
					return;
				}
				for (int32_t part = 0; part < 8; ++part)
					Visit(
						{key.X * 2 + (part & 1),
						 key.Y * 2 + ((part >> 1) & 1),
						 key.Z * 2 + ((part >> 2) & 1),
						 uint8_t(key.Level - 1)},
						out
					);
			}
		};
	}

	void SelectTerrainChunks(
		const std::array<double, 3> &eye, const TerrainReach &reach, std::vector<TerrainChunkKey> &out
	) {
		out.clear();
		if (!(reach.VoxelSize > 0.0f) || !(reach.Distance > 0.0) || !(reach.Highest >= reach.Lowest)) return;
		for (const double part : eye)
			if (!std::isfinite(part) || std::abs(part) > 1e9) return;
		if (reach.Round != nullptr) {
			const RoundWalk walk(eye, reach);
			// Eight of the widest chunks hold the lattice.
			for (int32_t part = 0; part < 8; ++part)
				walk.Visit({(part & 1) - 1, ((part >> 1) & 1) - 1, (part >> 2) - 1, TERRAIN_LEVELS - 1}, out);
			std::ranges::sort(out);
			return;
		}
		const double detail = std::max(reach.Detail, 1.0f);
		uint8_t top = 0;
		const auto side = [&] { return double(TERRAIN_CHUNK_CELLS) * TerrainCellSize(reach.VoxelSize, top); };
		while (top + 1 < TERRAIN_FLAT_LEVELS && side() * detail < reach.Distance)
			++top;
		const LevelWalk walk{eye, reach, out};
		const auto cell = [&](double at) { return int32_t(std::floor(at / side())); };
		for (int32_t z = cell(eye[2] - reach.Distance); z <= cell(eye[2] + reach.Distance); ++z)
			for (int32_t y = cell(reach.Lowest); y <= cell(reach.Highest); ++y)
				for (int32_t x = cell(eye[0] - reach.Distance); x <= cell(eye[0] + reach.Distance); ++x)
					walk.Visit({x, y, z, top});
		std::ranges::sort(out);
	}

	double TerrainStep(const std::array<double, 3> &eye, const TerrainReach &reach) {
		const double least = double(reach.VoxelSize) * TERRAIN_CHUNK_CELLS * 0.25;
		if (reach.Round == nullptr) return least;
		// The chunk under the eye was cut from one whose own reach the ground was inside of.
		return std::max(least, reach.Round->ClearanceAt(eye) * 0.125 / std::max(reach.Detail, 1.0f));
	}

	uint32_t TerrainLevelsBehind(
		std::span<const TerrainChunkKey> selected, const std::array<double, 3> &eye, const TerrainReach &reach
	) {
		if (reach.Round == nullptr || selected.empty()) return 0;
		const RoundWalk walk(eye, reach);
		uint32_t behind = 0;
		// Where a chunk of the set is nearer than its width asks for, it would be cut. How often,
		// where the eye is nearest to it, is what the eye lacks there.
		for (const TerrainChunkKey &key : selected) {
			const double side = walk.SideOf(key.Level);
			const double away = walk.AwayOf({key.X * side, key.Y * side, key.Z * side}, side);
			uint32_t cuts = 0;
			for (double cut = side; cuts < key.Level && away < walk.Detail * cut; cut *= 0.5)
				++cuts;
			behind = std::max(behind, cuts);
		}
		return behind;
	}

	TerrainSurroundings
	TerrainSurroundingsOf(std::span<const TerrainChunkKey> selected, const TerrainChunkKey &key) {
		TerrainSurroundings around = TerrainSurroundings::Uniform(key.Level);
		const auto has = [&](const TerrainChunkKey &wanted) {
			return std::ranges::binary_search(selected, wanted);
		};
		for (int32_t z = -1; z <= 1; ++z)
			for (int32_t y = -1; y <= 1; ++y)
				for (int32_t x = -1; x <= 1; ++x) {
					const TerrainChunkKey beside{key.X + x, key.Y + y, key.Z + z, key.Level};
					if (has(beside)) continue;
					if (key.Level + 1 < TERRAIN_LEVELS &&
						has({beside.X >> 1, beside.Y >> 1, beside.Z >> 1, uint8_t(key.Level + 1)})) {
						around.At(x, y, z) = uint8_t(key.Level + 1);
						continue;
					}
					if (key.Level == 0) continue;
					// Some child of the place may lie past the heights the walk keeps, so
					// any of them says it is split.
					for (int32_t part = 0; part < 8; ++part)
						if (has(
								{beside.X * 2 + (part & 1),
								 beside.Y * 2 + ((part >> 1) & 1),
								 beside.Z * 2 + ((part >> 2) & 1),
								 uint8_t(key.Level - 1)}
							)) {
							around.At(x, y, z) = uint8_t(key.Level - 1);
							break;
						}
				}
		return around;
	}
}
