// See `IsleMap.hpp`.
//
// A map is grown in four steps: where the shore runs, which of it is cliff and which land
// is low, how fast the land rises, and then the rain. The rain is the stream power law in
// its steady state: a stream is as steep as the land under it rises, over the root of the
// land it drains (Whipple and Tucker, 1999). Water is sent down, the heights that keep it
// in balance are worked out from the sea upwards as Braun and Willett (2013) do, and that is
// done again on the new land until the valleys stay where they are. It starts on a coarse
// map and goes on on finer ones, so large valleys are found cheaply.
//
// Every machine must come to the same bits, so this file uses `+ - * /`, `floor` and the
// square root alone, works on one thread, and breaks every tie by the number of a corner.
// `CMakeLists.txt` keeps the compiler from fusing its products.

#include "IsleMap.hpp"

#include "GroundNoise.hpp"
#include "RisingQueue.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <utility>

namespace engine::scene {
	namespace {
		using namespace detail;

		// Metres between two corners of a map, and how many lie along a side.
		constexpr double FINEST = 8.0;
		constexpr int32_t FEWEST = 161, MOST = 641;
		// How often the land is rained on at each size of map: a quarter of the corners along
		// a side, half of them, and all.
		constexpr std::array<int, 3> ROUNDS{44, 14, 6};
		// Metres a side of a map is from the middle, for each metre of the radius, and more.
		constexpr double ROOM = 1.45, MARGIN = 420.0;

		// Land that rain falls on, at one size of map.
		struct Ground {
			int32_t Side = 0;
			double Cell = 0.0;
			// By corner: how fast it rises, zero for the sea, how hard its rock is, and 0 to 1
			// whether it is low land.
			std::vector<double> Rise, Hard, Low;
			std::vector<double> Height;
		};

		class Rain {
		  public:
			Rain(const TerrainIsland &numbers, uint64_t seed) : Numbers(numbers), Seed(seed) {}

			void Fall(Ground &land, int rounds) {
				const size_t count = land.Rise.size();
				Rank.assign(count, 0);
				Order.reserve(count);
				for (int round = 0; round < rounds; ++round) {
					Flood(land, uint64_t(round));
					Drain(land);
					Balance(land, round);
					Creep(land);
				}
			}

			// Water on nearly level land runs along the rows of the map, and leaves straight low
			// ridges between. Soil that creeps for long rounds them, and leaves the hills.
			void Settle(Ground &land) {
				std::vector<double> gentle(land.Height.size());
				for (const int32_t corner : Order) {
					const auto at = size_t(corner), row = size_t(land.Side);
					const double along = land.Height[at + 1] - land.Height[at - 1];
					const double across = land.Height[at + row] - land.Height[at - row];
					gentle[at] = 1.0 - Step(0.05, 0.22, Length(along, across) / (2.0 * land.Cell));
				}
				for (int round = 0; round < 24; ++round) {
					Next = land.Height;
					for (const int32_t corner : Order) {
						const auto at = size_t(corner), row = size_t(land.Side);
						if (gentle[at] <= 0.0) continue;
						const double mean =
							0.25 * (Next[at - 1] + Next[at + 1] + Next[at - row] + Next[at + row]);
						land.Height[at] = Mix(Next[at], mean, 0.8 * gentle[at]);
					}
				}
			}

		  private:
			static constexpr std::array<std::array<int32_t, 2>, 8> WAYS{
				{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}
			};
			static constexpr double SLANT = 1.4142135623730951;
			// Metres up for each along that low land comes near and never passes.
			static constexpr double GENTLE = 0.15;

			// Calls `with` for the corners round one, and how many cells away each is. The sea
			// goes all round the map, so no land lies at its side.
			template <class F> static void EachBeside(const Ground &land, int32_t corner, F &&with) {
				for (size_t way = 0; way < WAYS.size(); ++way)
					with(corner + WAYS[way][1] * land.Side + WAYS[way][0], way < 4 ? 1.0 : SLANT, way);
			}

