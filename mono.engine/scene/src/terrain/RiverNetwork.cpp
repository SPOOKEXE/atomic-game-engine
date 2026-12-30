// See `engine/scene/terrain/RiverNetwork.hpp`.
//
// Every machine must come to the same bits, so this file uses `+ - * /` and the square
// root alone, compares heights as whole numbers, and breaks every tie by the number of
// a square. `CMakeLists.txt` keeps the compiler from fusing its products.

#include "RisingQueue.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>

namespace engine::scene {
	namespace {
		// The squares water is filed under, in metres and along one side of the land.
		constexpr double SQUARE = RiverNetwork::SQUARE_METRES;
		constexpr int32_t SIDE = RiverNetwork::SQUARES_ACROSS;
		constexpr size_t SQUARES = size_t(SIDE) * SIDE;
		// Bits of the number of a square rain is gathered in, and of the cost of the way to it.
		constexpr int INDEX_BITS = 21, COST_BITS = 27;
		static_assert(SQUARES <= size_t(1) << INDEX_BITS);

		// Level ground at the edge of a stream, in metres.
		constexpr double FLOOR = double(RiverNetwork::SHORE);

		// What fits the size of a land, in metres. As it stands, one of a hundred kilometres.
		struct Scale {
			// A square that rain is gathered in, how many lie along a side, and where the first
			// one begins, below the world's zero.
			double Square = RiverNetwork::SQUARE_METRES;
			int32_t Side = RiverNetwork::SQUARES_ACROSS;
			double Land = RIVER_LAND;
			// The least square kilometres that make a stream.
			double Catchment = 0.25;
			// A hollow deeper than this keeps its water in a pond. To let it out would take a
			// cut that looks like no valley.
			double DeepestCut = 40.0;
			// Points for each square a stream goes through, so one every 32 metres.
			int Points = 4;
			// The drop between two points that becomes a fall, and the least way between two.
			double Fall = 4.0, FallSpacing = 180.0;
			// How wide a stream is at least, and more for the root of each square kilometre of
			// its land. What share of that a spring has.
			double Width = 0.0, Wider = 1.8, Spring = 0.4;
			// The shortest bend, and how far a point may move into the gully beside it.
			double Bend = 140.0;
			// How steep a stream may run, in metres a metre, and still bend all it can, and how
			// much steeper it is where it runs straight.
			double Bends = 0.015, Straighter = 0.045;
			std::array<double, 3> Settle{32.0, 16.0, 8.0}, Draw{30.0, 15.0, 8.0};
		};
		constexpr double HIGHEST_FALL = 14.0;

		// Islands of a few kilometres have valleys a hundred metres wide.
		Scale ScaleOf(const RiverRecipe &recipe) {
			Scale scale;
			if (recipe.Isles == nullptr) return scale;
			scale = {
				.Square = 32.0,
				.Catchment = 0.02,
				.DeepestCut = 3.8,
				.Points = 2,
				.Fall = 2.4,
				.FallSpacing = 70.0,
				.Width = 1.5,
				.Wider = 2.6,
				.Spring = 0.75,
				.Bend = 52.0,
				.Bends = 0.04,
				.Straighter = 0.12,
				.Settle = {16.0, 8.0, 4.0},
				.Draw = {14.0, 7.0, 4.0}
			};
			// The numbers of the squares have only so many bits.
			while (recipe.Isles->Half() * 2.0 / scale.Square > 1440.0)
				scale.Square *= 2.0;
			const double half = std::floor(recipe.Isles->Half() / scale.Square) + 1.0;
			scale.Side = int32_t(half) * 2;
			scale.Land = half * scale.Square;
			return scale;
		}

		double Length(double x, double z) {
			return std::sqrt(x * x + z * z);
		}
		double Mix(double from, double to, double share) {
			return from + (to - from) * share;
		}
		double Ease(double t) {
			t = std::clamp(t, 0.0, 1.0);
			return t * t * (3.0 - 2.0 * t);
		}
		// How far from the edge of the water the land is changed, for a bed this wide
		// that lies this far under it. `narrow` is that of `NarrowingAt`: where the banks
		// close in, the sides of the valley do too.
		double ReachOf(double half, double cut, double narrow = 1.0) {
			return FLOOR + 1.5 * half + (2.2 - 3.0 * (1.0 - narrow)) * std::max(cut, 0.0);
		}
		// The bank, this far from the edge: up out of the water, then nearly level. From a
		// hand's width where the stream is wide to a step of 0.8 metres where it is narrow.
		double BankOf(double surface, double away, double narrow) {
			const double closed = 1.0 - narrow;
			return surface + (0.12 + 7.0 * closed * closed) * Ease(away / 1.5) + 0.04 * away;
		}
		// How much wider than its water asks for a stream is here, as one is that goes from
		// pools to riffles. The same water is less deep where it is wide.
		double WideningAt(double x, double z) {
			constexpr uint64_t FIELD = 0x706f6f6cull;
			return 1.0 + 0.45 * core::math::noise::Value(FIELD, x / 85.0, z / 85.0);
		}

		// The least the ground is beside a stream, so that a lower one near by does not
		// break its bank and leave the water standing in the air. Over the `spare` metres
		// that the water reaches under the bank it stays that high.
		double LipOf(double surface, double away, double spare) {
			return surface + 0.1 * std::min(away * 2.0, 1.0) - std::max(away - spare - 1.5, 0.0);
		}

		// The squares of the land a rectangle touches.
		template <class F> void EachSquare(double lowX, double lowZ, double highX, double highZ, F &&with) {
			const auto along = [](double at) {
				return std::clamp(int32_t(std::floor((at + RIVER_LAND) / SQUARE)), 0, SIDE - 1);
			};
			for (int32_t z = along(lowZ); z <= along(highZ); ++z)
				for (int32_t x = along(lowX); x <= along(highX); ++x)
					with(size_t(z) * SIDE + x);
		}
	}

	// Makes one network, step by step.
	class RiverGrower {
	  public:
		explicit RiverGrower(const RiverRecipe &recipe)
			: Recipe(recipe), Of(ScaleOf(recipe)), Count(size_t(Of.Side) * size_t(Of.Side)),
			  Step(std::max(1.0 / 16.0, recipe.VerticalExtent / 32768.0)),
			  Least(
				  std::max(
					  int32_t(
						  std::max(double(recipe.Catchment), Of.Catchment) * 1.0e6 / (Of.Square * Of.Square)
					  ),
					  1
				  )
			  ),
			  Heights(Count), Made(std::make_shared<RiverNetwork>()) {}

