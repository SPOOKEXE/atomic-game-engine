#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/water/ShallowWater.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::water {
	namespace {
		// Share of a cell a wave may cross in one piece, and the most pieces.
		//@{
		constexpr float WAVE_SHARE = 0.125f;
		constexpr int32_t MAX_PIECES = 8;
		//@}
		// Share of a cell the water itself may cross. A cell has four sides, so at
		// a quarter each it can never give more than it holds.
		constexpr float FLOW_SHARE = 0.25f;
		// Metres a mound under a body may stand.
		constexpr float MAX_MOUND = 4.0f;
		// The most metres a second a spring raises its cells by: past any flood, and low
		// enough that the squares of a step stay finite.
		constexpr float MOST_POUR = 1.0e4f;
		// Share of its speed the water under a body loses a second, and the metres of
		// mound that count as fully under one. The waves a raft makes are paid for
		// here, or its crates would drive each other for ever.
		//@{
		constexpr float HOLD_RATE = 12.0f;
		constexpr float HOLD_METRES = 0.05f;
		//@}
		// Rows one job steps, and the cells below which waking one costs more than
		// the rows do.
		//@{
		constexpr size_t ROWS_PER_JOB = 16;
		constexpr size_t CELLS_TO_SHARE = 16384;
		//@}

		// One side between two cells: how far apart the surfaces stand across it,
		// and the water that would cross it either way. The shader has the twin.
		struct Side {
			float Rise = 0.0f;
			// Metres the bodies over it raise the surface by, mean of the two cells.
			float Raised = 0.0f;
			// Metres of water over the higher bed, on the low side and the high.
			float Low = 0.0f;
			float High = 0.0f;

			[[nodiscard]] float Carries(float speed) const {
				return speed > 0.0f ? Low : High;
			}
		};

		// Reads one grid, with the walls the array's own edge makes.
		struct Reader {
			const ShallowGrid &Grid;

			[[nodiscard]] Side SideOf(size_t low, size_t high) const {
				const float sill = std::max(Grid.Bed[low], Grid.Bed[high]);
				// Water below the sill cannot see the drop behind it, so a fall
				// pours at its lip's speed and a dry bank pushes nobody.
				const float a = std::max(Grid.Bed[low] + Grid.Water[low] + Grid.Raised[low], sill);
				const float b = std::max(Grid.Bed[high] + Grid.Water[high] + Grid.Raised[high], sill);
				return {
					b - a,
					(Grid.Raised[low] + Grid.Raised[high]) * 0.5f,
					std::min(a - sill, Grid.Water[low]),
					std::min(b - sill, Grid.Water[high])
				};
			}

			[[nodiscard]] float SpeedX(int32_t x, int32_t z) const {
				return x < 0 || z < 0 || x >= Grid.CellsX || z >= Grid.CellsZ ? 0.0f
																			  : Grid.SpeedX[Grid.Index(x, z)];
			}

			[[nodiscard]] float SpeedZ(int32_t x, int32_t z) const {
				return x < 0 || z < 0 || x >= Grid.CellsX || z >= Grid.CellsZ ? 0.0f
																			  : Grid.SpeedZ[Grid.Index(x, z)];
			}

			// Square metres a second across a side, for each metre of it.
			//@{
			[[nodiscard]] float FlowX(int32_t x, int32_t z) const {
				const float speed = SpeedX(x, z);
				if (speed == 0.0f || x + 1 >= Grid.CellsX) return 0.0f;
				return speed * SideOf(Grid.Index(x, z), Grid.Index(x + 1, z)).Carries(speed);
			}

			[[nodiscard]] float FlowZ(int32_t x, int32_t z) const {
				const float speed = SpeedZ(x, z);
				if (speed == 0.0f || z + 1 >= Grid.CellsZ) return 0.0f;
				return speed * SideOf(Grid.Index(x, z), Grid.Index(x, z + 1)).Carries(speed);
			}
			//@}
		};

		// The new speed across one side.
		//
		// @param momentum What the water carries in less what it carries out, over
		//                 the metres of water here and the size of a cell.
		float NextSpeed(const Side &side, float speed, float momentum, const ShallowPiece &piece) {
			// What a body floats in, it also holds back.
			const float hold = piece.Hold * std::min(side.Raised / HOLD_METRES, 1.0f);
			float next = speed * piece.Kept / (1.0f + hold) - piece.Seconds * momentum -
						 piece.PerCell * piece.Gravity * side.Rise;
			const float carried = side.Carries(next);
			if (carried <= SHALLOW_FILM) return 0.0f;
			next /= 1.0f + piece.Seconds * piece.Drag * std::fabs(next) / std::pow(carried, 4.0f / 3.0f);
			return std::clamp(next, -piece.Fastest, piece.Fastest);
		}

		// One side's part of the momentum sum: water moving at `mean` brings the
		// speed of the side it comes from.
		float Carry(float mean, float before, float after, float here) {
			return mean * ((mean >= 0.0f ? before : after) - here);
		}

		// Whether anything can cross a side. What moves inside another body of water
		// is that body's.
		bool Runs(const ShallowGrid &grid, const Side &side, size_t low, size_t high) {
			return (side.Low > SHALLOW_FILM || side.High > SHALLOW_FILM) &&
				   (grid.Held[low] <= SHALLOW_FREE || grid.Held[high] <= SHALLOW_FREE);
		}

		void StepSpeedRow(
			const ShallowGrid &grid,
			int32_t z,
			const ShallowPiece &piece,
			float *nextX,
			float *nextZ,
			float &fastest
		) {
			const Reader read{grid};
			for (int32_t x = 0; x < grid.CellsX; x++) {
				const size_t here = grid.Index(x, z);
				float speedX = 0.0f, speedZ = 0.0f;
				if (x + 1 < grid.CellsX) {
					const size_t beside = here + 1;
					const Side side = read.SideOf(here, beside);
					if (Runs(grid, side, here, beside)) {
						const float speed = grid.SpeedX[here];
						const float mean =
							std::max((grid.Water[here] + grid.Water[beside]) * 0.5f, SHALLOW_FILM);
						const float flow = read.FlowX(x, z);
						const float after =
							Carry((flow + read.FlowX(x + 1, z)) * 0.5f, speed, read.SpeedX(x + 1, z), speed);
						const float before =
							Carry((read.FlowX(x - 1, z) + flow) * 0.5f, read.SpeedX(x - 1, z), speed, speed);
						const float right = Carry(
							(read.FlowZ(x, z) + read.FlowZ(x + 1, z)) * 0.5f,
							speed,
							read.SpeedX(x, z + 1),
							speed
						);
						const float left = Carry(
							(read.FlowZ(x, z - 1) + read.FlowZ(x + 1, z - 1)) * 0.5f,
							read.SpeedX(x, z - 1),
							speed,
							speed
						);
						speedX = NextSpeed(
							side, speed, (after - before + right - left) / (mean * grid.CellMetres), piece
						);
					}
				}
				if (z + 1 < grid.CellsZ) {
					const size_t beside = here + static_cast<size_t>(grid.CellsX);
					const Side side = read.SideOf(here, beside);
					if (Runs(grid, side, here, beside)) {
						const float speed = grid.SpeedZ[here];
						const float mean =
							std::max((grid.Water[here] + grid.Water[beside]) * 0.5f, SHALLOW_FILM);
						const float flow = read.FlowZ(x, z);
						const float after =
							Carry((flow + read.FlowZ(x, z + 1)) * 0.5f, speed, read.SpeedZ(x, z + 1), speed);
						const float before =
							Carry((read.FlowZ(x, z - 1) + flow) * 0.5f, read.SpeedZ(x, z - 1), speed, speed);
						const float right = Carry(
							(read.FlowX(x, z) + read.FlowX(x, z + 1)) * 0.5f,
							speed,
							read.SpeedZ(x + 1, z),
							speed
						);
						const float left = Carry(
							(read.FlowX(x - 1, z) + read.FlowX(x - 1, z + 1)) * 0.5f,
							read.SpeedZ(x - 1, z),
							speed,
							speed
						);
						speedZ = NextSpeed(
							side, speed, (after - before + right - left) / (mean * grid.CellMetres), piece
						);
					}
				}
				nextX[x] = speedX;
				nextZ[x] = speedZ;
				fastest = std::max({fastest, std::fabs(speedX), std::fabs(speedZ)});
			}
		}

		bool Covers(const ShallowPour &pour, float x, float z) {
			const float offX = x - pour.X, offZ = z - pour.Z;
			return offX * offX + offZ * offZ <= pour.Radius * pour.Radius;
		}

		void RaiseUnderBodies(ShallowGrid &grid, std::span<const ShallowBody> bodies) {
			std::ranges::fill(grid.Raised, 0.0f);
			for (const ShallowBody &body : bodies.first(std::min(bodies.size(), MAX_SHALLOW_BODIES))) {
				const auto [radius, metres] = MoundOf(body, grid.CellMetres);
				if (!(metres > 0.0f) || !std::isfinite(body.X) || !std::isfinite(body.Z)) continue;
				const auto cell = [&](float place, int32_t most) {
					return static_cast<int32_t>(
						std::clamp(std::floor(place / grid.CellMetres), 0.0f, static_cast<float>(most - 1))
					);
				};
				for (int32_t z = cell(body.Z - radius, grid.CellsZ); z <= cell(body.Z + radius, grid.CellsZ);
					 z++)
					for (int32_t x = cell(body.X - radius, grid.CellsX);
						 x <= cell(body.X + radius, grid.CellsX);
						 x++) {
						const float offX = (static_cast<float>(x) + 0.5f) * grid.CellMetres - body.X;
						const float offZ = (static_cast<float>(z) + 0.5f) * grid.CellMetres - body.Z;
						const float share = 1.0f - (offX * offX + offZ * offZ) / (radius * radius);
						if (share > 0.0f) grid.Raised[grid.Index(x, z)] += metres * share;
					}
			}
		}

		// Runs `row(z)` for every row, shared out when there are enough of them.
		template <typename Row> void EachRow(const ShallowGrid &grid, const Row &row) {
			if (grid.Water.size() < CELLS_TO_SHARE) {
				for (int32_t z = 0; z < grid.CellsZ; z++)
					row(z);
				return;
			}
			parallel::Jobs::For(
				static_cast<size_t>(grid.CellsZ), ROWS_PER_JOB, [&](size_t begin, size_t end) {
					for (size_t z = begin; z < end; z++)
						row(static_cast<int32_t>(z));
				}
			);
		}
	}

	void ShallowGrid::Resize(int32_t cellsX, int32_t cellsZ, float cellMetres) {
		CellsX = std::clamp(cellsX, 3, MAX_SHALLOW_CELLS);
		CellsZ = std::clamp(cellsZ, 3, MAX_SHALLOW_CELLS);
		CellMetres = std::max(cellMetres, 0.01f);
		const size_t cells = static_cast<size_t>(CellsX) * static_cast<size_t>(CellsZ);
		Bed.assign(cells, 0.0f);
		Held.assign(cells, SHALLOW_FREE);
		Water.assign(cells, 0.0f);
		SpeedX.assign(cells, 0.0f);
		SpeedZ.assign(cells, 0.0f);
		Raised.assign(cells, 0.0f);
	}

	double ShallowGrid::Volume() const {
		double metres = 0.0;
		for (size_t index = 0; index < Water.size(); index++)
			if (Held[index] <= SHALLOW_FREE) metres += Water[index];
		return metres * CellMetres * CellMetres;
	}

	ShallowPiece PieceOf(const ShallowInput &input, float cellMetres, float deepest) {
		ShallowPiece piece;
		const float gravity = std::max(input.Gravity, 0.0f);
		deepest = std::max(deepest, 0.0f);
		const float pieces =
			std::ceil(std::sqrt(deepest * gravity) * input.Seconds / (WAVE_SHARE * cellMetres));
		piece.Pieces = static_cast<int32_t>(std::clamp(pieces, 1.0f, static_cast<float>(MAX_PIECES)));
		piece.Seconds = input.Seconds / static_cast<float>(piece.Pieces);
		piece.PerCell = piece.Seconds / cellMetres;
		const float fastest = WAVE_SHARE / piece.PerCell;
		piece.Gravity = deepest > 0.0f ? std::min(gravity, fastest * fastest / deepest) : gravity;
		piece.Drag = gravity * input.Roughness * input.Roughness;
		piece.Kept = 1.0f / (1.0f + piece.Seconds * std::max(input.Calming, 0.0f));
		piece.Hold = piece.Seconds * HOLD_RATE;
		piece.Fastest = FLOW_SHARE / piece.PerCell;
		return piece;
	}

	ShallowMound MoundOf(const ShallowBody &body, float cellMetres) {
		const float radius = std::max(1.5f * body.Radius, 1.5f * cellMetres);
		// A paraboloid holds half its cylinder.
		const float metres =
			2.0f * SHALLOW_MOUND_SHARE * body.Volume / (std::numbers::pi_v<float> * radius * radius);
		return {radius, std::isfinite(metres) ? std::clamp(metres, 0.0f, MAX_MOUND) : 0.0f};
	}

	ShallowPour PourOf(const ShallowGrid &grid, const ShallowSource &source) {
		if (!std::isfinite(source.X + source.Z + source.Radius + source.Rate)) return {};
		ShallowPour pour{source.X, source.Z, std::max(source.Radius, 0.75f * grid.CellMetres), 0.0f};
		int64_t cells = 0;
		for (int32_t z = 0; z < grid.CellsZ; z++)
			for (int32_t x = 0; x < grid.CellsX; x++)
				if (Covers(
						pour,
						(static_cast<float>(x) + 0.5f) * grid.CellMetres,
						(static_cast<float>(z) + 0.5f) * grid.CellMetres
					))
					cells++;
		if (cells > 0) {
			const float square = static_cast<float>(cells) * grid.CellMetres * grid.CellMetres;
			pour.Metres = std::clamp(source.Rate / square, -MOST_POUR, MOST_POUR);
		}
		return pour;
	}

	ShallowReport StepShallow(ShallowGrid &grid, const ShallowInput &input, std::vector<float> *gained) {
		ENGINE_PROFILE_CAT("water.shallow", core::ProfileCategory::Physics);
		ShallowReport report;
		if (grid.Water.empty() || !(input.Seconds > 0.0f)) return report;
		for (size_t index = 0; index < grid.Water.size(); index++) {
			if (grid.Held[index] > SHALLOW_FREE)
				grid.Water[index] = std::max(grid.Held[index] - grid.Bed[index], 0.0f);
			else
				report.DeepestWater = std::max(report.DeepestWater, grid.Water[index]);
		}
		RaiseUnderBodies(grid, input.Bodies);
		std::vector<ShallowPour> pours;
		for (const ShallowSource &source :
			 input.Sources.first(std::min(input.Sources.size(), MAX_SHALLOW_SOURCES))) {
			const ShallowPour pour = PourOf(grid, source);
			if (pour.Metres != 0.0f) pours.push_back(pour);
		}

		const ShallowPiece piece = PieceOf(input, grid.CellMetres, report.DeepestWater);
		report.Steps = piece.Pieces;
		const double area = static_cast<double>(grid.CellMetres) * grid.CellMetres;

		static thread_local std::vector<float> nextX, nextZ, nextWater;
		nextX.resize(grid.Water.size());
		nextZ.resize(grid.Water.size());
		nextWater.resize(grid.Water.size());
		// One a row, so that rows may be stepped in any order and summed in one.
		struct RowSums {
			float Fastest = 0.0f;
			double Added = 0.0, Removed = 0.0, Lent = 0.0;
		};
		std::vector<RowSums> rows(static_cast<size_t>(grid.CellsZ));
		for (int32_t step = 0; step < report.Steps; step++) {
			// Plain pointers, since a worker has thread locals of its own.
			float *const speedsX = nextX.data(), *const speedsZ = nextZ.data(),
						 *const waters = nextWater.data();
			EachRow(grid, [&](int32_t z) {
				const size_t row = grid.Index(0, z);
				float fastest = 0.0f;
				StepSpeedRow(grid, z, piece, speedsX + row, speedsZ + row, fastest);
				rows[static_cast<size_t>(z)].Fastest = fastest;
			});
			std::swap(grid.SpeedX, nextX);
			std::swap(grid.SpeedZ, nextZ);
			EachRow(grid, [&](int32_t z) {
				const Reader read{grid};
				RowSums &sums = rows[static_cast<size_t>(z)];
				for (int32_t x = 0; x < grid.CellsX; x++) {
					const size_t here = grid.Index(x, z);
					const float left =
						read.FlowX(x, z) - read.FlowX(x - 1, z) + read.FlowZ(x, z) - read.FlowZ(x, z - 1);
					float water = std::max(grid.Water[here] - piece.PerCell * left, 0.0f);
					if (grid.Held[here] > SHALLOW_FREE) {
						const float held = std::max(grid.Held[here] - grid.Bed[here], 0.0f);
						const double lent = (static_cast<double>(water) - held) * area;
						sums.Lent += lent;
						if (gained != nullptr) (*gained)[here] += static_cast<float>(lent);
						waters[here] = held;
						continue;
					}
					float comes = 0.0f, goes = 0.0f;
					// Rain on a wall runs off somewhere else.
					if (grid.Bed[here] < SHALLOW_WALL) {
						if (step == 0) {
							comes = input.Rain;
							goes = input.Soak;
						}
						const float placeX = (static_cast<float>(x) + 0.5f) * grid.CellMetres;
						const float placeZ = (static_cast<float>(z) + 0.5f) * grid.CellMetres;
						for (const ShallowPour &pour : pours) {
							if (!Covers(pour, placeX, placeZ)) continue;
							comes += std::max(pour.Metres, 0.0f) * piece.Seconds;
							goes += std::max(-pour.Metres, 0.0f) * piece.Seconds;
						}
					}
					// Counted from what the numbers became, since a little added to
					// a lot is rounded.
					const float full = water + comes;
					const float kept = std::max(full - goes, 0.0f);
					waters[here] = kept;
					sums.Added += static_cast<double>(full) - water;
					sums.Removed += static_cast<double>(full) - kept;
				}
			});
			std::swap(grid.Water, nextWater);
		}
		for (const RowSums &sums : rows) {
			report.FastestSpeed = std::max(report.FastestSpeed, sums.Fastest);
			report.Added += sums.Added * area;
			report.Removed += sums.Removed * area;
			report.Lent += sums.Lent;
		}
		return report;
	}
}