			// From the sea up, lowest first: an order in which water never runs to a later
			// corner, and a way down for each, out of hollows too.
			void Flood(const Ground &land, uint64_t round) {
				const auto count = int32_t(land.Rise.size());
				Order.clear();
				Level.assign(size_t(count), -1.0);
				Down.assign(size_t(count), -1);
				RisingQueue open;
				// Steps of a height, and the bits of the number of a corner.
				constexpr double STEPS = 4096.0;
				constexpr int BITS = 20;
				static_assert(MOST * MOST < 1 << BITS);
				const auto push = [&](int32_t corner) {
					open.Push(uint64_t(Level[size_t(corner)] * STEPS) << BITS | uint64_t(corner));
				};
				for (int32_t corner = 0; corner < count; ++corner) {
					if (land.Rise[size_t(corner)] > 0.0) continue;
					Level[size_t(corner)] = 0.0;
					const int32_t x = corner % land.Side, z = corner / land.Side;
					if (x == 0 || z == 0 || x == land.Side - 1 || z == land.Side - 1) continue;
					bool shore = false;
					EachBeside(land, corner, [&](int32_t beside, double, size_t) {
						shore |= land.Rise[size_t(beside)] > 0.0;
					});
					if (shore) push(corner);
				}
				while (!open.Empty()) {
					const auto corner = int32_t(open.Pop() & ((uint64_t(1) << BITS) - 1));
					if (land.Rise[size_t(corner)] > 0.0) {
						Rank[size_t(corner)] = int32_t(Order.size()) + 1;
						Order.push_back(corner);
					} else
						Rank[size_t(corner)] = 0;
					EachBeside(land, corner, [&](int32_t beside, double, size_t) {
						if (Level[size_t(beside)] >= 0.0) return;
						// Over a hollow the water stands a little higher the further it is from the
						// way out, by uneven steps, or it would run dead straight there.
						const double rough = 1.0 + Part(Hash(Seed + round, beside, corner), 0);
						Level[size_t(beside)] = std::max(
							land.Height[size_t(beside)], Level[size_t(corner)] + 0.002 * land.Cell * rough
						);
						Down[size_t(beside)] = corner;
						push(beside);
					});
				}
			}

			// Sends the water of each corner down the steepest way, and adds up what comes by.
			void Drain(const Ground &land) {
				Area.assign(land.Rise.size(), 0.0);
				const double own = land.Cell * land.Cell;
				for (const int32_t corner : Order) {
					double most = 0.0;
					EachBeside(land, corner, [&](int32_t beside, double cells, size_t way) {
						if (Rank[size_t(beside)] >= Rank[size_t(corner)] || Level[size_t(beside)] < 0.0)
							return;
						// No corner likes its eight ways alike, or valleys would lie along them.
						const double likes = 1.0 + 0.35 * Part(Hash(Seed + 77, corner, int64_t(way)), 20);
						const double steep = (Level[size_t(corner)] - Level[size_t(beside)]) / cells * likes;
						if (steep > most) most = steep, Down[size_t(corner)] = beside;
					});
				}
				for (auto at = Order.rbegin(); at != Order.rend(); ++at) {
					Area[size_t(*at)] += own;
					Area[size_t(Down[size_t(*at)])] += Area[size_t(*at)];
				}
			}