		// How many squares lie along a side of the land.
		int32_t Rows() const {
			return Of.Side;
		}

		// The heights of the rows of squares from `first` to `last`.
		void Measure(int32_t first, int32_t last) {
			for (int32_t z = first; z < last; ++z)
				for (int32_t x = 0; x < Of.Side; ++x) {
					const double steps = std::floor(LandAt(MiddleOf(x), MiddleOf(z)) / Step);
					Heights[size_t(z) * Of.Side + x] = int32_t(std::clamp(steps, 0.0, 65535.0));
				}
		}

		// Which way the water of every square runs, and the stretches it makes.
		void Route() {
			ENGINE_PROFILE_CAT("route rivers", core::ProfileCategory::Terrain);
			ENGINE_DELTA("scene.terrain.rivers.route");
			KeptIn.assign(Count, 0);
			// A pond in one hollow turns the water of its neighbours, so look again.
			for (int round = 0; round < 8; ++round) {
				Flood();
				if (!KeepPonds()) break;
			}
			Gather();
			Trace();
		}

		size_t Stretches() const {
			return Drafts.size();
		}
		size_t NodeCount() const {
			return Nodes.size();
		}

		// Moves the ends of streams into the gully they are beside.
		void Settle(size_t first, size_t last) {
			for (size_t node = first; node < last; ++node) {
				Node &place = Nodes[node];
				double lowest = LandAt(place.X, place.Z);
				if (Heights[size_t(place.Square)] > 0)
					for (const double way : Of.Settle) {
						double bestX = place.X, bestZ = place.Z;
						for (int turn = 0; turn < 9; ++turn) {
							if (turn == 4) continue;
							const double x = place.X + (turn % 3 - 1) * way,
										 z = place.Z + (turn / 3 - 1) * way;
							const double land = LandAt(x, z);
							if (land < lowest) lowest = land, bestX = x, bestZ = z;
						}
						place.X = bestX, place.Z = bestZ;
					}
				place.Land = lowest;
				if (KeptIn[size_t(place.Square)] != 0) ShapePond(place);
			}
		}

		// The points of some stretches, drawn into the gullies they run beside.
		void Draw(size_t first, size_t last) {
			for (size_t index = first; index < last; ++index)
				DrawOne(Drafts[index]);
		}

		// The heights of the water, the falls and what finds a place's water.
		std::shared_ptr<const RiverNetwork> Finish() {
			ENGINE_PROFILE_CAT("lay rivers", core::ProfileCategory::Terrain);
			Lower();
			Assemble();
			Index();
			return std::move(Made);
		}

	  private:
		// A place where stretches begin or end.
		struct Node {
			int32_t Square = 0;
			double X = 0.0, Z = 0.0;
			// Of the land there, and of the water. In a pond the water's is known first.
			double Land = 0.0;
			RiverPond Pond{};
		};
		struct Spot {
			double X = 0.0, Z = 0.0, Width = 0.0, Land = 0.0, Y = 0.0, Depth = 0.0;
			// The water of the lowest stream that comes in here.
			double Comes = 1.0e9;
			// Whether it is a node, which stays where it is.
			bool Fixed = false;
			// Whether it is the lower end of a fall.
			bool Foot = false;
		};
		static constexpr size_t NO_SPOT = ~size_t(0);
		struct Draft {
			// The squares it goes through, and how many of them are its own: the last ones
			// are the sea's, a pond's or the larger stream's.
			std::vector<int32_t> Way;
			size_t Own = 0;
			std::vector<Spot> Spots;
			// Where each spot is once falls have been put between them.
			std::vector<uint32_t> Places;
			// The larger stream it runs into and which spot of it, or none.
			int32_t Next = -1;
			size_t NextSpot = 0;
			// No point is lower: the level of the pond at the end of it all, or the sea.
			double Lowest = 0.0;
			// The node of that pond, or none.
			int32_t Basin = -1;
			// The spot put in where it comes into the pond or the larger stream, or none.
			size_t Edge = NO_SPOT;
		};

		// Calls `with` for the squares round one, and whether they lie slantwise.
		template <class F> void EachBeside(int32_t square, F &&with) const {
			const int32_t x = square % Of.Side, z = square / Of.Side;
			for (int32_t up = -1; up <= 1; ++up)
				for (int32_t right = -1; right <= 1; ++right) {
					const int32_t atX = x + right, atZ = z + up;
					if ((up == 0 && right == 0) || atX < 0 || atZ < 0 || atX >= Of.Side || atZ >= Of.Side)
						continue;
					with(atZ * Of.Side + atX, up != 0 && right != 0);
				}
		}
		double MiddleOf(int32_t square) const {
			return (square + 0.5) * Of.Square - Of.Land;
		}
		double LandAt(double x, double z) const {
			if (Recipe.Isles != nullptr) return double(Recipe.Isles->HeightAt(x, z));
			return double(std::clamp(Recipe.Height(Recipe.Seed, x, z), -1.0f, 1.0f)) *
				   double(Recipe.VerticalExtent);
		}
		const Node &EndOf(const Draft &draft) const {
			return Nodes[size_t(NodeAt[size_t(draft.Way.back())])];
		}
		bool Ends(int32_t square) const {
			return Heights[size_t(square)] <= 0 || KeptIn[size_t(square)] != 0;
		}

		// From the sea and the ponds upwards, lowest first, so every square's water has
		// a way down that never climbs more than it must. On level ground the way is
		// made of steps of uneven cost, or streams there would run dead straight.
		void Flood() {
			Down.assign(Count, -1);
			Filled = Heights;
			Order.clear();
			std::vector<uint32_t> cost(Count);
			std::vector<uint8_t> seen(Count);
			// No way costs less than the one it goes on from, so what is put in only rises.
			detail::RisingQueue open;
			const auto push = [&](int32_t square) {
				open.Push(
					uint64_t(uint32_t(Filled[size_t(square)])) << (COST_BITS + INDEX_BITS) |
					uint64_t(cost[size_t(square)]) << INDEX_BITS | uint64_t(uint32_t(square))
				);
			};
			for (int32_t square = 0; square < int32_t(Count); ++square) {
				if (!Ends(square)) continue;
				seen[size_t(square)] = 1;
				bool shore = false;
				EachBeside(square, [&](int32_t beside, bool) { shore |= !Ends(beside); });
				if (shore) push(square);
			}
			while (!open.Empty()) {
				const auto square = int32_t(open.Pop() & ((uint64_t(1) << INDEX_BITS) - 1));
				if (Heights[size_t(square)] > 0) Order.push_back(square);
				const int32_t level = Filled[size_t(square)];
				EachBeside(square, [&](int32_t beside, bool slant) {
					if (seen[size_t(beside)] != 0) return;
					seen[size_t(beside)] = 1;
					Down[size_t(beside)] = square;
					const int32_t height = Heights[size_t(beside)];
					Filled[size_t(beside)] = std::max(height, level);
					const uint64_t rough = core::math::noise::Mix(Recipe.Seed + uint64_t(beside)) % 6;
					const uint64_t way =
						height > level ? 0 : cost[size_t(square)] + (slant ? 14 : 10) * (1 + rough);
					cost[size_t(beside)] = uint32_t(std::min(way, (uint64_t(1) << COST_BITS) - 1));
					push(beside);
				});
			}
		}

