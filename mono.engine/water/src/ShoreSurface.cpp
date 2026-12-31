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

		// Most steps of the search for the water over a place, and the metres that are near
		// enough to end it.
		constexpr int FINDING_STEPS = 5;
		constexpr float FOUND = 0.01f;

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

		// Four fields of a map at a place, and how each changes along X and Z.
		struct Fields {
			std::array<float, 4> Value{}, X{}, Z{};

			Rate operator[](size_t field) const {
				return {Value[field], X[field], Z[field]};
			}
		};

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
		std::array<float, 4> RowOf(const ShoreWall &wall) {
			return {wall.Coming, wall.Leaving, wall.Share, wall.Thrown};
		}

		template <typename Cell> Fields Read(const std::vector<Cell> &cells, const Near &near) {
			Fields fields;
			for (size_t at = 0; at < 9; at++) {
				const std::array<float, 4> row = RowOf(cells[near.Cell[at]]);
				const float share = near.Share[at], alongX = near.AlongX[at], alongZ = near.AlongZ[at];
				for (size_t field = 0; field < 4; field++)
					fields.Value[field] += row[field] * share;
				for (size_t field = 0; field < 4; field++)
					fields.X[field] += row[field] * alongX;
				for (size_t field = 0; field < 4; field++)
					fields.Z[field] += row[field] * alongZ;
			}
			return fields;
		}

		// The `ShoreWall` at a place. The cell in the middle tells whether there is any.
		Fields ReadWall(const ShoreMap &map, const Near &near) {
			if (map.Walls.empty() || map.Walls[near.Cell[4]].Share <= 0.0f) return {};
			return Read(map.Walls, near);
		}

		Fields Mix(const Fields &a, const Fields &b, float share) {
			Fields fields;
			for (size_t field = 0; field < 4; field++) {
				fields.Value[field] = a.Value[field] + (b.Value[field] - a.Value[field]) * share;
				fields.X[field] = a.X[field] + (b.X[field] - a.X[field]) * share;
				fields.Z[field] = a.Z[field] + (b.Z[field] - a.Z[field]) * share;
			}
			return fields;
		}

		// Which of a map's headings the waves along a unit vector belong to.
		size_t HeadingOf(const ShoreMap &map, float directionX, float directionZ) {
			if (map.Ways.size() < static_cast<size_t>(SHORE_HEADINGS)) return 0;
			// The four of a sea whose wind may turn are along the axes, see `Shores.cpp`.
			if (std::fabs(directionX) >= std::fabs(directionZ)) return directionX >= 0.0f ? 0 : 2;
			return directionZ >= 0.0f ? 1 : 3;
		}

		// 0 at the sides of the box and 1 inside, over the band the map itself fades in.
		Rate InsideOf(const ShoreMap &map, float x, float z) {
			const float width = static_cast<float>(map.CellsX) * map.CellMetres;
			const float length = static_cast<float>(map.CellsZ) * map.CellMetres;
			const Rate alongX = x * 2.0f < width ? Rate{x, 1.0f} : Rate{width - x, -1.0f};
			const Rate alongZ = z * 2.0f < length ? Rate{z, 0.0f, 1.0f} : Rate{length - z, 0.0f, -1.0f};
			return Step(0.0f, std::min(width, length) * SHORE_EDGE_SHARE, Least(alongX, alongZ));
		}

		// Whether metres from the low corner are in the box of a map.
		bool Within(const ShoreMap &map, float x, float z) {
			return x > 0.0f && z > 0.0f && x < static_cast<float>(map.CellsX) * map.CellMetres &&
				   z < static_cast<float>(map.CellsZ) * map.CellMetres;
		}

		// The fields of `ShoreCell` at a place. At the sides of the box the sea is as deep as
		// outside of it, and no sheet runs up there.
		Fields CellOf(const ShoreMap &map, const Near &near, float x, float z) {
			Fields fields = Read(map.Cells, near);
			const Rate inside = InsideOf(map, x, z);
			const auto fade = [&](size_t field, float open) {
				const Rate faded = (fields[field] + -open) * inside + open;
				fields.Value[field] = faded.Value;
				fields.X[field] = faded.X;
				fields.Z[field] = faded.Z;
			};
			fade(1, SHORE_FELT_DEPTH);
			fade(2, 1.0f);
			return fields;
		}

		// What the waves of every heading find at a place, in the map there was and in the one
		// that takes over. Outside of the box of one of them that one is open sea.
		class ShoreFields {
		  public:
			ShoreFields(const ShoreView &shore, float x, float z) : Now(*shore.Map), Share(shore.Share) {
				NowNear = NearOf(Now, x, z);
				All = CellOf(Now, NowNear, x, z);
				Walls[0] = ReadWall(Now, NowNear);
				if (Share >= 1.0f) return;
				// The ground is the same for both, and only the one whose box it is in knows it.
				const auto takeGround = [](Fields &fields, const Fields &from) {
					fields.Value[0] = from.Value[0];
					fields.X[0] = from.X[0];
					fields.Z[0] = from.Z[0];
				};
				Fields before{{0.0f, SHORE_FELT_DEPTH, 1.0f, 1.0f}, {}, {}};
				takeGround(before, All);
				Last = shore.Last.get();
				if (Last != nullptr) {
					const float lastX = x - shore.LastShift.X, lastZ = z - shore.LastShift.Z;
					LastNear = NearOf(*Last, lastX, lastZ);
					before = CellOf(*Last, LastNear, lastX, lastZ);
					Walls[1] = ReadWall(*Last, LastNear);
					if (!Within(*Last, lastX, lastZ))
						takeGround(before, All);
					else if (!Within(Now, x, z))
						takeGround(All, before);
				}
				All = Mix(before, All, Share);
			}

			const Fields &OfCell() const {
				return All;
			}

			// How many maps carry waves: the one that takes over, and until it has, the other.
			size_t Sides() const {
				return Share < 1.0f ? 2 : 1;
			}

			// The part of each wave that goes by the map of a side. The waves of both are added
			// and their places never mixed, which would slide every crest across the sea.
			float ShareOf(size_t side) const {
				return side == 0 ? Share : 1.0f - Share;
			}

			// The `ShoreWall` there, by the map of a side.
			const Fields &OfWall(size_t side) const {
				return Walls[side];
			}

			const Fields &OfWave(size_t side, float directionX, float directionZ) {
				static constexpr Fields OPEN{{0.0f, 0.0f, 1.0f, 0.0f}, {}, {}};
				const ShoreMap *map = side == 0 ? &Now : Last;
				if (map == nullptr) return OPEN;
				const size_t heading = HeadingOf(*map, directionX, directionZ);
				if (!Known[side][heading]) {
					Known[side][heading] = true;
					Ways[side][heading] = Read(map->Ways[heading], side == 0 ? NowNear : LastNear);
				}
				return Ways[side][heading];
			}

		  private:
			const ShoreMap &Now;
			const ShoreMap *Last = nullptr;
			float Share = 1.0f;
			Near NowNear, LastNear;
			Fields All;
			std::array<Fields, 2> Walls{};
			std::array<std::array<Fields, static_cast<size_t>(SHORE_HEADINGS)>, 2> Ways{};
			std::array<std::array<bool, static_cast<size_t>(SHORE_HEADINGS)>, 2> Known{};
		};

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

		// How high the waves that gather before a wall are for each metre of the waves at sea. They
		// come as sets, and with the average sea a cliff would hardly be struck.
		constexpr float GATHERED_HIGH = 1.35f;
		// A wave that would be a smaller share than this of its height at sea is left out there.
		constexpr float GATHERED_LEAST = 0.02f;

		// The share of a wave that is left where the water is shallow. Short waves are gone
		// before the shore.
		float LeftOf(const Wave &wave) {
			return std::exp(-2.2f * wave.WaveNumber * wave.WaveNumber);
		}

		// What a set of waves is in shallow water.
		struct Shallows {
			// `LeftOf` each.
			std::array<float, scene::MAX_WATER_WAVES> Left{};
			// `ShoreGathering`.
			float Gathers = 0.0f;
		};

		Shallows ShallowsOf(const WaveSet &set) {
			Shallows shallows;
			for (int32_t index = 0; index < set.Count; index++)
				shallows.Left[static_cast<size_t>(index)] = LeftOf(set.Waves[static_cast<size_t>(index)]);
			shallows.Gathers = ShoreGathering(set);
			return shallows;
		}

		// The waves at one rest point, before anything breaks.
		struct Swept {
			// How one wave moves the water, and its wave number there.
			struct Moving {
				float X = 0.0f, Y = 0.0f, Z = 0.0f, Number = 0.0f;
			};

			Rate Ground, Sheet, Depth, IsLand;
			Sums Sea, Run;
			Rate MovedX, MovedZ;
			// How many times closer together than at sea the crests are.
			float Stretch = 1.0f;
			// How high the waves are here for each metre they would be on their way in without
			// the ground.
			Rate Stays{1.0f};
			std::array<Moving, scene::MAX_WATER_WAVES> Waves{};
		};

		Swept Sweep(
			const ShoreView &shore, const WaveSet &set, const Shallows &shallows, float restX, float restZ
		) {
			const float x = restX - shore.Corner.X, z = restZ - shore.Corner.Z;
			ShoreFields fields(shore, x, z);
			const Fields &cell = fields.OfCell();
			Swept swept;
			swept.Ground = cell[0];
			swept.Sheet = cell[2];
			const Rate sideways = cell[3];
			swept.Depth = cell[1];
			swept.IsLand = Step(0.0f, 0.9f, swept.Depth) * -1.0f + 1.0f;
			const bool nearLand = swept.IsLand.Value > 0.0f;

			float crowded = 0.0f, height = 0.0f, came = 0.0f;
			Rate stands;
			const Rate isLong = Step(0.5f, 4.0f, swept.Depth);
			for (int32_t index = 0; index < set.Count; index++) {
				const Wave &part = set.Waves[static_cast<size_t>(index)];
				const float waveX = part.WaveNumber * part.DirectionX,
							waveZ = part.WaveNumber * part.DirectionZ;
				const float stays = shallows.Left[static_cast<size_t>(index)];
				Swept::Moving &moving = swept.Waves[static_cast<size_t>(index)];
				for (size_t side = 0; side < fields.Sides(); side++) {
					const Fields &way = fields.OfWave(side, part.DirectionX, part.DirectionZ);
					const Rate rise =
						(isLong * (1.0f - stays) + stays) * (part.Amplitude * fields.ShareOf(side));
					// Adds the share of the wave that has the phase `angle` here, to the sea and to
					// what climbs the ground.
					const auto add = [&](const Rate &angle, const Rate &share, bool climbs) {
						const float up = std::sin(angle.Value), across = std::cos(angle.Value);
						const Rate sine = Through(angle, up, across), cosine = Through(angle, across, -up);
						const Rate atSea = rise * way[2] * share;
						swept.Sea.Add(atSea, sine, cosine);
						if (nearLand && climbs) swept.Run.Add(rise * way[3] * share, sine, cosine);

						// It travels across its crests, which the ground has turned.
						const float number = std::sqrt(angle.X * angle.X + angle.Z * angle.Z);
						const float stretch = number / part.WaveNumber;
						const bool turned = number > 1.0e-6f;
						const float towardX = turned ? angle.X / number : part.DirectionX;
						const float towardZ = turned ? angle.Z / number : part.DirectionZ;
						const Rate moved = atSea * sideways * sine * part.Sharpness;
						swept.MovedX = swept.MovedX - moved * towardX;
						swept.MovedZ = swept.MovedZ - moved * towardZ;
						const float turning = atSea.Value * part.AngularFrequency;
						const float along = turning * part.Sharpness * stretch * across;
						moving.X += towardX * along;
						moving.Y += turning * up;
						moving.Z += towardZ * along;
						if (climbs) moving.Number += number * fields.ShareOf(side) * share.Value;
						crowded += atSea.Value * stretch;
						height += atSea.Value;
					};
					// Near a wall the long waves come square to it and are thrown back.
					const Fields &wall = fields.OfWall(side);
					const Rate faces = wall[2] * stays;
					add(way[0] * waveX + way[1] * waveZ +
							Rate{
								waveX * restX + waveZ * restZ + part.Phase,
								waveX,
								waveZ,
								-part.AngularFrequency
							},
						faces * -1.0f + 1.0f,
						true);
					const float square = part.Amplitude * part.Amplitude;
					const float gathers = shallows.Gathers * square * square;
					if (faces.Value > 0.0f && gathers > GATHERED_LEAST) {
						const float laterX = part.WaveNumber * FACED_LATER_X,
									laterZ = part.WaveNumber * FACED_LATER_Z;
						const Rate there{
							laterX * restX + laterZ * restZ + part.FacedPhase,
							laterX,
							laterZ,
							-part.AngularFrequency
						};
						const Rate comes = faces * gathers;
						add(wall[0] * part.WaveNumber + there, comes, true);
						add(wall[1] * part.WaveNumber + there, comes * wall[3], false);
					}
					stands = stands + way[2] * rise.Value;
					came += rise.Value;
				}
			}
			if (height > 1.0e-6f) swept.Stretch = crowded / height;
			if (came > 1.0e-6f) swept.Stays = stands * (1.0f / came);
			return swept;
		}

		// The surface from the sums, but its velocity.
		struct Shaped {
			ShorePoint Point;
			// How much of the waves' own motion is left where they broke, and the water that
			// the level on the ground moves, along X and Z.
			float Left = 1.0f, SheetX = 0.0f, SheetZ = 0.0f;
			// Metres a second it rises besides what the waves by themselves do.
			float Rising = 0.0f;
		};

		Shaped Shape(const Swept &swept, const WaveSet &set) {
			const Rate &ground = swept.Ground, &depth = swept.Depth, &isLand = swept.IsLand;
			// No wave is much higher than the water is deep. What is over that has broken.
			const Rate half = swept.Sea.Length(), one = Inverse(half);
			const Rate isDeep = Step(FELT_FULLY, SHORE_FELT_DEPTH, depth);
			const Rate most = AtLeast(depth, 0.0f) * MOST_OF_DEPTH + isDeep * 40.0f + 0.02f;
			const Rate full = half * 2.0f;
			// Water that lost height to the ground goes on as a bore, white in front, for as long
			// as it is near the 0.42 of the depth the map lets it down to. In the lee of land a
			// wave is lower too, but far lower than the water is deep.
			const Rate high = full * Inverse(most);
			const Rate came = high * Inverse(AtLeast(Least(swept.Stays, Rate{1.0f}), 0.05f));
			const Rate broken =
				Step(0.75f, 1.15f, came) * Step(0.35f, 0.55f, high) * Step(0.0f, 0.15f, depth);
			const Rate amplitude = Least(full, most) * 0.5f;
			// In shallow water a crest leans until its front is as steep as water stands.
			const Rate isShallow = (Step(1.5f, 5.0f, depth * Inverse(AtLeast(full, 0.05f))) * -1.0f + 1.0f) *
								   (isDeep * -1.0f + 1.0f);
			const float longest = set.Count > 0 ? set.Waves[0].WaveNumber : 0.0f;
			const Rate stands =
				AtLeast(amplitude * (-3.0f * longest * swept.Stretch / STEEPEST_FRONT) + 1.0f, 0.0f);
			const Rate lean = Least(isShallow * MOST_LEAN, stands);
			const Rate rise = swept.Sea.Up * one;
			Rate water =
				amplitude *
				(lean.Value > 0.0f ? Leaning(rise, swept.Sea.Aside * one * -1.0f, lean, broken) : rise);

			// Over the last of the water the wave turns into a level that climbs the ground.
			Shaped shaped;
			if (isLand.Value > 0.0f) {
				const Rate climbing = swept.Run.Length(), atRun = Inverse(climbing);
				const Rate leaned = Leaning(
					swept.Run.Up * atRun, swept.Run.Aside * atRun * -1.0f, Rate{LEVEL_LEAN}, Rate{1.0f}
				);
				const Rate level = climbing * 2.2f * (leaned * 0.72f + 0.2f);
				water = Mix(water, level, isLand);
				// The sheet runs up and down the slope.
				const float slope = ground.X * ground.X + ground.Z * ground.Z;
				const float climb = level.T / (slope + 0.01f);
				const float runs = std::sqrt(slope) * std::fabs(climb);
				const float share = isLand.Value * (runs > FASTEST_SHEET ? FASTEST_SHEET / runs : 1.0f);
				shaped.SheetX = ground.X * climb * share;
				shaped.SheetZ = ground.Z * climb * share;
			}
			const Rate film = water - ground;
			// On a gentle slope a thin sheet runs up, and against a wall the water stands level.
			const Rate isSheet = Step(-0.75f, 0.15f, ground);
			const Rate keeps = (swept.Sheet * -1.0f + 1.0f) * isSheet * -1.0f + 1.0f;
			const Rate top = ground + (film.Value > 0.0f ? film * keeps : film);

			ShorePoint &point = shaped.Point;
			point.Offset = {swept.MovedX.Value, top.Value, swept.MovedZ.Value};
			point.XAlongX = 1.0f + swept.MovedX.X;
			point.XAlongZ = swept.MovedX.Z;
			point.ZAlongX = swept.MovedZ.X;
			point.ZAlongZ = 1.0f + swept.MovedZ.Z;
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
			// A wave that broke moves less water along.
			shaped.Left = amplitude.Value * one.Value * (1.0f - isLand.Value);
			shaped.Rising = top.T - swept.Sea.Up.T;
			return shaped;
		}

		// Adds the velocity of the water `below` metres under the surface.
		ShorePoint Moving(const Swept &swept, const Shaped &shaped, int32_t count, float below) {
			ShorePoint point = shaped.Point;
			for (int32_t index = 0; index < count; index++) {
				const Swept::Moving &wave = swept.Waves[static_cast<size_t>(index)];
				const float share = below > 0.0f ? std::exp(-wave.Number * below) : 1.0f;
				point.Velocity = point.Velocity + core::Vector3{wave.X, wave.Y, wave.Z} * share;
			}
			point.Velocity.X = point.Velocity.X * shaped.Left + shaped.SheetX;
			point.Velocity.Y += shaped.Rising;
			point.Velocity.Z = point.Velocity.Z * shaped.Left + shaped.SheetZ;
			return point;
		}
	}

	float ShoreGathering(const WaveSet &set) {
		float highest = 1.0e-6f;
		for (int32_t index = 0; index < set.Count; index++)
			highest = std::max(highest, set.Waves[static_cast<size_t>(index)].Amplitude);
		highest = 1.0f / (highest * highest);
		float energy = 0.0f, gathered = 1.0e-20f;
		for (int32_t index = 0; index < set.Count; index++) {
			const Wave &wave = set.Waves[static_cast<size_t>(index)];
			const float amplitude = wave.Amplitude * LeftOf(wave);
			const float square = wave.Amplitude * wave.Amplitude * highest;
			energy += amplitude * amplitude;
			gathered += amplitude * amplitude * square * square * square * square;
		}
		return GATHERED_HIGH * std::sqrt(energy / gathered) * highest * highest;
	}

	bool OverShore(const ShoreView &shore, float x, float z) {
		if (shore.Map == nullptr) return false;
		const float overX = x - shore.Corner.X, overZ = z - shore.Corner.Z;
		if (Within(*shore.Map, overX, overZ)) return true;
		return shore.Share < 1.0f && shore.Last != nullptr &&
			   Within(*shore.Last, overX - shore.LastShift.X, overZ - shore.LastShift.Z);
	}

	ShorePoint
	EvaluateShore(const ShoreView &shore, const WaveSet &set, float restX, float restZ, float below) {
		const Swept swept = Sweep(shore, set, ShallowsOf(set), restX, restZ);
		return Moving(swept, Shape(swept, set), set.Count, below);
	}

	ShorePoint ShoreOver(const ShoreView &shore, const WaveSet &set, const core::Vector3 &place) {
		// Newton's method on two unknowns, as in `CompiledWater::At`. The matrix has no two
		// sides alike here, since the ground turns the waves.
		const Shallows shallows = ShallowsOf(set);
		float restX = place.X, restZ = place.Z, missX = 0.0f, missZ = 0.0f;
		Swept swept;
		for (int step = 0; step < FINDING_STEPS; step++) {
			swept = Sweep(shore, set, shallows, restX, restZ);
			missX = restX + swept.MovedX.Value - place.X;
			missZ = restZ + swept.MovedZ.Value - place.Z;
			if (std::fabs(missX) + std::fabs(missZ) < FOUND) break;
			const float xAlongX = 1.0f + swept.MovedX.X, zAlongZ = 1.0f + swept.MovedZ.Z;
			const float determinant = std::max(xAlongX * zAlongZ - swept.MovedX.Z * swept.MovedZ.X, 0.05f);
			restX -= (zAlongZ * missX - swept.MovedX.Z * missZ) / determinant;
			restZ -= (xAlongX * missZ - swept.MovedZ.X * missX) / determinant;
		}
		Shaped shaped = Shape(swept, set);
		// The surface is as good as flat over what is left of the way.
		const core::Vector3 &normal = shaped.Point.Normal;
		if (std::fabs(missX) + std::fabs(missZ) < FOUND)
			shaped.Point.Offset.Y += (normal.X * missX + normal.Z * missZ) / std::max(normal.Y, 0.2f);
		return Moving(swept, shaped, set.Count, std::max(shaped.Point.Offset.Y - place.Y, 0.0f));
	}
}