			// The heights at which the streams wear the land down as fast as it rises, and no
			// slope is steeper than loose rock lies.
			void Balance(Ground &land, int round) {
				// The land a hollow has to drain before it holds a stream.
				const double hollow =
					Mix(120.0, 34.0, Numbers.Ruggedness) * Mix(1.15, 0.85, Numbers.Mountains);
				const double steepest =
					Mix(0.4, 0.98, Numbers.Ruggedness) * Mix(0.8, 1.25, Numbers.Mountains);
				const double layer = std::max(double(Numbers.Height) * 0.21, 9.0);
				double top = 0.0;
				Next.assign(land.Height.size(), 0.0);
				for (const int32_t corner : Order) {
					const auto at = size_t(corner), down = size_t(Down[at]);
					const int32_t x = corner % land.Side, z = corner / land.Side;
					const int32_t toX = Down[at] % land.Side, toZ = Down[at] / land.Side;
					const double way = (x != toX && z != toZ ? SLANT : 1.0) * land.Cell;
					double hard = land.Hard[at];
					if (Numbers.Terraces > 0.0f) {
						// Layers of rock that dip a little, a hard one over a soft one.
						const double lies = (Next[down] + 0.05 * (x + 0.6 * z) * land.Cell) / layer +
											3.0 * (land.Hard[at] - 1.0);
						const double part = lies - std::floor(lies);
						const double held = Step(0.5, 0.62, part) * (1.0 - Step(0.88, 1.0, part));
						// Plains show none of it.
						const double shows =
							Numbers.Terraces * (2.0 - Numbers.Terraces) * Step(0.05, 0.3, land.Rise[at]);
						hard *= Mix(1.0, Mix(0.12, 3.0, held), shows);
					}
					double steep = land.Rise[at] * hard * Lift / std::sqrt(Area[at] + hollow * hollow);
					// Where most of the land is low, few hills have to reach the height and all of it
					// rises fast for them. Low land stays gentle all the same.
					steep /= 1.0 + steep * land.Low[at] / GENTLE;
					Next[at] = Next[down] + way * std::min(steep, steepest);
					top = std::max(top, Next[at]);
				}
				// Streams move less with every round.
				const double share = round < 4 ? 1.0 : 0.6;
				const double scale = top > 0.0 ? double(Numbers.Height) / top : 1.0;
				Lift *= std::clamp(scale, 0.5, 2.0);
				for (const int32_t corner : Order) {
					double &height = land.Height[size_t(corner)];
					height = Mix(height, Next[size_t(corner)] * std::min(scale, 2.0), share);
				}
			}

			// Soil creeps down and rounds what is sharp.
			void Creep(Ground &land) {
				const double round = Mix(0.62, 0.1, Numbers.Ruggedness) * Mix(1.0, 0.6, Numbers.Mountains);
				Next = land.Height;
				for (const int32_t corner : Order) {
					double sum = 0.0;
					EachBeside(land, corner, [&](int32_t beside, double cells, size_t) {
						sum += Next[size_t(beside)] * (cells > 1.0 ? 1.0 : 2.0);
					});
					double &height = land.Height[size_t(corner)];
					height = Mix(height, sum / 12.0, round);
				}
			}

			const TerrainIsland &Numbers;
			uint64_t Seed;
			// How fast all of the land rises, so that it comes to its height.
			double Lift = 1.0;
			std::vector<int32_t> Order, Down, Rank;
			std::vector<double> Level, Area, Next;
		};

		// Works out what the rain starts from.
		class Shaper {
		  public:
			Shaper(const TerrainIsland &numbers, uint64_t seed, int32_t side, double cell)
				: Numbers(numbers), Seed(seed), Side(side), Cell(cell), Count(size_t(side) * size_t(side)) {}

			std::vector<double> Inland, Cliff, Low;

			double Along(int32_t corner) const {
				return (corner - 0.5 * (Side - 1)) * Cell;
			}

			// Where the shore runs, and how far from it every corner is.
			void DrawShore() {
				const double radius = Numbers.Radius, coast = Numbers.Coast;
				// Longer one way than the other.
				const Wave turn = WaveOf(0.5 * Part(Hash(Seed, 1, 1), 0));
				const double longer = 1.0 + 0.22 * (0.5 + 0.5 * Part(Hash(Seed, 2, 1), 0)) * (0.4 + coast);
				Inland.resize(Count);
				Each([&](size_t at, double x, double z) {
					const double alongX = (x * turn.Cosine + z * turn.Sine) / longer;
					const double alongZ = (z * turn.Cosine - x * turn.Sine) * longer;
					const double out = Length(alongX, alongZ);
					// Bays and capes, each with smaller ones on it.
					const double bays = Rolling(Seed + 1, x, z, radius * 1.05, 6);
					const double folds = Rolling(Seed + 2, x, z, radius * 0.8, 4);
					const double capes = 0.36 - 1.9 * std::sqrt(folds * folds + 0.002);
					double inland =
						radius - out + radius * (0.08 + 0.95 * coast) * bays + radius * 0.6 * coast * capes;
					// Not off the map.
					inland -= 1.6 * std::max(out - radius * 1.12, 0.0);
					const double box = std::max(std::abs(x), std::abs(z)) / (-Along(0));
					Inland[at] = Mix(inland, radius - Length(x, z), Step(0.84, 0.96, box));
				});
				FillLakes();
				Measure();
			}