		// Gives the lowest place of every hollow that is too deep a pond.
		bool KeepPonds() {
			const auto most = int32_t(Of.DeepestCut / Step);
			const auto deep = [&](int32_t square) {
				return Heights[size_t(square)] > 0 && Filled[size_t(square)] - Heights[size_t(square)] > most;
			};
			std::vector<uint8_t> seen(Count);
			std::vector<int32_t> hollow;
			bool any = false;
			for (const int32_t from : Order) {
				if (seen[size_t(from)] != 0 || !deep(from)) continue;
				hollow.assign(1, from);
				seen[size_t(from)] = 1;
				int32_t lowest = from;
				for (size_t at = 0; at < hollow.size(); ++at) {
					const int32_t square = hollow[at];
					const int32_t height = Heights[size_t(square)], least = Heights[size_t(lowest)];
					if (height < least || (height == least && square < lowest)) lowest = square;
					EachBeside(square, [&](int32_t beside, bool) {
						if (seen[size_t(beside)] != 0 || !deep(beside)) return;
						seen[size_t(beside)] = 1;
						hollow.push_back(beside);
					});
				}
				KeptIn[size_t(lowest)] = 1;
				any = true;
			}
			return any;
		}

		// How many squares' rain comes through each one, and which are streams.
		void Gather() {
			Area.assign(Count, 0);
			for (auto at = Order.rbegin(); at != Order.rend(); ++at) {
				++Area[size_t(*at)];
				if (!Ends(*at)) Area[size_t(Down[size_t(*at)])] += Area[size_t(*at)];
			}
		}
		bool Flows(int32_t square) const {
			return !Ends(square) && Area[size_t(square)] >= Least;
		}

		// Follows every stream from its spring down. The larger one goes on where two meet.
		void Trace() {
			// The larger stream into each square, and how many there are.
			std::vector<int32_t> larger(Count, -1);
			std::vector<uint8_t> into(Count);
			for (const int32_t square : Order) {
				if (!Flows(square)) continue;
				const auto down = size_t(Down[size_t(square)]);
				++into[down];
				const int32_t held = larger[down], area = Area[size_t(square)];
				if (held < 0 || area > Area[size_t(held)] || (area == Area[size_t(held)] && square < held))
					larger[down] = square;
			}
			NodeAt.assign(Count, -1);
			const auto node = [&](int32_t square) {
				if (NodeAt[size_t(square)] >= 0) return;
				NodeAt[size_t(square)] = int32_t(Nodes.size());
				Nodes.push_back(
					{.Square = square, .X = MiddleOf(square % Of.Side), .Z = MiddleOf(square / Of.Side)}
				);
			};
			struct End {
				size_t Order;
				Draft Made;
			};
			std::vector<size_t> orderOf(Count);
			for (size_t at = 0; at < Order.size(); ++at)
				orderOf[size_t(Order[at])] = at;
			std::vector<End> ends;
			for (const int32_t spring : Order) {
				if (!Flows(spring) || larger[size_t(spring)] >= 0) continue;
				Draft draft;
				int32_t square = spring;
				node(square);
				for (draft.Way.push_back(square);; draft.Way.push_back(square)) {
					const int32_t down = Down[size_t(square)];
					if (into[size_t(down)] > 1) node(down);
					if (!Flows(down) || larger[size_t(down)] != square) {
						draft.Own = draft.Way.size();
						draft.Way.push_back(square = down);
						break;
					}
					square = down;
				}
				// A mouth goes on into the sea, or its water would end on the beach.
				if (Heights[size_t(square)] <= 0) {
					const int32_t before = draft.Way[draft.Way.size() - 2];
					const int32_t x = square % Of.Side + (square % Of.Side - before % Of.Side);
					const int32_t z = square / Of.Side + (square / Of.Side - before / Of.Side);
					if (x >= 0 && z >= 0 && x < Of.Side && z < Of.Side &&
						Heights[size_t(z) * Of.Side + x] <= 0)
						draft.Way.push_back(square = z * Of.Side + x);
				}
				node(square);
				ends.push_back({orderOf[size_t(draft.Way[draft.Own - 1])], std::move(draft)});
			}
			// The one further up ends first, so before the one it runs into.
			std::ranges::sort(ends, std::greater<>(), &End::Order);
			std::vector<std::pair<int32_t, uint32_t>> ownerOf(Count, {-1, 0});
			for (End &end : ends) {
				for (size_t at = 0; at < end.Made.Own; ++at)
					ownerOf[size_t(end.Made.Way[at])] = {int32_t(Drafts.size()), uint32_t(at)};
				Drafts.push_back(std::move(end.Made));
			}
			for (Draft &draft : Drafts) {
				const auto [next, at] = ownerOf[size_t(draft.Way.back())];
				draft.Next = next;
				draft.NextSpot = size_t(at) * Of.Points;
			}
		}

