#include <engine/water/ShoreSurface.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace engine::water {
	namespace {
		// Metres of water in which a wave feels the ground fully.
		constexpr float FELT_FULLY = 4.0f;
		// The steepest front a wave has, in metres up a metre along.
		constexpr float STEEPEST_FRONT = 0.8f;
		// How far a crest in shallow water leans at most: 0 is a sine, 1 a wall.
		constexpr float MOST_LEAN = 0.72f;
		// A wave is this share of the depth high at most.
		constexpr float MOST_OF_DEPTH = 0.8f;
		// The lean of the level that runs up the ground: up fast and back slowly.
		constexpr float LEVEL_LEAN = 0.5f;
		// Metres a second the sheet on the ground runs at most.
		constexpr float FASTEST_SHEET = 5.0f;

		// A number and how it changes for a metre along X, a metre along Z and a second.
		// With it the slope and the speed of the surface follow from its height, however
		// many steps that takes.
		struct Rate {
			float Value = 0.0f, X = 0.0f, Z = 0.0f, T = 0.0f;
		};

		Rate operator+(const Rate &a, const Rate &b) {
			return {a.Value + b.Value, a.X + b.X, a.Z + b.Z, a.T + b.T};
		}
		Rate operator-(const Rate &a, const Rate &b) {
			return {a.Value - b.Value, a.X - b.X, a.Z - b.Z, a.T - b.T};
		}
		Rate operator*(const Rate &a, float b) {
			return {a.Value * b, a.X * b, a.Z * b, a.T * b};
		}
		Rate operator+(const Rate &a, float b) {
			return {a.Value + b, a.X, a.Z, a.T};
		}
		// `value` with the change of `a` times `slope`.
		Rate Through(const Rate &a, float value, float slope) {
			return {value, a.X * slope, a.Z * slope, a.T * slope};
		}
		Rate operator*(const Rate &a, const Rate &b) {
			return {
				a.Value * b.Value,
				a.X * b.Value + b.X * a.Value,
				a.Z * b.Value + b.Z * a.Value,
				a.T * b.Value + b.T * a.Value
			};
		}
		Rate Inverse(const Rate &a) {
			const float inverse = 1.0f / a.Value;
			return Through(a, inverse, -inverse * inverse);
		}
		Rate Root(const Rate &a) {
			const float root = std::sqrt(a.Value);
			return Through(a, root, 0.5f / root);
		}
		Rate Least(const Rate &a, const Rate &b) {
			return a.Value < b.Value ? a : b;
		}
		Rate AtLeast(const Rate &a, float b) {
			return a.Value > b ? a : Rate{b};
		}
		Rate Mix(const Rate &a, const Rate &b, const Rate &share) {
			return a + (b - a) * share;
		}
		// The smooth step of `a` from `low` to `high`.
		Rate Step(float low, float high, const Rate &a) {
			const float share = std::clamp((a.Value - low) / (high - low), 0.0f, 1.0f);
			return Through(
				a, share * share * (3.0f - 2.0f * share), 6.0f * share * (1.0f - share) / (high - low)
			);
		}

		// Four fields of a map at a place.
		using Fields = std::array<Rate, 4>;

		// The nine cells round a place, by the quadratic B-spline, and its slope.
		struct Near {
			std::array<size_t, 9> Cell{};
			std::array<float, 9> Share{}, AlongX{}, AlongZ{};
		};

		Near NearOf(const ShoreMap &map, float x, float z) {
			struct Side {
				int32_t Middle = 0;
				std::array<float, 3> Share{}, Slope{};
			};
			const auto sideOf = [&](float metres, int32_t cells) {
				const float place =
					std::clamp(metres / map.CellMetres - 0.5f, 0.0f, static_cast<float>(cells - 1));
				Side side;
				side.Middle = static_cast<int32_t>(place + 0.5f);
				const float off = place - static_cast<float>(side.Middle), one = 1.0f / map.CellMetres;
				side.Share = {
					0.5f * (0.5f - off) * (0.5f - off), 0.75f - off * off, 0.5f * (0.5f + off) * (0.5f + off)
				};
				side.Slope = {(off - 0.5f) * one, -2.0f * off * one, (0.5f + off) * one};
				return side;
			};
			const Side sideX = sideOf(x, map.CellsX), sideZ = sideOf(z, map.CellsZ);
			Near near;
			for (size_t at = 0; at < 9; at++) {
				const size_t column = at % 3, row = at / 3;
				const int32_t cellX =
					std::clamp(sideX.Middle + static_cast<int32_t>(column) - 1, 0, map.CellsX - 1);
				const int32_t cellZ =
					std::clamp(sideZ.Middle + static_cast<int32_t>(row) - 1, 0, map.CellsZ - 1);
				near.Cell[at] =
					static_cast<size_t>(cellZ) * static_cast<size_t>(map.CellsX) + static_cast<size_t>(cellX);
				near.Share[at] = sideX.Share[column] * sideZ.Share[row];
				near.AlongX[at] = sideX.Slope[column] * sideZ.Share[row];
				near.AlongZ[at] = sideX.Share[column] * sideZ.Slope[row];
			}
			return near;
		}

		std::array<float, 4> RowOf(const ShoreCell &cell) {
			return {cell.Ground, cell.WaveDepth, cell.Sheet, cell.Sideways};
		}
		std::array<float, 4> RowOf(const ShoreWay &way) {
			return {way.PlaceX, way.PlaceZ, way.Height, way.RunUp};
		}

		template <typename Cell> Fields Read(const std::vector<Cell> &cells, const Near &near) {
			Fields fields;
			for (size_t at = 0; at < 9; at++) {
				const std::array<float, 4> row = RowOf(cells[near.Cell[at]]);
				for (size_t field = 0; field < 4; field++) {
					fields[field].Value += row[field] * near.Share[at];
					fields[field].X += row[field] * near.AlongX[at];
					fields[field].Z += row[field] * near.AlongZ[at];
				}
			}
			return fields;
		}

		Fields Mix(const Fields &a, const Fields &b, float share) {
			Fields fields;
			for (size_t field = 0; field < 4; field++)
				fields[field] = a[field] + (b[field] - a[field]) * share;
			return fields;
		}

		// Which of a map's headings the waves along a unit vector belong to.
		size_t HeadingOf(const ShoreMap &map, float directionX, float directionZ) {
			if (map.Ways.size() < static_cast<size_t>(SHORE_HEADINGS)) return 0;
			// The four of a sea whose wind may turn are along the axes, see `Shores.cpp`.
			if (std::fabs(directionX) >= std::fabs(directionZ)) return directionX >= 0.0f ? 0 : 2;
			return directionZ >= 0.0f ? 1 : 3;
		}

		// What the waves of every heading find at a place, mixed from the map there was and
		// the one that takes over.
		class ShoreFields {
		  public:
			ShoreFields(const ShoreView &shore, float x, float z) : Now(*shore.Map), Share(shore.Share) {
				NowNear = NearOf(Now, x, z);
				All = Read(Now.Cells, NowNear);
				if (Share >= 1.0f) return;
				Last = shore.Last.get();
				if (Last != nullptr) LastNear = NearOf(*Last, x, z);
				const Fields open{Rate{-Now.Sea.Depth}, Rate{SHORE_FELT_DEPTH}, Rate{1.0f}, Rate{1.0f}};
				All = Mix(Last != nullptr ? Read(Last->Cells, LastNear) : open, All, Share);
			}

			const Fields &OfCell() const {
				return All;
			}

			const Fields &OfWave(float directionX, float directionZ) {
				const size_t heading = HeadingOf(Now, directionX, directionZ);
				const size_t before = Last != nullptr ? HeadingOf(*Last, directionX, directionZ) : 0;
				const size_t slot = heading * static_cast<size_t>(SHORE_HEADINGS) + before;
				if (!Known[slot]) {
					Known[slot] = true;
					Ways[slot] = Read(Now.Ways[heading], NowNear);
					if (Share < 1.0f) {
						const Fields open{Rate{}, Rate{}, Rate{1.0f}, Rate{}};
						Ways[slot] = Mix(
							Last != nullptr ? Read(Last->Ways[before], LastNear) : open, Ways[slot], Share
						);
					}
				}
				return Ways[slot];
			}

		  private:
			const ShoreMap &Now;
			const ShoreMap *Last = nullptr;
			float Share = 1.0f;
			Near NowNear, LastNear;
			Fields All;
			std::array<Fields, static_cast<size_t>(SHORE_HEADINGS *SHORE_HEADINGS)> Ways{};
			std::array<bool, static_cast<size_t>(SHORE_HEADINGS *SHORE_HEADINGS)> Known{};
		};

		// 0 at the sides of the box and 1 inside, over the band the map itself fades in.
		Rate InsideOf(const ShoreMap &map, float x, float z) {
			const float width = static_cast<float>(map.CellsX) * map.CellMetres;
			const float length = static_cast<float>(map.CellsZ) * map.CellMetres;
			const Rate alongX = x * 2.0f < width ? Rate{x, 1.0f} : Rate{width - x, -1.0f};
			const Rate alongZ = z * 2.0f < length ? Rate{z, 0.0f, 1.0f} : Rate{length - z, 0.0f, -1.0f};
			return Step(0.0f, std::min(width, length) * SHORE_EDGE_SHARE, Least(alongX, alongZ));
		}

		// Two sums over the waves, a quarter turn apart. `Up` is the height of the surface,
		// and the length of both the height of the wave there.
		struct Sums {
			Rate Up, Aside;

			void Add(const Rate &height, const Rate &sine, const Rate &cosine) {
				Up = Up + height * cosine;
				Aside = Aside + height * sine;
			}
			Rate Length() const {
				Rate square = Up * Up + Aside * Aside;
				square.Value += 1.0e-10f;
				return Root(square);
			}
		};

		// The height, for a wave one metre high from its middle, of a crest that leans.
		//
		// @param rise,along Where in the wave: 1 at the crest, and 1 on its way up.
		// @param lean 0 is a sine and 1 a wall.
		// @param front 0 is a crest sharper than its trough and 1 a front steeper than its back.
		Rate Leaning(const Rate &rise, const Rate &along, const Rate &lean, const Rate &front) {
			constexpr float QUARTER = std::numbers::pi_v<float> * 0.5f;
			const float angle = QUARTER * front.Value;
			const Rate sine = Through(front, std::sin(angle), QUARTER * std::cos(angle));
			const Rate cosine = Through(front, std::cos(angle), -QUARTER * std::sin(angle));
			const Rate root = Root((lean * lean) * -1.0f + 1.0f);
			const Rate above = rise - lean * cosine * Inverse(root + 1.0f);
			const Rate below = (lean * (along * sine + rise * cosine)) * -1.0f + 1.0f;
			return root * above * Inverse(below);
		}
	}

	bool OverShore(const ShoreView &shore, float x, float z) {
		if (shore.Map == nullptr) return false;
		const float overX = x - shore.Corner.X, overZ = z - shore.Corner.Z;
		return overX > 0.0f && overZ > 0.0f &&
			   overX < static_cast<float>(shore.Map->CellsX) * shore.Map->CellMetres &&
			   overZ < static_cast<float>(shore.Map->CellsZ) * shore.Map->CellMetres;
	}

	ShorePoint
	EvaluateShore(const ShoreView &shore, const WaveSet &set, float restX, float restZ, float below) {
		const float x = restX - shore.Corner.X, z = restZ - shore.Corner.Z;
		ShoreFields fields(shore, x, z);
		const auto &[ground, waveDepth, sheet, sideways] = fields.OfCell();
		// At the sides of the box the sea is as deep as outside of it.
		const Rate depth = (waveDepth + -SHORE_FELT_DEPTH) * InsideOf(*shore.Map, x, z) + SHORE_FELT_DEPTH;

		Sums sea, run;
		Rate movedX, movedZ;
		float crowded = 0.0f, height = 0.0f;
		ShorePoint point;
		const Rate isLong = Step(0.5f, 4.0f, depth);
		for (int32_t index = 0; index < set.Count; index++) {
			const Wave &part = set.Waves[index];
			const Fields &way = fields.OfWave(part.DirectionX, part.DirectionZ);
			Rate angle = (way[0] * part.DirectionX + way[1] * part.DirectionZ) * part.WaveNumber;
			angle = angle +
					Rate{
						part.WaveNumber * (part.DirectionX * restX + part.DirectionZ * restZ) + part.Phase,
						part.WaveNumber * part.DirectionX,
						part.WaveNumber * part.DirectionZ,
						-part.AngularFrequency
					};
			const Rate sine = Through(angle, std::sin(angle.Value), std::cos(angle.Value));
			const Rate cosine = Through(angle, std::cos(angle.Value), -std::sin(angle.Value));
			// Short waves are gone before the shore.
			const float stays = std::exp(-2.2f * part.WaveNumber * part.WaveNumber);
			const Rate rise = (isLong * (1.0f - stays) + stays) * part.Amplitude;
			const Rate atSea = rise * way[2];
			sea.Add(atSea, sine, cosine);
			run.Add(rise * way[3], sine, cosine);

			// It travels across its crests, which the ground has turned.
			const float number = std::sqrt(angle.X * angle.X + angle.Z * angle.Z);
			const float stretch = number / part.WaveNumber;
			const float towardX = number > 1.0e-6f ? angle.X / number : part.DirectionX;
			const float towardZ = number > 1.0e-6f ? angle.Z / number : part.DirectionZ;
			const Rate moved = atSea * sideways * sine * part.Sharpness;
			movedX = movedX - moved * towardX;
			movedZ = movedZ - moved * towardZ;
			const float turning =
				atSea.Value * part.AngularFrequency * (below > 0.0f ? std::exp(-number * below) : 1.0f);
			point.Velocity.X += towardX * turning * part.Sharpness * stretch * cosine.Value;
			point.Velocity.Z += towardZ * turning * part.Sharpness * stretch * cosine.Value;
			point.Velocity.Y += turning * sine.Value;
			crowded += atSea.Value * stretch;
			height += atSea.Value;
		}
		// How many times closer together than at sea the crests are.
		const float stretch = height > 1.0e-6f ? crowded / height : 1.0f;

		// No wave is much higher than the water is deep. What is over that has broken.
		const Rate half = sea.Length(), one = Inverse(half);
		const Rate most =
			AtLeast(depth, 0.0f) * MOST_OF_DEPTH + Step(FELT_FULLY, SHORE_FELT_DEPTH, depth) * 40.0f + 0.02f;
		const Rate full = half * 2.0f;
		const Rate broken = Step(0.75f, 1.15f, full * Inverse(most)) * Step(0.0f, 0.15f, depth);
		const Rate amplitude = Least(full, most) * 0.5f;
		// In shallow water a crest leans until its front is as steep as water stands.
		const Rate isShallow = (Step(1.5f, 5.0f, depth * Inverse(AtLeast(full, 0.05f))) * -1.0f + 1.0f) *
							   (Step(FELT_FULLY, SHORE_FELT_DEPTH, depth) * -1.0f + 1.0f);
		const float longest = set.Count > 0 ? set.Waves[0].WaveNumber : 0.0f;
		const Rate stands = AtLeast(amplitude * (-3.0f * longest * stretch / STEEPEST_FRONT) + 1.0f, 0.0f);
		const Rate lean = Least(isShallow * MOST_LEAN, stands);
		const Rate surface = amplitude * Leaning(sea.Up * one, sea.Aside * one * -1.0f, lean, broken);

		// Over the last of the water the wave turns into a level that climbs the ground.
		const Rate climbing = run.Length(), atRun = Inverse(climbing);
		const Rate level =
			climbing * 2.2f *
			(Leaning(run.Up * atRun, run.Aside * atRun * -1.0f, Rate{LEVEL_LEAN}, Rate{1.0f}) * 0.72f + 0.2f);
		const Rate isLand = Step(0.0f, 0.9f, depth) * -1.0f + 1.0f;
		const Rate water = Mix(surface, level, isLand);
		const Rate film = water - ground;
		// On a gentle slope a thin sheet runs up, and against a wall the water stands level.
		const Rate isSheet = Step(-0.75f, 0.15f, ground);
		const Rate keeps = (sheet * -1.0f + 1.0f) * isSheet * -1.0f + 1.0f;
		const Rate top = ground + (film.Value > 0.0f ? film * keeps : film);

		point.Offset = {movedX.Value, top.Value, movedZ.Value};
		point.XAlongX = 1.0f + movedX.X;
		point.XAlongZ = movedX.Z;
		point.ZAlongX = movedZ.X;
		point.ZAlongZ = 1.0f + movedZ.Z;
		const core::Vector3 normal{
			top.Z * point.ZAlongX - point.ZAlongZ * top.X,
			point.ZAlongZ * point.XAlongX - point.XAlongZ * point.ZAlongX,
			point.XAlongZ * top.X - top.Z * point.XAlongX
		};
		point.Normal = normal.Unit();
		point.Crowding = std::clamp(1.0f - normal.Y, 0.0f, 1.0f);
		point.Ground = ground.Value;
		point.Film = film.Value > 0.0f ? film.Value * keeps.Value : film.Value;
		point.Broken = broken.Value;

		// What of the rise and fall the waves by themselves do not have is in it at every depth.
		point.Velocity.Y += top.T - sea.Up.T;
		// A wave that broke moves less water along, and the sheet runs up and down the slope.
		const float left = amplitude.Value * one.Value * (1.0f - isLand.Value);
		const float slope = ground.X * ground.X + ground.Z * ground.Z;
		const float climb = level.T / (slope + 0.01f);
		const float runs = std::sqrt(slope) * std::fabs(climb);
		const float share = isLand.Value * (runs > FASTEST_SHEET ? FASTEST_SHEET / runs : 1.0f);
		point.Velocity.X = point.Velocity.X * left + ground.X * climb * share;
		point.Velocity.Z = point.Velocity.Z * left + ground.Z * climb * share;
		return point;
	}
}