			// Which land is low, and where the shore is a cliff.
			void PickKinds() {
				const double radius = Numbers.Radius;
				Low.resize(Count);
				Cliff.resize(Count);
				std::vector<double> land, shore;
				Each([&](size_t at, double x, double z) {
					Low[at] = Rolling(Seed + 3, x, z, radius * 0.95, 3) - 0.35 * Inland[at] / radius;
					if (Inland[at] > 0.0) land.push_back(Low[at]);
				});
				const double lowest = Quantile(land, 1.0 - double(Numbers.Lowland));
				for (double &low : Low)
					low = Numbers.Lowland <= 0.0f ? 0.0 : Step(lowest - 0.12, lowest + 0.12, low);
				Each([&](size_t at, double x, double z) {
					Cliff[at] = Rolling(Seed + 4, x, z, radius * 0.55 + 120.0, 2) - 0.45 * Low[at];
					if (std::abs(Inland[at]) < Cell) shore.push_back(Cliff[at]);
				});
				const double least = Quantile(shore, 1.0 - double(Numbers.Cliffs));
				for (double &cliff : Cliff)
					cliff = Numbers.Cliffs <= 0.0f ? 0.0 : Step(least - 0.07, least + 0.07, cliff);
			}

			// How fast the land rises and how hard it is, by corner.
			void Lift(std::vector<double> &rise, std::vector<double> &hard) const {
				const double radius = Numbers.Radius;
				rise.assign(Count, 0.0);
				hard.assign(Count, 1.0);
				double deepest = Cell;
				for (const double inland : Inland)
					deepest = std::max(deepest, inland);
				// How far out to sea the land went before the waves cut a cliff into it.
				const double cut = std::min(0.13 * radius, 170.0);
				Each([&](size_t at, double x, double z) {
					const double old = Inland[at] + cut * Cliff[at];
					if (!(old > 0.0)) return;
					const double inside = std::clamp(old / deepest, 0.0, 1.0);
					const double hills = 0.5 + 0.5 * Rolling(Seed + 5, x, z, radius * 0.7, 3);
					const double fold = Rolling(Seed + 6, x, z, radius * 1.25, 3);
					const double crest = std::max(1.0 - 2.3 * std::sqrt(fold * fold + 0.001), 0.0);
					const double broad = 0.12 + 1.5 * hills * hills;
					const double steep = 0.1 + 2.0 * crest * crest;
					const double all =
						Mix(broad, steep, Numbers.Mountains) * (0.25 + 0.75 * std::sqrt(inside));
					rise[at] = std::max(all * Mix(1.0, 0.07, Low[at]), 0.004);
					hard[at] = 1.0 + 0.45 * Rolling(Seed + 8, x, z, 420.0, 3);
				});
			}

			// Lets some of the land half way up rise slowly, so that shelves and high meadows lie
			// there with the hills over them.
			//
			// @param height Of a first rain, by corner.
			void Shelve(const std::vector<double> &height, std::vector<double> &rise) const {
				Each([&](size_t at, double x, double z) {
					const double up = height[at] / Numbers.Height;
					const double between = Step(0.2, 0.3, up) * (1.0 - Step(0.52, 0.66, up));
					if (!(between > 0.0) || !(rise[at] > 0.0)) return;
					const double here = Step(-0.1, 0.06, Rolling(Seed + 9, x, z, Numbers.Radius * 0.55, 4));
					rise[at] = std::max(rise[at] * Mix(1.0, 0.05, between * here), 0.004);
				});
			}