		// How far a pond goes each way: to where the land rises, at most as wide as the
		// rain it gets can fill.
		void ShapePond(Node &place) const {
			const double land = double(Area[size_t(place.Square)]) * Of.Square * Of.Square * 1.0e-6;
			const double most = std::clamp(16.0 + 9.0 * std::sqrt(land), 18.0, 90.0);
			RiverPond &pond = place.Pond;
			pond.X = float(place.X), pond.Z = float(place.Z);
			pond.Y = float(place.Land + 0.8);
			// Four lines through the middle, an eighth of a turn apart.
			constexpr double SLANT = 0.7071067811865476;
			constexpr double WAYS[4][2] = {{1.0, 0.0}, {SLANT, SLANT}, {0.0, 1.0}, {-SLANT, SLANT}};
			double across[4];
			for (int way = 0; way < 4; ++way) {
				double sum = 0.0;
				for (const double side : {-1.0, 1.0}) {
					double out = 8.0;
					while (out < most &&
						   LandAt(place.X + WAYS[way][0] * out * side, place.Z + WAYS[way][1] * out * side) <
							   double(pond.Y) + 2.5)
						out += 4.0;
					sum += std::min(out, most);
				}
				across[way] = sum * 0.5;
			}
			int longest = 0;
			for (int way = 1; way < 4; ++way)
				if (across[way] > across[longest]) longest = way;
			pond.HalfX = float(across[longest]);
			pond.HalfZ = float(std::max(across[(longest + 2) % 4], across[longest] * 0.45));
			pond.TurnX = float(WAYS[longest][0]), pond.TurnZ = float(WAYS[longest][1]);
			pond.Depth = float(1.0 + 0.06 * double(pond.HalfZ));
		}

		// Sets the points of a stream to one side and the other where the land is level. Steep
		// land has gullies to follow. A plain has none, and a stream would cross it like a
		// canal.
		void Wander(Draft &draft) const {
			constexpr uint64_t FIELD = 0x6d65616e646572ull;
			std::vector<Spot> &spots = draft.Spots;
			const std::vector<Spot> old = spots;
			// Points since one that stays where it is, and to the next one.
			std::vector<double> loose(spots.size(), 0.0);
			for (size_t at = 1; at + 1 < spots.size(); ++at)
				loose[at] = spots[at].Fixed ? 0.0 : loose[at - 1] + 1.0;
			for (size_t at = spots.size() - 1; at-- > 1;)
				loose[at] = std::min(loose[at], loose[at + 1] + 1.0);
			// Bends come every 7 to 12 widths of a stream: Leopold and Wolman, "River channel
			// patterns", USGS Professional Paper 282-B. Shorter ones than the points can
			// follow are left out.
			double bends = 0.0;
			for (size_t at = 1; at + 1 < spots.size(); ++at) {
				const double wave = std::max(11.0 * old[at].Width, Of.Bend);
				bends += Length(old[at].X - old[at - 1].X, old[at].Z - old[at - 1].Z) / wave;
				if (loose[at] == 0.0) continue;
				const Spot &before = old[at - 1], &next = old[at + 1];
				const double alongX = next.X - before.X, alongZ = next.Z - before.Z;
				const double length = std::max(Length(alongX, alongZ), 1.0e-3);
				const double steep = std::abs(LandAt(before.X, before.Z) - LandAt(next.X, next.Z)) / length;
				const double level = 1.0 - Ease((steep - Of.Bends) / Of.Straighter);
				if (level <= 0.0) continue;
				// Two to a wave, one to each side.
				const double swing = core::math::noise::Value(FIELD, bends * 2.0, double(draft.Way.front()));
				double aside = std::min(0.25 * wave, 45.0) * swing * level * Ease(loose[at] / 3.0);
				// Not up the side of a valley, which it would have to cut through.
				const double land = LandAt(old[at].X, old[at].Z);
				for (int half = 0; half < 3; ++half, aside *= 0.5) {
					const double x = old[at].X - alongZ / length * aside;
					const double z = old[at].Z + alongX / length * aside;
					if (LandAt(x, z) > land + 1.5) continue;
					spots[at].X = x, spots[at].Z = z;
					break;
				}
			}
		}

		void DrawOne(Draft &draft) const {
			// The middles of the squares, made round between the nodes.
			std::vector<Spot> corners(draft.Way.size());
			for (size_t at = 0; at < corners.size(); ++at) {
				const int32_t square = draft.Way[at], node = NodeAt[size_t(square)];
				// What is carried away is what came out of the last square of its own.
				const double land = double(Area[size_t(draft.Way[std::min(at, draft.Own - 1)])]) * Of.Square *
									Of.Square * 1.0e-6;
				corners[at].X = node >= 0 ? Nodes[size_t(node)].X : MiddleOf(square % Of.Side);
				corners[at].Z = node >= 0 ? Nodes[size_t(node)].Z : MiddleOf(square / Of.Side);
				corners[at].Width = std::min(Of.Width + Of.Wider * std::sqrt(land), 60.0);
				corners[at].Fixed = node >= 0;
			}
			std::vector<Spot> old;
			for (int pass = 0; pass < 4; ++pass) {
				old = corners;
				for (size_t at = 1; at + 1 < corners.size(); ++at) {
					if (corners[at].Fixed) continue;
					corners[at].X = 0.25 * old[at - 1].X + 0.5 * old[at].X + 0.25 * old[at + 1].X;
					corners[at].Z = 0.25 * old[at - 1].Z + 0.5 * old[at].Z + 0.25 * old[at + 1].Z;
				}
			}

			std::vector<Spot> &spots = draft.Spots;
			for (size_t at = 0; at + 1 < corners.size(); ++at) {
				const Spot &before = corners[at == 0 ? 0 : at - 1], &here = corners[at];
				const Spot &next = corners[at + 1], &after = corners[std::min(at + 2, corners.size() - 1)];
				const auto along = [](double a, double b, double c, double d, double t) {
					return 0.5 * (2.0 * b + (c - a) * t + (2.0 * a - 5.0 * b + 4.0 * c - d) * t * t +
								  (3.0 * b - a - 3.0 * c + d) * t * t * t);
				};
				for (int part = 0; part < Of.Points; ++part) {
					const double t = double(part) / Of.Points;
					spots.push_back(
						{.X = along(before.X, here.X, next.X, after.X, t),
						 .Z = along(before.Z, here.Z, next.Z, after.Z, t),
						 .Width = Mix(here.Width, next.Width, t),
						 .Fixed = part == 0 && here.Fixed}
					);
				}
			}
			spots.push_back(corners.back());
			// A spring starts as a trickle.
			for (size_t at = 0; at < std::min<size_t>(spots.size() - 1, 6); ++at)
				spots[at].Width *= std::min(Of.Spring + 0.1 * double(at), 1.0);

			for (const double way : Of.Draw) {
				old = spots;
				for (size_t at = 1; at + 1 < spots.size(); ++at) {
					if (spots[at].Fixed) continue;
					const double alongX = spots[at + 1].X - spots[at - 1].X;
					const double alongZ = spots[at + 1].Z - spots[at - 1].Z;
					const double length = std::max(Length(alongX, alongZ), 1.0e-3);
					double lowest = 1.0e9;
					for (const double side : {0.0, -1.0, 1.0}) {
						const double x = spots[at].X - alongZ / length * side * way;
						const double z = spots[at].Z + alongX / length * side * way;
						const double land = LandAt(x, z) + (side != 0.0 ? 0.02 * way : 0.0);
						if (land < lowest) lowest = land, old[at].X = x, old[at].Z = z;
					}
				}
				for (size_t at = 1; at + 1 < spots.size(); ++at) {
					if (spots[at].Fixed) continue;
					spots[at].X = 0.2 * old[at - 1].X + 0.6 * old[at].X + 0.2 * old[at + 1].X;
					spots[at].Z = 0.2 * old[at - 1].Z + 0.6 * old[at].Z + 0.2 * old[at + 1].Z;
				}
			}

			Wander(draft);

			// The lowest land across the stream, for the water may not stand over it.
			for (size_t at = 0; at < spots.size(); ++at) {
				Spot &spot = spots[at];
				const Spot &before = spots[at == 0 ? 0 : at - 1],
						   &next = spots[std::min(at + 1, spots.size() - 1)];
				const double alongX = next.X - before.X, alongZ = next.Z - before.Z;
				const double length = std::max(Length(alongX, alongZ), 1.0e-3);
				const double root = std::sqrt(spot.Width), wider = WideningAt(spot.X, spot.Z);
				spot.Width *= wider;
				spot.Depth = 0.22 * root * std::sqrt(std::sqrt(root)) / std::sqrt(wider);
				const double out = spot.Width * 0.5 + 2.0;
				spot.Land = LandAt(spot.X, spot.Z);
				for (const double side : {-1.0, 1.0})
					spot.Land = std::min(
						spot.Land,
						LandAt(spot.X - alongZ / length * out * side, spot.Z + alongX / length * out * side) +
							0.3
					);
			}
		}