		  private:
			template <class F> void Each(F &&with) const {
				for (int32_t z = 0; z < Side; ++z)
					for (int32_t x = 0; x < Side; ++x)
						with(size_t(z) * size_t(Side) + size_t(x), Along(x), Along(z));
			}
			static double Quantile(std::vector<double> &of, double share) {
				if (of.empty()) return 0.0;
				const auto at =
					std::min(size_t(double(of.size()) * std::clamp(share, 0.0, 1.0)), of.size() - 1);
				std::nth_element(of.begin(), of.begin() + ptrdiff_t(at), of.end());
				return of[at];
			}

			// Sea that is not joined to the sea round the island becomes land.
			void FillLakes() {
				std::vector<uint8_t> open(Count);
				std::vector<int32_t> at{0};
				open[0] = 1;
				while (!at.empty()) {
					const int32_t corner = at.back();
					at.pop_back();
					const int32_t x = corner % Side, z = corner / Side;
					const auto go = [&](int32_t toX, int32_t toZ) {
						if (toX < 0 || toZ < 0 || toX >= Side || toZ >= Side) return;
						const int32_t to = toZ * Side + toX;
						if (open[size_t(to)] != 0 || Inland[size_t(to)] > 0.0) return;
						open[size_t(to)] = 1;
						at.push_back(to);
					};
					go(x - 1, z), go(x + 1, z), go(x, z - 1), go(x, z + 1);
				}
				for (size_t corner = 0; corner < Count; ++corner)
					if (open[corner] == 0 && Inland[corner] <= 0.0) Inland[corner] = 0.5 * Cell;
			}

			// Makes metres of what only says on which side of the shore a corner lies: the
			// sweeps of Zhao (2005) from the shore outwards.
			void Measure() {
				constexpr double FAR = 1.0e9;
				std::vector<double> away(Count, FAR);
				const auto side = size_t(Side);
				for (size_t z = 1; z + 1 < side; ++z)
					for (size_t x = 1; x + 1 < side; ++x) {
						const size_t at = z * side + x;
						const double here = Inland[at];
						double least = FAR;
						for (const size_t beside : {at - 1, at + 1, at - side, at + side}) {
							const double there = Inland[beside];
							if ((there > 0.0) == (here > 0.0)) continue;
							least =
								std::min(least, std::abs(here) / std::max(std::abs(here - there), 1.0e-9));
						}
						if (least < FAR) {
							const double x1 = Inland[at + 1] - Inland[at - 1],
										 z1 = Inland[at + side] - Inland[at - side];
							const double steep = 0.5 * Length(x1, z1);
							away[at] = std::min(least, steep > 1.0e-9 ? std::abs(here) / steep : FAR) * Cell;
						}
					}
				const std::vector<double> shore = away;
				const auto visit = [&](size_t x, size_t z) {
					const size_t at = z * side + x;
					if (shore[at] < FAR) return;
					const double a = std::min(x > 0 ? away[at - 1] : FAR, x + 1 < side ? away[at + 1] : FAR);
					const double b =
						std::min(z > 0 ? away[at - side] : FAR, z + 1 < side ? away[at + side] : FAR);
					const double low = std::min(a, b), high = std::max(a, b);
					if (low >= FAR) return;
					const double apart = high - low;
					const double found = apart >= Cell
											 ? low + Cell
											 : 0.5 * (a + b + std::sqrt(2.0 * Cell * Cell - apart * apart));
					away[at] = std::min(away[at], found);
				};
				for (int round = 0; round < 2; ++round)
					for (int way = 0; way < 4; ++way)
						for (size_t up = 0; up < side; ++up)
							for (size_t right = 0; right < side; ++right)
								visit(way % 2 == 0 ? right : side - 1 - right, way < 2 ? up : side - 1 - up);
				for (size_t at = 0; at < Count; ++at)
					Inland[at] = Inland[at] > 0.0 ? away[at] : -away[at];
				// Past the map it goes on as the distance from a circle, and meets that at its sides.
				Each([&](size_t at, double x, double z) {
					const double box = std::max(std::abs(x), std::abs(z)) / (-Along(0));
					Inland[at] = Mix(Inland[at], Numbers.Radius - Length(x, z), Step(0.86, 0.985, box));
				});
			}

			const TerrainIsland &Numbers;
			uint64_t Seed;
			int32_t Side;
			double Cell;
			size_t Count;
		};

		// Every `step`th corner of a map.
		std::vector<double> Thin(const std::vector<double> &of, int32_t side, int32_t step) {
			std::vector<double> out;
			for (int32_t z = 0; z < side; z += step)
				for (int32_t x = 0; x < side; x += step)
					out.push_back(of[size_t(z) * size_t(side) + size_t(x)]);
			return out;
		}

		// A map with twice as many cells along a side.
		std::vector<double> Widen(const std::vector<double> &of, int32_t side) {
			const int32_t wide = side * 2 - 1;
			std::vector<double> out(size_t(wide) * size_t(wide));
			for (int32_t z = 0; z < wide; ++z)
				for (int32_t x = 0; x < wide; ++x) {
					const auto from = [&](int32_t right, int32_t up) {
						return of
							[size_t(z / 2 + (z % 2) * up) * size_t(side) + size_t(x / 2 + (x % 2) * right)];
					};
					out[size_t(z) * size_t(wide) + size_t(x)] =
						0.25 * (from(0, 0) + from(1, 0) + from(0, 1) + from(1, 1));
				}
			return out;
		}
	}

	IsleMap::IsleMap(const TerrainIsland &island)
		: Numbers(island), Seed(Mix(island.Seed + 0x6c1e5b9d3a7f2481ull)) {
		ENGINE_PROFILE_CAT("grow island", core::ProfileCategory::Terrain);
		ENGINE_DELTA("scene.terrain.island.grow");
		Edge = ROOM * Numbers.Radius + MARGIN;
		// One more than a multiple of four, so that a coarser map has the same corners.
		Side = std::clamp(int32_t(std::floor(2.0 * Edge / FINEST / 4.0)) * 4 + 1, FEWEST, MOST);
		Cell = 2.0 * Edge / (Side - 1);
		Shaper shape(Numbers, Seed, Side, Cell);
		shape.DrawShore();
		shape.PickKinds();
		std::vector<double> rise, hard;
		shape.Lift(rise, hard);

		Rain rain(Numbers, Seed + 91);
		Ground land;
		for (size_t size = 0; size < ROUNDS.size(); ++size) {
			const int32_t step = 4 >> size, side = (Side - 1) / step + 1;
			std::vector<double> height = size == 0 ? std::vector<double>(size_t(side) * size_t(side), 0.0)
												   : Widen(land.Height, land.Side);
			land = {
				side,
				Cell * step,
				Thin(rise, Side, step),
				Thin(hard, Side, step),
				Thin(shape.Low, Side, step),
				std::move(height)
			};
			for (size_t at = 0; at < land.Height.size(); ++at)
				if (land.Rise[at] <= 0.0) land.Height[at] = 0.0;
			rain.Fall(land, ROUNDS[size]);
			if (size > 0) continue;
			shape.Shelve(Widen(Widen(land.Height, side), side * 2 - 1), rise);
			land.Rise = Thin(rise, Side, step);
			rain.Fall(land, ROUNDS[size] / 2);
		}
		rain.Settle(land);
		// The rain comes near the height that was asked for, over land the sea has cut away too.
		double top = 0.0;
		for (size_t at = 0; at < land.Height.size(); ++at)
			if (shape.Inland[at] > 10.0 + 0.35 * land.Height[at]) top = std::max(top, land.Height[at]);
		const double scale = top > 0.0 ? std::min(double(Numbers.Height) / top, 1.5) : 1.0;
		Corners.resize(land.Height.size());
		for (size_t at = 0; at < Corners.size(); ++at)
			Corners[at] = {
				float(land.Height[at] * scale),
				float(shape.Inland[at]),
				float(shape.Cliff[at]),
				float(shape.Low[at])
			};
	}