		// Sets the water of every point: under the land, and never above the point
		// before.
		void Lower() {
			for (size_t at = Drafts.size(); at-- > 0;) {
				Draft &draft = Drafts[at];
				if (draft.Next >= 0) {
					draft.Lowest = Drafts[size_t(draft.Next)].Lowest;
					draft.Basin = Drafts[size_t(draft.Next)].Basin;
				} else if (KeptIn[size_t(draft.Way.back())] != 0) {
					draft.Lowest = double(EndOf(draft).Pond.Y);
					draft.Basin = NodeAt[size_t(draft.Way.back())];
				}
			}
			const auto bedded = [](const Draft &draft, const Spot &spot) {
				return std::max(spot.Land - 0.4 - 0.3 * spot.Depth, draft.Lowest);
			};
			// Whatever runs into a stream comes before it, so the water at a junction is as
			// low as the lowest that comes there.
			for (Draft &draft : Drafts) {
				double level = 1.0e9;
				for (Spot &spot : draft.Spots)
					spot.Y = level = std::min({level, spot.Comes, bedded(draft, spot)});
				if (draft.Next < 0) continue;
				double &comes = Drafts[size_t(draft.Next)].Spots[draft.NextSpot].Comes;
				comes = std::min(comes, level);
			}
			// The larger one first, for a stream ends at the height that one has in the end.
			for (size_t at = Drafts.size(); at-- > 0;) {
				Draft &draft = Drafts[at];
				draft.Spots.back().Y = draft.Lowest;
				if (draft.Next >= 0) {
					const Draft &larger = Drafts[size_t(draft.Next)];
					draft.Spots.back().Y = larger.Spots[larger.Places[draft.NextSpot]].Y;
				}
				Join(draft);
				BreakFalls(draft);
			}
		}

		// The height of the water a stream runs into, where that covers a place.
		std::optional<double> Covered(const Draft &draft, double x, double z) const {
			if (draft.Basin >= 0) {
				const RiverPond &pond = Nodes[size_t(draft.Basin)].Pond;
				const double offX = x - pond.X, offZ = z - pond.Z;
				if (Length(
						(offX * pond.TurnX + offZ * pond.TurnZ) / pond.HalfX,
						(offZ * pond.TurnX - offX * pond.TurnZ) / pond.HalfZ
					) < 1.0)
					return double(pond.Y);
			}
			if (draft.Next < 0) return std::nullopt;
			const Draft &larger = Drafts[size_t(draft.Next)];
			const size_t middle = larger.Places[draft.NextSpot], around = 8;
			std::optional<double> found;
			double nearest = 1.0e18;
			for (size_t at = middle - std::min(middle, around);
				 at < std::min(middle + around, larger.Spots.size() - 1);
				 ++at) {
				const Spot &from = larger.Spots[at], &to = larger.Spots[at + 1];
				const double alongX = to.X - from.X, alongZ = to.Z - from.Z;
				const double share = std::clamp(
					((x - from.X) * alongX + (z - from.Z) * alongZ) /
						std::max(alongX * alongX + alongZ * alongZ, 1.0e-6),
					0.0,
					1.0
				);
				const double away = Length(x - from.X - alongX * share, z - from.Z - alongZ * share);
				if (away >= nearest || away >= 0.5 * Mix(from.Width, to.Width, share)) continue;
				nearest = away;
				found = Mix(from.Y, to.Y, share);
			}
			return found;
		}

		// Gives the end of a stream the height of the water it comes into, from the edge
		// of that water on. It would stand over it otherwise.
		void Join(Draft &draft) const {
			std::vector<Spot> &spots = draft.Spots;
			const double end = spots.back().Y;
			size_t first = spots.size() - 1;
			while (first > 0 && Covered(draft, spots[first - 1].X, spots[first - 1].Z))
				--first;
			if (first > 0) {
				const Spot &here = spots[first - 1], &next = spots[first];
				double dry = 0.0, wet = 1.0;
				for (int round = 0; round < 12; ++round) {
					const double share = 0.5 * (dry + wet);
					const bool in =
						Covered(draft, Mix(here.X, next.X, share), Mix(here.Z, next.Z, share)).has_value();
					(in ? wet : dry) = share;
				}
				const double way = Length(next.X - here.X, next.Z - here.Z);
				// Two points in one place would leave no way from one to the other.
				if (wet * way > 1.0 && (1.0 - wet) * way > 1.0) {
					Spot edge = here;
					edge.X = Mix(here.X, next.X, wet), edge.Z = Mix(here.Z, next.Z, wet);
					edge.Width = Mix(here.Width, next.Width, wet);
					edge.Depth = Mix(here.Depth, next.Depth, wet);
					edge.Land = Mix(here.Land, next.Land, wet);
					edge.Fixed = false;
					spots.insert(spots.begin() + ptrdiff_t(first), edge);
					draft.Edge = first;
				}
			}
			for (size_t at = first; at + 1 < spots.size(); ++at) {
				const double before = at > 0 ? spots[at - 1].Y : spots[at].Y;
				const double cover = Covered(draft, spots[at].X, spots[at].Z).value_or(end);
				spots[at].Y = std::clamp(std::min(cover, spots[at].Y), end, std::max(before, end));
			}
		}

		// Where a stream drops fast it goes over an edge, and on level to the next point.
		void BreakFalls(Draft &draft) const {
			std::vector<Spot> out;
			double since = Of.FallSpacing * 0.5;
			for (size_t at = 0; at < draft.Spots.size(); ++at) {
				if (at != draft.Edge) draft.Places.push_back(uint32_t(out.size()));
				out.push_back(draft.Spots[at]);
				if (at + 1 == draft.Spots.size()) break;
				const Spot &here = draft.Spots[at], &next = draft.Spots[at + 1];
				const double way = Length(next.X - here.X, next.Z - here.Z), drop = here.Y - next.Y;
				since += way;
				if (drop < Of.Fall || since < Of.FallSpacing || way < 12.0 || here.Width < 1.2) continue;
				since = 0.0;
				const double share = 1.5 / way, fall = std::min(drop - 0.2, HIGHEST_FALL);
				Spot foot = here;
				foot.X = Mix(here.X, next.X, share), foot.Z = Mix(here.Z, next.Z, share);
				foot.Y = here.Y - fall;
				foot.Land = Mix(here.Land, next.Land, share);
				foot.Depth = here.Depth + 0.5 + 0.1 * fall;
				// Falling water digs a pool that is wider than the stream.
				foot.Width = here.Width * 1.4;
				foot.Foot = true;
				out.push_back(foot);
			}
			draft.Spots = std::move(out);
		}

		void Assemble() {
			RiverNetwork &made = *Made;
			std::vector<uint8_t> laid(Nodes.size());
			for (const Draft &draft : Drafts) {
				const uint32_t first = uint32_t(made.Line.size()), stretch = uint32_t(made.Runs.size());
				const auto count = uint32_t(draft.Spots.size());
				made.Runs.push_back({.First = first, .Count = count});
				// The valley under a fall opens downstream. It would end in a straight wall
				// across the stream otherwise, as wide as the fall is high.
				const auto cut = [](const Spot &spot) {
					return float(std::max(spot.Land - spot.Y, 0.0) * (spot.Foot ? 0.3 : 1.0));
				};
				for (uint32_t at = 0; at < count; ++at) {
					const Spot &spot = draft.Spots[at], &next = draft.Spots[std::min(at + 1, count - 1)];
					const double way = std::max(Length(next.X - spot.X, next.Z - spot.Z), 1.0);
					const double steep = std::max(spot.Y - next.Y, 0.0) / way;
					// Streams on steep ground hold themselves near the speed of their own waves:
					// Grant 1997, "Critical flow constrains flow hydraulics in mobile-bed streams".
					const double fastest = std::sqrt(9.81 * spot.Depth);
					made.Line.push_back(
						{float(spot.X),
						 float(spot.Y),
						 float(spot.Z),
						 float(spot.Width),
						 float(spot.Depth),
						 float(std::min(0.4 + 5.0 * std::sqrt(steep), fastest))}
					);
					made.Curves.push_back({.Cut = cut(spot), .NextCut = cut(next), .Stretch = stretch});
				}
				for (uint32_t at = 0; at + 1 < count; ++at)
					Bend(made, first, count, at);
				uint8_t &held = laid[size_t(NodeAt[size_t(draft.Way.back())])];
				if (draft.Next < 0 && KeptIn[size_t(draft.Way.back())] != 0 && held == 0) {
					held = 1;
					made.Still.push_back(EndOf(draft).Pond);
					made.StillCuts.push_back(2.5f);
				}
			}
			for (size_t at = 0; at < Drafts.size(); ++at)
				if (const Draft &draft = Drafts[at]; draft.Next >= 0)
					made.Runs[at].Into = made.Runs[size_t(draft.Next)].First +
										 Drafts[size_t(draft.Next)].Places[draft.NextSpot];
			uint64_t hash = 0x9e3779b97f4a7c15ull;
			const auto add = [&](uint32_t bits) { hash = core::math::noise::Mix(hash ^ bits); };
			for (const RiverPoint &point : made.Line)
				for (const float value : {point.X, point.Y, point.Z, point.Width, point.Depth, point.Speed})
					add(std::bit_cast<uint32_t>(value));
			for (const RiverStretch &run : made.Runs)
				add(run.First), add(run.Count), add(run.Into);
			for (const RiverPond &pond : made.Still)
				for (const float value :
					 {pond.X, pond.Y, pond.Z, pond.HalfX, pond.HalfZ, pond.TurnX, pond.TurnZ, pond.Depth})
					add(std::bit_cast<uint32_t>(value));
			made.Hash = hash;
		}

		// The curve of `core::CatmullRomPoint`, whose knots are the roots of the ways
		// between the points, written out in powers of the share.
		static void Bend(RiverNetwork &made, uint32_t first, uint32_t count, uint32_t at) {
			const auto place = [&](int64_t index) {
				const auto point = [&](int64_t of) {
					const RiverPoint &found = made.Line[first + size_t(of)];
					return std::array<double, 2>{found.X, found.Z};
				};
				if (index >= 0 && index < int64_t(count)) return point(index);
				const auto end = point(index < 0 ? 0 : count - 1), next = point(index < 0 ? 1 : count - 2);
				return std::array<double, 2>{2.0 * end[0] - next[0], 2.0 * end[1] - next[1]};
			};
			const std::array<std::array<double, 2>, 4> four{
				place(int64_t(at) - 1), place(at), place(int64_t(at) + 1), place(int64_t(at) + 2)
			};
			const auto knot = [&](int from) {
				return std::max(
					std::sqrt(Length(four[from + 1][0] - four[from][0], four[from + 1][1] - four[from][1])),
					1.0e-4
				);
			};
			const double before = knot(0), here = knot(1), after = knot(2);
			RiverNetwork::Curve &curve = made.Curves[first + at];
			for (int axis = 0; axis < 2; ++axis) {
				const double a = four[1][axis] - four[0][axis], b = four[2][axis] - four[1][axis];
				const double c = four[3][axis] - four[2][axis];
				const double out = here * (a / before - (a + b) / (before + here) + b / here);
				const double in = here * (b / here - (b + c) / (here + after) + c / after);
				(axis == 0
					 ? curve.X
					 : curve.Z) = {float(out), float(3.0 * b - 2.0 * out - in), float(out + in - 2.0 * b)};
			}
			const double alongX = four[2][0] - four[1][0], alongZ = four[2][1] - four[1][1];
			const double length = std::max(Length(alongX, alongZ), 1.0e-3);
			double bulge = 0.0;
			for (int part = 1; part < 8; ++part) {
				const double t = part / 8.0;
				const double x = t * (curve.X[0] + t * (curve.X[1] + t * curve.X[2]));
				const double z = t * (curve.Z[0] + t * (curve.Z[1] + t * curve.Z[2]));
				bulge = std::max(bulge, std::abs(x * alongZ - z * alongX) / length);
			}
			curve.Bulge = float(bulge * 1.1 + 0.05);
		}