	IsleMap::Place IsleMap::At(double x, double z) const {
		Place out;
		// Past the map the sea goes on from its nearest edge.
		const double end = 0.99 * Edge;
		const double overX = std::max(std::abs(x) - end, 0.0), overZ = std::max(std::abs(z) - end, 0.0);
		x = std::clamp(x, -end, end), z = std::clamp(z, -end, end);
		const double box = std::max(std::abs(x), std::abs(z)) / Edge;
		out.Known = overX + overZ <= 0.0;
		// The lines of the map bend, so that a valley along one is no straight line.
		const double bends = 1.0 - Step(0.8, 0.95, box);
		if (bends > 0.0) {
			const double wide = 21.0 * Cell, sway = 1.9 * Cell * bends;
			const double wider = 47.0 * Cell, more = 8.5 * Cell * bends;
			const double bentX = x + sway * Noise(Seed + 11, x / wide, z / wide) +
								 more * Noise(Seed + 13, x / wider, z / wider);
			const double bentZ = z + sway * Noise(Seed + 12, x / wide, z / wide) +
								 more * Noise(Seed + 14, x / wider, z / wider);
			x = bentX, z = bentZ;
		}
		const double column = (x + Edge) / Cell, row = (z + Edge) / Cell;
		const double lowX = std::clamp(std::floor(column), 1.0, double(Side - 3));
		const double lowZ = std::clamp(std::floor(row), 1.0, double(Side - 3));
		// A cubic B-spline: as smooth as ground is, and its slope is known.
		const auto weights = [](double t, std::array<double, 4> &of, std::array<double, 4> &slope) {
			const double s = 1.0 - t;
			of = {
				s * s * s / 6.0,
				(4.0 - 6.0 * t * t + 3.0 * t * t * t) / 6.0,
				(4.0 - 6.0 * s * s + 3.0 * s * s * s) / 6.0,
				t * t * t / 6.0
			};
			slope = {-0.5 * s * s, 1.5 * t * t - 2.0 * t, 2.0 * s - 1.5 * s * s, 0.5 * t * t};
		};
		std::array<double, 4> acrossX, slopeX, acrossZ, slopeZ;
		weights(column - lowX, acrossX, slopeX);
		weights(row - lowZ, acrossZ, slopeZ);
		const Sample *line = Corners.data() + (size_t(lowZ) - 1) * size_t(Side) + size_t(lowX) - 1;
		for (size_t up = 0; up < 4; ++up, line += Side) {
			double height = 0.0, inland = 0.0, cliff = 0.0, low = 0.0, along = 0.0;
			for (size_t right = 0; right < 4; ++right) {
				const Sample &from = line[right];
				height += from.Height * acrossX[right];
				along += from.Height * slopeX[right];
				inland += from.Inland * acrossX[right];
				cliff += from.Cliff * acrossX[right];
				low += from.Low * acrossX[right];
			}
			out.Height += height * acrossZ[up];
			out.SlopeX += along * acrossZ[up];
			out.SlopeZ += height * slopeZ[up];
			out.Inland += inland * acrossZ[up];
			out.Cliff += cliff * acrossZ[up];
			out.Low += low * acrossZ[up];
		}
		out.SlopeX /= Cell;
		out.SlopeZ /= Cell;
		out.Inland -= Length(overX, overZ);
		return out;
	}

	std::shared_ptr<const IsleMap> IsleMap::Of(TerrainIsland island) {
		// Wherever it lies and however wide its beach is, the map is the same.
		island.Position = {};
		island.Beach = 0.0f;
		struct Row {
			TerrainIsland Island;
			std::weak_ptr<const IsleMap> Map;
		};
		static std::mutex lock;
		static std::vector<Row> grown;
		const auto find = [&]() -> std::shared_ptr<const IsleMap> {
			std::erase_if(grown, [](const Row &row) { return row.Map.expired(); });
			for (const Row &row : grown)
				if (row.Island == island)
					if (auto held = row.Map.lock()) return held;
			return nullptr;
		};
		{
			const std::lock_guard guard(lock);
			if (auto held = find()) return held;
		}
		auto made = std::make_shared<const IsleMap>(island);
		const std::lock_guard guard(lock);
		// Another thread may have been quicker.
		if (auto held = find()) return held;
		grown.push_back({island, made});
		return made;
	}
}