		// Files every curve and pond under the squares it changes.
		void Index() {
			RiverNetwork &made = *Made;
			std::vector<std::pair<uint32_t, uint32_t>> found;
			for (const RiverStretch &run : made.Runs)
				for (uint32_t at = run.First; at + 1 < run.First + run.Count; ++at) {
					const RiverPoint &from = made.Line[at], &to = made.Line[at + 1];
					const RiverNetwork::Curve &curve = made.Curves[at];
					const double half = 0.5 * std::max(from.Width, to.Width);
					const double reach =
						half + ReachOf(half, std::max(curve.Cut, curve.NextCut)) + curve.Bulge + 1.0;
					EachSquare(
						std::min(from.X, to.X) - reach,
						std::min(from.Z, to.Z) - reach,
						std::max(from.X, to.X) + reach,
						std::max(from.Z, to.Z) + reach,
						[&](size_t square) { found.push_back({uint32_t(square), at}); }
					);
				}
			for (uint32_t at = 0; at < made.Still.size(); ++at) {
				const RiverPond &pond = made.Still[at];
				const double reach =
					std::max(pond.HalfX, pond.HalfZ) + ReachOf(pond.HalfZ * 0.5, made.StillCuts[at]) + 1.0;
				EachSquare(
					pond.X - reach, pond.Z - reach, pond.X + reach, pond.Z + reach, [&](size_t square) {
						found.push_back({uint32_t(square), uint32_t(made.Line.size()) + at});
					}
				);
			}
			std::ranges::sort(found);
			made.SquareStart.assign(SQUARES + 1, 0);
			for (const auto &[square, item] : found)
				++made.SquareStart[square + 1], made.SquareItems.push_back(item);
			for (size_t at = 0; at < SQUARES; ++at)
				made.SquareStart[at + 1] += made.SquareStart[at];
		}

		RiverRecipe Recipe;
		Scale Of;
		// How many squares there are.
		size_t Count;
		// Metres of one step of `Heights`, and the squares of land that make a stream.
		double Step;
		int32_t Least;
		// By square: the land, the same with hollows filled, where its water goes, the
		// squares it drains, and whether it holds a pond.
		std::vector<int32_t> Heights, Filled, Down, Area;
		std::vector<uint8_t> KeptIn;
		// The squares of the land, those downstream first.
		std::vector<int32_t> Order;
		// Where streams begin, meet and end, and by square which one is there.
		std::vector<Node> Nodes;
		std::vector<int32_t> NodeAt;
		// Each before the one it runs into.
		std::vector<Draft> Drafts;
		std::shared_ptr<RiverNetwork> Made;
	};

	double RiverNetwork::NarrowingAt(double x, double z) {
		constexpr uint64_t FIELD = 0x7269766572ull;
		const double bays = core::math::noise::Value(FIELD, x / 22.0, z / 22.0);
		const double nooks = core::math::noise::Value(FIELD, x / 6.0, z / 6.0, 1);
		return 0.84 + 0.1 * bays + 0.06 * nooks;
	}

	bool RiverNetwork::Nearest(uint32_t point, double x, double z, double narrow, Near &out) const {
		const RiverPoint &from = Line[point], &to = Line[point + 1];
		const Curve &curve = Curves[point];
		x -= from.X, z -= from.Z;
		const double alongX = double(to.X) - from.X, alongZ = double(to.Z) - from.Z;
		const double square = std::max(alongX * alongX + alongZ * alongZ, 1.0e-6);
		double t = std::clamp((x * alongX + z * alongZ) / square, 0.0, 1.0);
		const double half = 0.5 * std::max(from.Width, to.Width);
		const double most = half + ReachOf(half, std::max(curve.Cut, curve.NextCut)) + curve.Bulge;
		const double offX = x - alongX * t, offZ = z - alongZ * t;
		if (offX * offX + offZ * offZ > most * most) return false;
		const auto at = [&](double share, double &toX, double &toZ) {
			toX = x - share * (curve.X[0] + share * (curve.X[1] + share * curve.X[2]));
			toZ = z - share * (curve.Z[0] + share * (curve.Z[1] + share * curve.Z[2]));
		};
		double toX, toZ;
		for (int step = 0; step < 3; ++step) {
			at(t, toX, toZ);
			const double wayX = curve.X[0] + t * (2.0 * curve.X[1] + t * 3.0 * curve.X[2]);
			const double wayZ = curve.Z[0] + t * (2.0 * curve.Z[1] + t * 3.0 * curve.Z[2]);
			t = std::clamp(
				t + (toX * wayX + toZ * wayZ) / std::max(wayX * wayX + wayZ * wayZ, 1.0e-6), 0.0, 1.0
			);
		}
		at(t, toX, toZ);
		out.Half = 0.5 * Mix(from.Width, to.Width, t) * narrow;
		out.Spare = out.Half * (1.0 / narrow - 1.0);
		out.Narrow = narrow;
		out.Surface = Mix(from.Y, to.Y, t);
		out.Cut = Mix(curve.Cut, curve.NextCut, t);
		const double away = Length(toX, toZ), side = away / std::max(out.Half, 1.0e-3);
		out.Away = away - out.Half;
		out.Bed = out.Surface - Mix(from.Depth, to.Depth, t) * (1.0 - side * side);
		out.Point = point;
		out.Along = t;
		return true;
	}

	// Calls `with` with the nearest place of every stretch and pond that is near.
	template <class F> void RiverNetwork::EachNear(double x, double z, F &&with) const {
		const double atX = std::floor((x + RIVER_LAND) / SQUARE), atZ = std::floor((z + RIVER_LAND) / SQUARE);
		// Asked this way round so that no number is a place that is none.
		if (!(atX >= 0.0 && atZ >= 0.0 && atX < SIDE && atZ < SIDE)) return;
		const size_t square = size_t(atZ) * SIDE + size_t(atX);
		const uint32_t end = SquareStart[square + 1];
		if (SquareStart[square] == end) return;
		const double narrow = NarrowingAt(x, z);
		for (uint32_t item = SquareStart[square]; item < end;) {
			const uint32_t first = SquareItems[item];
			if (first >= Line.size()) {
				const RiverPond &pond = Still[first - Line.size()];
				const double offX = x - pond.X, offZ = z - pond.Z;
				const double alongX = offX * pond.TurnX + offZ * pond.TurnZ;
				const double alongZ = offZ * pond.TurnX - offX * pond.TurnZ;
				const double round = Length(alongX / pond.HalfX, alongZ / pond.HalfZ) / narrow;
				Near near{};
				near.Away = round > 1.0e-6 ? Length(offX, offZ) * (1.0 - 1.0 / round) : -double(pond.HalfZ);
				near.Spare = round > 1.0e-6 ? Length(offX, offZ) / round * (1.0 / narrow - 1.0) : 0.0;
				near.Narrow = narrow;
				near.Surface = pond.Y;
				near.Bed = pond.Y - pond.Depth * (1.0 - round * round);
				near.Cut = StillCuts[first - Line.size()];
				near.Half = pond.HalfZ * 0.5;
				near.Point = NO_POINT;
				with(near);
				++item;
				continue;
			}
			// Of a stretch the nearest curve alone: its neighbours say nearly the same,
			// and to join them shows as ribs down the banks.
			const uint32_t stretch = Curves[first].Stretch;
			Near best{};
			bool any = false;
			for (; item < end && SquareItems[item] < Line.size() &&
				   Curves[SquareItems[item]].Stretch == stretch;
				 ++item) {
				Near near;
				if (!Nearest(SquareItems[item], x, z, narrow, near) || (any && near.Away >= best.Away))
					continue;
				best = near;
				any = true;
			}
			if (any) with(best);
		}
	}

	float RiverNetwork::Carve(double x, double z, float height) const {
		bool wet = false;
		double bed = 0.0, bank = 0.0, weights = 0.0, stays = 1.0, lip = -1.0e9;
		EachNear(x, z, [&](const Near &near) {
			if (near.Away < 0.0) {
				bed = wet ? std::min(bed, near.Bed) : near.Bed;
				wet = true;
				return;
			}
			const double reach = ReachOf(near.Half, near.Cut, near.Narrow);
			if (near.Away >= reach) return;
			const double changed = 1.0 - Ease((near.Away - 1.5) / (reach - 1.5));
			const double weight = changed / (near.Away + 0.2);
			lip = std::max(lip, LipOf(near.Surface, near.Away, near.Spare));
			bank += BankOf(near.Surface, near.Away, near.Narrow) * weight;
			weights += weight;
			stays = std::min(stays, 1.0 - changed);
		});
		if (wet) return float(bed);
		if (weights <= 0.0) return height;
		return float(std::max(Mix(bank / weights, double(height), stays), lip));
	}

	bool RiverNetwork::FallsAt(uint32_t point, double along) const {
		// Metres before the lip and past the foot that go with the fall.
		constexpr double BESIDE = 3.0;
		const uint32_t stretch = Curves[point].Stretch;
		const auto way = [&](uint32_t from) {
			return Length(double(Line[from + 1].X) - Line[from].X, double(Line[from + 1].Z) - Line[from].Z);
		};
		const auto drops = [&](uint32_t from) {
			return from + 1 < Line.size() && Curves[from + 1].Stretch == stretch &&
				   double(Line[from].Y) - Line[from + 1].Y > way(from);
		};
		if (drops(point)) return true;
		const double length = way(point);
		return ((1.0 - along) * length < BESIDE && drops(point + 1)) ||
			   (along * length < BESIDE && point > 0 && Curves[point - 1].Stretch == stretch &&
				drops(point - 1));
	}

	bool RiverNetwork::ShoreAt(double x, double z, RiverShore &out) const {
		bool any = false;
		uint32_t point = NO_POINT;
		double along = 0.0;
		EachNear(x, z, [&](const Near &near) {
			if (any && near.Away >= double(out.Away)) return;
			out = {float(near.Away), float(near.Surface)};
			point = near.Point;
			along = near.Along;
			any = true;
		});
		if (point != NO_POINT) out.Falls = FallsAt(point, along);
		return any;
	}

	size_t RiverNetwork::Bytes() const {
		const auto of = [](const auto &rows) { return rows.capacity() * sizeof(rows[0]); };
		return of(Line) + of(Curves) + of(Runs) + of(Still) + of(StillCuts) + of(SquareStart) +
			   of(SquareItems);
	}

	parallel::Task<std::shared_ptr<const RiverNetwork>>
	GrowRivers(parallel::TaskScope &scope, RiverRecipe recipe) {
		if ((recipe.Height == nullptr && recipe.Isles == nullptr) || !(recipe.Catchment > 0.0f) ||
			!(recipe.VerticalExtent > 0.0f))
			co_return nullptr;
		const auto grower = std::make_shared<RiverGrower>(recipe);
		// Runs a step over many things as tasks of a few each.
		const auto share = [&scope](std::string_view name, size_t count, size_t each, auto step) {
			std::vector<parallel::Arrival<>> parts;
			for (size_t first = 0; first < count; first += each)
				parts.push_back(scope.Start(name, [step, first, last = std::min(first + each, count)] {
					step(first, last);
				}));
			return parallel::WhenAll(std::move(parts));
		};
		co_await share("rivers.measure", size_t(grower->Rows()), 8, [grower](size_t first, size_t last) {
			grower->Measure(int32_t(first), int32_t(last));
		});
		grower->Route();
		co_await share("rivers.settle", grower->NodeCount(), 64, [grower](size_t first, size_t last) {
			grower->Settle(first, last);
		});
		co_await share("rivers.draw", grower->Stretches(), 32, [grower](size_t first, size_t last) {
			grower->Draw(first, last);
		});
		co_return grower->Finish();
	}
}
