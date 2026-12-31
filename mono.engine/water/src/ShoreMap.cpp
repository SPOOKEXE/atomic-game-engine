// Compiled without fused multiply-adds, see CMakeLists.txt. Use + - * / and
// `std::sqrt` here and nothing else that rounds: `std::sin`, `std::exp` and the
// like differ between the maths libraries of two machines.

#include <engine/water/ShoreMap.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <utility>

namespace engine::water {
	namespace {
		constexpr float GRAVITY = 9.81f;
		constexpr double PI = 3.14159265358979323846;
		// Shares and turns, in spreads, of the three headings one map is the mean of.
		constexpr std::array<float, 3> SPREAD_SHARE{0.27f, 0.46f, 0.27f};
		constexpr std::array<float, 3> SPREAD_TURN{-0.8f, 0.0f, 0.8f};
		// Metres of water under which a wave is taken to feel this much, for its energy.
		constexpr float LEAST_ENERGY_DEPTH = 0.3f;
		// A wave breaks when it is this share of the depth high (0.78, McCowan), and goes on
		// losing height until it is the second share. The loss for each depth travelled is the
		// third. The last two follow Dally, Dean and Dalrymple (1985).
		//@{
		constexpr float BREAKS_AT = 0.78f;
		constexpr float STABLE_AT = 0.42f;
		constexpr float BREAKING_LOSS = 0.15f;
		//@}
		// Ground this many wave heights over the water is gone round, not over.
		constexpr float TOO_HIGH = 1.6f;
		// Metres a second a wave would cross such ground, so that every cell gets a value.
		constexpr float SLOWEST = 0.35f;
		// Metres of such ground from which on less of a wave comes over it, and none does.
		constexpr float DRY_FROM = 5.0f, DRY_AT = 10.0f;
		// Metres of still water over which the sea turns into the sheet on a beach. A bar that
		// lies deeper is only a bar.
		constexpr float SHEET_BEGINS = 0.4f;
		// Metres of water over the ground from which up it is all the same to a wave.
		constexpr float LEAST_FELT = -1.2f;
		constexpr float NEVER = 1.0e9f;
		// Land less than twice this wide, in metres, is a rock that waves go round. What is
		// wider they turn to face.
		constexpr float BROAD_LAND = 6.0f;
		// Metres to each side of the line of the water at which its shore is looked at, the water
		// there and the land that make it a wall, from none to all of one.
		constexpr float WALL_REACH = 2.5f;
		constexpr float WALL_DEEP_FROM = 0.6f, WALL_DEEP = 1.6f, WALL_HIGH_FROM = 0.4f, WALL_HIGH = 1.4f;
		// The share of the shore round a place that is wall, from which on waves turn to it and
		// from which on all do.
		constexpr float WALLS_FROM = 0.45f, WALLS_ALL = 0.85f;
		// Metres off the land up to which all long waves have turned, from which on none has, and
		// where they start to, in lengths of the wave the map is made for.
		constexpr float TURNED_AT = 1.2f, TURNS_FROM = 2.1f, FACING_FROM = 2.3f;
		// Share of a wave that a wall throws back, and metres it goes until it is lost among
		// those that come in.
		constexpr float THROWN_BACK = 0.75f, THROWN_LASTS = 16.0f;
		// Behind a rock a wave comes from aside. The cosine between its way and the one straight at
		// the land from which on that calms it and at which it does fully, and the share it loses.
		constexpr float ASIDE_FROM = 0.8f, ASIDE_FULLY = 0.25f, ASIDE_CALMS = 0.65f;

		float Clamp01(float value) {
			return std::min(std::max(value, 0.0f), 1.0f);
		}

		float Ramp(float low, float high, float value) {
			const float t = Clamp01((value - low) / (high - low));
			return t * t * (3.0f - 2.0f * t);
		}

		// How high water climbs a shore that rises `slope` metres a metre, over the height of
		// the waves at sea: what one wave in fifty reaches on natural beaches, by Stockdon,
		// Holman, Howd and Sallenger 2006, their rule for the gentlest ones included. A wall
		// is far past what they measured, so there is a limit.
		float ClimbOf(float slope, const ShoreSea &sea) {
			const float over = sea.Length / std::max(sea.Height, 0.01f), root = std::sqrt(over);
			const float steep =
				1.1f * (0.35f * slope * root + 0.5f * std::sqrt(over * (0.563f * slope * slope + 0.004f)));
			// They change rules at 0.3.
			const float isSteep = Ramp(0.2f, 0.4f, slope * root);
			return std::clamp(0.043f * root + (steep - 0.043f * root) * isSteep, 0.15f, 1.5f);
		}

		// Sine and cosine of degrees, by their series on a quarter turn.
		std::array<float, 2> Heading(double degrees) {
			double turn = std::fmod(degrees, 360.0);
			if (turn < 0.0) turn += 360.0;
			const int quarter = std::min(static_cast<int>(turn / 90.0), 3);
			const double x = (turn - 90.0 * quarter) * (PI / 180.0), square = x * x;
			double sine = 0.0, cosine = 0.0, term = 1.0;
			for (int power = 0; power < 22; power += 2) {
				cosine += term;
				sine += term * x / (power + 1);
				term = -term * square / ((power + 1) * (power + 2));
			}
			const std::array<double, 4> x4{cosine, -sine, -cosine, sine}, z4{sine, cosine, -sine, -cosine};
			return {static_cast<float>(x4[quarter]), static_cast<float>(z4[quarter])};
		}

		// The hyperbolic tangent, by its continued fraction.
		double Tanh(double x) {
			if (x > 9.0) return 1.0;
			double below = 0.0;
			for (int odd = 41; odd > 1; odd -= 2)
				below = x * x / (odd + below);
			return x / (1.0 + below);
		}

		// Metres a second of a wave of `omega` radians a second over `depth` metres of
		// water: Hunt (1979), within a thousandth of the exact.
		float WaveSpeed(float omega, float depth) {
			const float y = omega * omega * depth / GRAVITY;
			const float series = 1.0f + y * (0.6522f + y * (0.4622f + y * y * (0.0864f + 0.0675f * y)));
			return std::sqrt(GRAVITY * depth / (y + 1.0f / series));
		}

		float InRange(float value, float low, float high, float otherwise) {
			return std::isfinite(value) ? std::clamp(value, low, high) : otherwise;
		}

		// A cell and when the wave reaches it. Of two at once the lower cell goes first.
		struct Arrival {
			float Seconds = 0.0f;
			uint32_t Cell = 0;

			bool operator>(const Arrival &other) const {
				return Seconds != other.Seconds ? Seconds > other.Seconds : Cell > other.Cell;
			}
		};

		// The two cells a wave came from, and the share of each.
		struct Upwind {
			size_t AlongX = 0;
			size_t AlongZ = 0;
			float ShareX = 1.0f;
			float ShareZ = 0.0f;

			template <typename Values> float Of(const Values &values) const {
				return ShareX * values[AlongX] + ShareZ * values[AlongZ];
			}
		};
	}

	// The passes of a bake and what they hand on. Every pass goes by rows, and a row reads
	// only what the passes before it finished.
	struct ShoreBake::Work {
		using Plane = std::vector<float>;
		struct Pass {
			std::function<void(int32_t)> Row;
			int32_t Rows = 0;
			// Rows of plain work one of its rows is worth, as measured.
			size_t Cost = 1;
		};

		std::shared_ptr<ShoreMap> Made = std::make_shared<ShoreMap>();
		std::vector<uint16_t> Steps;
		float Floor = 0.0f;
		int32_t CellsX = 0, CellsZ = 0;
		size_t Count = 0;
		float Cell = 1.0f;
		std::vector<Pass> Passes;
		size_t AtPass = 0;
		int32_t AtRow = 0;
		size_t Done = 0, Total = 0;

		// The wave the map is made for.
		//@{
		float Omega = 1.0f;
		float SeaSpeed = 1.0f;
		float SeaGroup = 1.0f;
		//@}
		// Of the ground, for every heading.
		Plane Depth, Speed, Group, Steep, Climb, Edge, Ground, Felt, Sheet, Quick, Spare, Other;
		// Of one of the three turns of a heading.
		Plane Seconds, Late, Lateral, Energy, Crossed, Share, Climbs, Over;
		std::vector<uint8_t> Reached;
		// Cells the open sea comes in at. They keep what they started with.
		std::vector<uint8_t> Inflow;
		std::vector<uint32_t> Order;
		std::vector<Arrival> Front;
		// How fast the front that is under way crosses each cell. Null for a metre a second.
		const Plane *Pace = &Speed;
		// Of a heading.
		Plane PlaceX, PlaceZ, Heights, RunUps, Stretch, Torn, Sideways;

		size_t At(int32_t x, int32_t z) const {
			return static_cast<size_t>(z) * static_cast<size_t>(CellsX) + static_cast<size_t>(x);
		}

		// 1 in the outermost cells, which are open sea whatever the ground is, and next to
		// nothing a few cells further in: the line where two fronts meet behind an island
		// may run that far out.
		float OpenAt(size_t cell) const {
			const float open = (1.0f - Edge[cell]) * (1.0f - Edge[cell]);
			return open * open;
		}

		void Add(std::function<void(int32_t)> row, size_t cost = 1) {
			Passes.push_back({std::move(row), CellsZ, cost});
			Total += static_cast<size_t>(CellsZ) * cost;
		}

		// A pass that works out each cell alone.
		template <typename Each> void AddCells(Each each) {
			Add([this, each](int32_t z) {
				for (size_t cell = At(0, z), end = cell + static_cast<size_t>(CellsX); cell < end; cell++)
					each(cell);
			});
		}

		// A pass along X or along Z that joins the cells within `reach` with `join`.
		template <typename Join>
		void AddReach(Plane &from, Plane &into, int32_t reach, bool alongX, Join join) {
			Add([this, &from, &into, reach, alongX, join](int32_t z) {
				for (int32_t x = 0; x < CellsX; x++) {
					float value = join(0.0f, 0.0f, true);
					for (int32_t step = -reach; step <= reach; step++) {
						const int32_t beside = alongX ? std::clamp(x + step, 0, CellsX - 1) : x;
						const int32_t row = alongX ? z : std::clamp(z + step, 0, CellsZ - 1);
						value = join(value, from[At(beside, row)], false);
					}
					into[At(x, z)] = value;
				}
			});
		}

		int32_t Within(float metres) const {
			return std::clamp(static_cast<int32_t>(metres / Cell + 0.5f), 1, 16);
		}

		void AddLeast(Plane &plane, float metres) {
			const auto least = [](float a, float b, bool first) { return first ? NEVER : std::min(a, b); };
			AddReach(plane, Spare, Within(metres), true, least);
			AddReach(Spare, plane, Within(metres), false, least);
		}

		void AddMost(Plane &plane, float metres) {
			const auto most = [](float a, float b, bool first) { return first ? -NEVER : std::max(a, b); };
			AddReach(plane, Spare, Within(metres), true, most);
			AddReach(Spare, plane, Within(metres), false, most);
		}

		// Blurs a plane by a bell about `metres` wide: a plain mean three times over, or a
		// light touch when that is under a cell.
		void AddSoften(Plane &plane, float metres) {
			const float cells = metres / Cell;
			const auto reach = std::min(
				static_cast<int32_t>((std::sqrt(4.0f * cells * cells + 1.0f) - 1.0f) * 0.5f + 0.5f), 16
			);
			if (reach < 1) {
				for (const bool alongX : {true, false})
					Add([this, &from = alongX ? plane : Spare, &into = alongX ? Spare : plane, alongX](
							int32_t z
						) {
						for (int32_t x = 0; x < CellsX; x++) {
							const size_t low = alongX ? At(std::max(x - 1, 0), z) : At(x, std::max(z - 1, 0));
							const size_t high = alongX ? At(std::min(x + 1, CellsX - 1), z)
													   : At(x, std::min(z + 1, CellsZ - 1));
							into[At(x, z)] = 0.5f * from[At(x, z)] + 0.25f * (from[low] + from[high]);
						}
					});
				return;
			}
			const float share = 1.0f / static_cast<float>(2 * reach + 1);
			const auto mean = [share](float a, float b, bool first) { return first ? 0.0f : a + b * share; };
			for (int time = 0; time < 3; time++) {
				AddReach(plane, Spare, reach, true, mean);
				AddReach(Spare, plane, reach, false, mean);
			}
		}

		// The change of a plane for a metre along X and along Z.
		std::array<float, 2> SlopeOf(const Plane &plane, int32_t x, int32_t z) const {
			const int32_t left = std::max(x - 1, 0), right = std::min(x + 1, CellsX - 1);
			const int32_t back = std::max(z - 1, 0), front = std::min(z + 1, CellsZ - 1);
			return {
				(plane[At(right, z)] - plane[At(left, z)]) / (static_cast<float>(right - left) * Cell),
				(plane[At(x, front)] - plane[At(x, back)]) / (static_cast<float>(front - back) * Cell)
			};
		}

		Upwind From(size_t cell) const {
			const auto x = static_cast<int32_t>(cell % static_cast<size_t>(CellsX));
			const auto z = static_cast<int32_t>(cell / static_cast<size_t>(CellsX));
			const auto across = static_cast<size_t>(CellsX);
			Upwind from{cell, cell};
			if (x > 0 && Seconds[cell - 1] < Seconds[from.AlongX]) from.AlongX = cell - 1;
			if (x < CellsX - 1 && Seconds[cell + 1] < Seconds[from.AlongX]) from.AlongX = cell + 1;
			if (z > 0 && Seconds[cell - across] < Seconds[from.AlongZ]) from.AlongZ = cell - across;
			if (z < CellsZ - 1 && Seconds[cell + across] < Seconds[from.AlongZ]) from.AlongZ = cell + across;
			const float lateX = Seconds[cell] - Seconds[from.AlongX];
			const float lateZ = Seconds[cell] - Seconds[from.AlongZ];
			if (lateX + lateZ > 0.0f) {
				from.ShareX = lateX / (lateX + lateZ);
				from.ShareZ = lateZ / (lateX + lateZ);
			}
			return from;
		}

		// When a wave reaches a cell from its reached neighbours, by the first-order rule of
		// the fast marching method (Sethian 1996).
		float ArrivalAt(size_t cell) const {
			const auto x = static_cast<int32_t>(cell % static_cast<size_t>(CellsX));
			const auto z = static_cast<int32_t>(cell / static_cast<size_t>(CellsX));
			const auto across = static_cast<size_t>(CellsX);
			float alongX = NEVER, alongZ = NEVER;
			if (x > 0 && Reached[cell - 1] != 0) alongX = Seconds[cell - 1];
			if (x < CellsX - 1 && Reached[cell + 1] != 0) alongX = std::min(alongX, Seconds[cell + 1]);
			if (z > 0 && Reached[cell - across] != 0) alongZ = Seconds[cell - across];
			if (z < CellsZ - 1 && Reached[cell + across] != 0)
				alongZ = std::min(alongZ, Seconds[cell + across]);
			const float cross = Pace != nullptr ? Cell / (*Pace)[cell] : Cell, apart = alongX - alongZ;
			if (std::fabs(apart) >= cross) return std::min(alongX, alongZ) + cross;
			return 0.5f * (alongX + alongZ + std::sqrt(2.0f * cross * cross - apart * apart));
		}

		void Offer(size_t cell, float seconds) {
			Seconds[cell] = seconds;
			Front.push_back({seconds, static_cast<uint32_t>(cell)});
			std::ranges::push_heap(Front, std::greater<>{});
		}

		// Lets the wave reach as many cells as a row has.
		void March() {
			for (int32_t taken = 0; taken < CellsX && !Front.empty();) {
				std::ranges::pop_heap(Front, std::greater<>{});
				const size_t cell = Front.back().Cell;
				Front.pop_back();
				if (Reached[cell] != 0) continue;
				Reached[cell] = 1;
				Order.push_back(static_cast<uint32_t>(cell));
				taken++;
				const auto x = static_cast<int32_t>(cell % static_cast<size_t>(CellsX));
				const auto z = static_cast<int32_t>(cell / static_cast<size_t>(CellsX));
				const auto across = static_cast<size_t>(CellsX);
				const auto look = [&](bool isThere, size_t beside) {
					if (!isThere || Reached[beside] != 0) return;
					const float seconds = ArrivalAt(beside);
					if (seconds < Seconds[beside]) Offer(beside, seconds);
				};
				look(x > 0, cell - 1);
				look(x < CellsX - 1, cell + 1);
				look(z > 0, cell - across);
				look(z < CellsZ - 1, cell + across);
			}
		}

		// The cells the wave reached in the `row`th share of its way.
		template <typename Each> void AddAlongWay(size_t cost, Each each) {
			Add(
				[this, each](int32_t row) {
					const size_t begin = At(0, row),
								 end = std::min(begin + static_cast<size_t>(CellsX), Order.size());
					for (size_t index = begin; index < end; index++)
						each(static_cast<size_t>(Order[index]));
				},
				cost
			);
		}

		std::array<Plane *, 27> Planes() {
			return {&Depth,	 &Speed,  &Group,  &Steep,	 &Climb,  &Edge,	&Ground, &Felt,		&Sheet,
					&Quick,	 &Spare,  &Other,  &Seconds, &Late,	  &Lateral, &Energy, &Crossed,	&Share,
					&Climbs, &PlaceX, &PlaceZ, &Heights, &RunUps, &Stretch, &Torn,	 &Sideways, &Over};
		}

		void AddMemory();
		void AddGround();
		void AddTurn(std::array<float, 2> way, float share, bool isMiddle);
		void AddWay(std::vector<ShoreWay> &ways);
		void AddWalls();

		// Whether a cell of water has land beside it.
		bool IsWaterLine(int32_t x, int32_t z) const {
			return Depth[At(x, z)] > 0.0f && ((x > 0 && Depth[At(x - 1, z)] <= 0.0f) ||
											  (x < CellsX - 1 && Depth[At(x + 1, z)] <= 0.0f) ||
											  (z > 0 && Depth[At(x, z - 1)] <= 0.0f) ||
											  (z < CellsZ - 1 && Depth[At(x, z + 1)] <= 0.0f));
		}

		// Begins a front that every cell is still to be reached by.
		void Clear(int32_t z, const Plane *pace) {
			if (z == 0) {
				Order.clear();
				Front.clear();
				Pace = pace;
			}
			for (size_t cell = At(0, z), end = At(0, z + 1); cell < end; cell++) {
				Seconds[cell] = NEVER;
				Reached[cell] = 0;
				Inflow[cell] = 0;
			}
		}
	};

	void ShoreBake::Work::AddMemory() {
		Add(
			[this](int32_t z) {
				const size_t held = At(0, z + 1);
				for (Plane *plane : Planes())
					plane->resize(held, 0.0f);
				Reached.resize(held, 0);
				Inflow.resize(held, 0);
			},
			5
		);
	}

	// What the ground is, for waves from any side.
	void ShoreBake::Work::AddGround() {
		const float waveHeight = Made->Sea.Height;
		AddCells([this, waveHeight](size_t cell) {
			const float depth = Floor - static_cast<float>(Steps[cell]) * scene::WATER_TILE_STEP;
			Depth[cell] = depth;
			Ground[cell] = -depth;
			// Broken water in the shallows runs on its own height as well.
			float speed = WaveSpeed(Omega, std::max(depth, 0.02f));
			if (depth < 2.5f)
				speed = std::max(speed, std::sqrt(GRAVITY * (std::max(depth, 0.0f) + 0.55f * waveHeight)));
			Speed[cell] = -depth > TOO_HIGH * waveHeight ? SLOWEST : std::min(speed, SeaSpeed);
			// The speed energy travels at.
			const float felt = std::max(depth, LEAST_ENERGY_DEPTH), phase = WaveSpeed(Omega, felt);
			const float deepness = Omega / phase * felt;
			const float tangent = std::min(Omega * phase / GRAVITY, 0.999999f);
			Group[cell] = 0.5f * phase * (1.0f + deepness * (1.0f - tangent * tangent) / tangent);
			Felt[cell] = std::clamp(depth, LEAST_FELT, SHORE_FELT_DEPTH);
			Other[cell] = std::clamp(-depth, -2.0f, 3.0f);
		});
		AddSoften(Other, 0.75f);
		Add([this](int32_t z) {
			for (int32_t x = 0; x < CellsX; x++) {
				const auto slope = SlopeOf(Other, x, z);
				const float steep = std::sqrt(slope[0] * slope[0] + slope[1] * slope[1]);
				Steep[At(x, z)] = steep;
				Climb[At(x, z)] = steep;
				const auto side = [](int32_t place, int32_t cells) {
					return std::min(place, cells - 1 - place);
				};
				// The outer two cells are open sea, so that a place at the very side is too.
				const int32_t cells = std::max(std::min(side(x, CellsX), side(z, CellsZ)) - 1, 0);
				const float inside = static_cast<float>(cells) * Cell;
				const float band = static_cast<float>(std::min(CellsX, CellsZ)) * Cell * SHORE_EDGE_SHARE;
				Edge[At(x, z)] = Ramp(0.0f, band, inside);
			}
		});
		AddMost(Climb, 1.5f);
		AddCells([this](size_t cell) { Climb[cell] = ClimbOf(Climb[cell], Made->Sea); });
		AddSoften(Climb, 1.1f);
		AddSoften(Steep, 0.75f);
		AddCells([this](size_t cell) { Sheet[cell] = 0.2f + 0.8f * Ramp(0.3f, 1.1f, Steep[cell]); });
		// A sheet runs up a beach and off it again as one. If its top came later higher up by
		// more than the water there takes to fall, the sand behind it would be bare.
		AddCells([this, waveHeight](size_t cell) {
			const float runs = 1.6f * Omega * waveHeight * Climb[cell] / std::max(Steep[cell], 0.02f);
			const float isEdge = 1.0f - Ramp(0.0f, SHEET_BEGINS, Depth[cell]);
			Quick[cell] = std::min(Speed[cell] / std::max(std::min(runs, SeaSpeed) * isEdge, 0.01f), 1.0f);
		});
		AddLeast(Felt, 1.5f);
		AddSoften(Felt, 2.4f);
		AddSoften(Ground, 0.45f);
		AddCells([this](size_t cell) {
			Made->Cells.push_back({Ground[cell], Felt[cell], Sheet[cell], 1.0f});
		});
	}

	// Sends one plane wave over the ground and notes what is left of it where.
	void ShoreBake::Work::AddTurn(std::array<float, 2> way, float share, bool isMiddle) {
		const auto planeOf = [this, way](int32_t x, int32_t z) {
			return (static_cast<float>(x) + 0.5f) * Cell * way[0] +
				   (static_cast<float>(z) + 0.5f) * Cell * way[1];
		};
		Add([this, way, planeOf](int32_t z) {
			Clear(z, &Speed);
			for (int32_t x = 0; x < CellsX; x++) {
				const size_t cell = At(x, z);
				Lateral[cell] = (static_cast<float>(z) + 0.5f) * Cell * way[0] -
								(static_cast<float>(x) + 0.5f) * Cell * way[1];
				// The sea comes in over the sides it runs toward.
				const bool isInflow = (x == 0 && way[0] > 0.0f) || (x == CellsX - 1 && way[0] < 0.0f) ||
									  (z == 0 && way[1] > 0.0f) || (z == CellsZ - 1 && way[1] < 0.0f);
				Energy[cell] = Share[cell] = Climbs[cell] = 1.0f;
				Crossed[cell] = Depth[cell];
				Over[cell] = 0.0f;
				Inflow[cell] = isInflow ? 1 : 0;
				if (isInflow) Offer(cell, planeOf(x, z) / SeaSpeed);
			}
		});
		Add([this](int32_t) { March(); }, 30);
		// Where along the crest at sea the water here belongs, and how late it comes. The front
		// itself keeps its own speed up the beach: it would run along the sand otherwise, and
		// come to places that the sea in front of them reaches first.
		AddAlongWay(4, [this](size_t cell) {
			Late[cell] = Seconds[cell];
			if (Inflow[cell] != 0) return;
			const Upwind from = From(cell);
			Lateral[cell] = from.Of(Lateral);
			Late[cell] = from.Of(Late) + (Seconds[cell] - from.Of(Seconds)) * Quick[cell];
		});
		AddAlongWay(7, [this](size_t cell) {
			if (Inflow[cell] != 0) return;
			const Upwind from = From(cell);
			const float depth = Depth[cell], waveHeight = Made->Sea.Height;
			// Rays that spread carry less a metre, and rays that meet carry more.
			const auto slope = SlopeOf(
				Lateral,
				static_cast<int32_t>(cell % static_cast<size_t>(CellsX)),
				static_cast<int32_t>(cell / static_cast<size_t>(CellsX))
			);
			const float crowd = std::min(std::sqrt(slope[0] * slope[0] + slope[1] * slope[1]), 1.6f);
			const float shoaled = std::sqrt(crowd * SeaGroup / Group[cell]);
			float energy = from.Of(Energy);
			const float felt = std::max(depth, 0.15f), height = waveHeight * std::sqrt(energy) * shoaled;
			if (depth <= 0.0f)
				energy *= 1.0f - std::min(0.12f * Cell, 0.5f) * (depth < -0.4f ? 1.0f : 0.4f);
			else if (height > BREAKS_AT * felt || (energy < 0.98f && height > STABLE_AT * felt)) {
				const float calm = STABLE_AT * felt / height;
				energy *=
					1.0f - std::min(BREAKING_LOSS * Cell / std::max(felt, 0.7f) * (1.0f - calm * calm), 0.5f);
			}
			// The front crosses high ground so that every cell gets a value. What lies behind
			// it, lower than the sea or not, stays dry.
			Over[cell] = from.Of(Over) + (-depth > TOO_HIGH * waveHeight ? Cell : 0.0f);
			const float comes = 1.0f - Ramp(DRY_FROM, DRY_AT, Over[cell]);
			Energy[cell] = energy;
			Share[cell] = std::sqrt(energy) * shoaled;
			// Run-up goes by the height out at sea. Only a bar with deep water behind it takes
			// it away.
			const float before = from.Of(Climbs), crossed = from.Of(Crossed);
			Crossed[cell] = std::min(crossed, std::max(depth, 0.0f));
			if (energy >= 0.98f)
				Climbs[cell] = std::min(std::sqrt(crowd), 1.3f);
			else
				Climbs[cell] = depth > 1.5f * crossed + 0.3f ? std::min(before, Share[cell]) : before;
			Share[cell] *= comes;
			Climbs[cell] *= comes;
		});
		Add([this, way, share, isMiddle](int32_t z) {
			for (int32_t x = 0; x < CellsX; x++) {
				const size_t cell = At(x, z);
				Heights[cell] += share * Share[cell] * Share[cell];
				RunUps[cell] += share * Climbs[cell] * Climbs[cell];
				if (!isMiddle) continue;
				const float along = Late[cell] * SeaSpeed, aside = Lateral[cell];
				PlaceX[cell] = along * way[0] - aside * way[1] - (static_cast<float>(x) + 0.5f) * Cell;
				PlaceZ[cell] = along * way[1] + aside * way[0] - (static_cast<float>(z) + 0.5f) * Cell;
			}
		});
	}

	// Joins the three turns of a heading and writes it.
	void ShoreBake::Work::AddWay(std::vector<ShoreWay> &ways) {
		AddSoften(PlaceX, 0.7f);
		AddSoften(PlaceZ, 0.7f);
		// The sides of the box fade last, so that no smoothing brings any shore there.
		AddCells([this](size_t cell) {
			PlaceX[cell] *= Edge[cell];
			PlaceZ[cell] *= Edge[cell];
		});
		Add([this](int32_t z) {
			for (int32_t x = 0; x < CellsX; x++) {
				const size_t cell = At(x, z);
				Heights[cell] = std::sqrt(Heights[cell]);
				RunUps[cell] = std::sqrt(RunUps[cell]);
				const auto a = SlopeOf(PlaceX, x, z), b = SlopeOf(PlaceZ, x, z);
				const float xx = 1.0f + a[0], zz = 1.0f + b[1];
				Stretch[cell] = std::sqrt((xx * xx + a[1] * a[1] + b[0] * b[0] + zz * zz) * 0.5f);
				// Slow water crowds the crests. Beyond that two fronts met, and the place jumps.
				Torn[cell] = Ramp(1.6f, 3.2f, Stretch[cell] * Speed[cell] / SeaSpeed);
			}
		});
		AddMost(Torn, 1.5f);
		AddSoften(Torn, 1.9f);
		AddSoften(Heights, 1.5f);
		AddSoften(RunUps, 3.0f);
		AddCells([this](size_t cell) {
			const float calm = 1.0f - Torn[cell] * (1.0f - OpenAt(cell));
			Heights[cell] = (1.0f + (Heights[cell] - 1.0f) * Edge[cell]) * calm;
			RunUps[cell] *= Climb[cell] * (0.35f + 0.65f * calm);
			const float bears = std::min(1.0f / std::max(Stretch[cell] * Heights[cell], 0.01f), 1.0f);
			Sideways[cell] = bears * std::sqrt(bears) * Clamp01((Depth[cell] - 1.5f) / 4.5f);
		});
		AddLeast(Sideways, 3.0f);
		AddSoften(Sideways, 1.9f);
		AddCells([this, &ways](size_t cell) {
			Sideways[cell] += (1.0f - Sideways[cell]) * OpenAt(cell);
			ways.push_back({PlaceX[cell], PlaceZ[cell], Heights[cell], RunUps[cell]});
			Made->Cells[cell].Sideways = std::min(Made->Cells[cell].Sideways, Sideways[cell]);
			Heights[cell] = RunUps[cell] = 0.0f;
		});
	}

	// What steep shores do to the long waves, see `ShoreWall`.
	void ShoreBake::Work::AddWalls() {
		// Metres off the broad land, along a line that small juts and rocks do not bend.
		Plane &off = Energy, &steep = Crossed, &gentle = Climbs, &coming = PlaceX, &leaving = PlaceZ,
			  &came = Lateral, &thrown = Over;
		const float facing = FACING_FROM * Made->Sea.Length;

		// How much of the shore round about is a wall.
		Add([this, &steep, &gentle](int32_t z) {
			const int32_t reach = Within(WALL_REACH), aslant = std::max(reach * 7 / 10, 1);
			for (int32_t x = 0; x < CellsX; x++) {
				const size_t cell = At(x, z);
				steep[cell] = gentle[cell] = 0.0f;
				if (!IsWaterLine(x, z)) continue;
				float deepest = 0.0f, highest = 0.0f;
				for (const auto &[stepX, stepZ] : std::array<std::array<int32_t, 2>, 8>{
						 {{reach, 0},
						  {-reach, 0},
						  {0, reach},
						  {0, -reach},
						  {aslant, aslant},
						  {-aslant, aslant},
						  {aslant, -aslant},
						  {-aslant, -aslant}}
					 }) {
					const float depth =
						Depth[At(std::clamp(x + stepX, 0, CellsX - 1), std::clamp(z + stepZ, 0, CellsZ - 1))];
					deepest = std::max(deepest, depth);
					highest = std::max(highest, -depth);
				}
				steep[cell] = std::min(
					Ramp(WALL_DEEP_FROM, WALL_DEEP, deepest), Ramp(WALL_HIGH_FROM, WALL_HIGH, highest)
				);
				gentle[cell] = 1.0f - steep[cell];
			}
		});
		for (Plane *shore : {&steep, &gentle})
			for (int time = 0; time < 2; time++)
				AddSoften(*shore, 9.0f);
		AddCells([&steep, &gentle](size_t cell) {
			steep[cell] =
				Ramp(WALLS_FROM, WALLS_ALL, steep[cell] / std::max(steep[cell] + gentle[cell], 1.0e-6f));
		});

		// How far off the broad land a place is, and what shore the nearest of it has.
		AddCells([this](size_t cell) { Other[cell] = Depth[cell] <= 0.0f ? 1.0f : 0.0f; });
		AddLeast(Other, BROAD_LAND);
		AddMost(Other, BROAD_LAND);
		Add([this](int32_t z) {
			Clear(z, nullptr);
			for (size_t cell = At(0, z), end = At(0, z + 1); cell < end; cell++)
				if (Other[cell] > 0.5f) Offer(cell, 0.0f);
		});
		Add([this](int32_t) { March(); }, 30);
		AddCells([this, &steep](size_t cell) { Share[cell] = steep[cell]; });
		AddAlongWay(3, [this](size_t cell) {
			if (Seconds[cell] > 0.0f) Share[cell] = From(cell).Of(Share);
		});
		AddCells([this, &off, facing](size_t cell) { off[cell] = std::min(Seconds[cell], 2.0f * facing); });
		AddSoften(off, 4.0f);
		AddSoften(Share, 5.0f);

		// The wave on its way in: straight at the broad land from `facing` metres off, as fast
		// as the ground lets it, and round what stands before it.
		Add([this, &off, facing](int32_t z) {
			Clear(z, &Speed);
			for (size_t cell = At(0, z), end = At(0, z + 1); cell < end; cell++)
				if (off[cell] >= facing) {
					Seconds[cell] = Late[cell] = -off[cell] / SeaSpeed;
					Reached[cell] = Inflow[cell] = 1;
				}
		});
		Add([this](int32_t z) {
			const auto isSea = [&](int32_t x, int32_t row) {
				return x >= 0 && row >= 0 && x < CellsX && row < CellsZ && Inflow[At(x, row)] != 0;
			};
			for (int32_t x = 0; x < CellsX; x++)
				if (!isSea(x, z) &&
					(isSea(x - 1, z) || isSea(x + 1, z) || isSea(x, z - 1) || isSea(x, z + 1)))
					Offer(At(x, z), ArrivalAt(At(x, z)));
		});
		Add([this](int32_t) { March(); }, 30);
		AddAlongWay(4, [this](size_t cell) {
			const Upwind from = From(cell);
			Late[cell] = from.Of(Late) + (Seconds[cell] - from.Of(Seconds)) * Quick[cell];
		});
		Plane &aside = Torn;
		Add([this, &off, &aside](int32_t z) {
			for (int32_t x = 0; x < CellsX; x++) {
				const size_t cell = At(x, z);
				aside[cell] = 0.0f;
				if (Depth[cell] <= 0.0f || Seconds[cell] >= 0.5f * NEVER) continue;
				const Upwind from = From(cell);
				const float lateX = Seconds[cell] - Seconds[from.AlongX],
							lateZ = Seconds[cell] - Seconds[from.AlongZ];
				const float alongX = from.AlongX < cell ? lateX : -lateX,
							alongZ = from.AlongZ < cell ? lateZ : -lateZ;
				const auto away = SlopeOf(off, x, z);
				const float sizes =
					std::sqrt((alongX * alongX + alongZ * alongZ) * (away[0] * away[0] + away[1] * away[1]));
				if (sizes <= 1.0e-9f) continue;
				const float straight = -(alongX * away[0] + alongZ * away[1]) / sizes;
				aside[cell] = 1.0f - Ramp(ASIDE_FULLY, ASIDE_FROM, straight);
			}
		});
		AddSoften(aside, 1.5f);
		AddCells([this, &off, &coming, &came, &aside, facing](size_t cell) {
			const bool isReached = Seconds[cell] < 0.5f * NEVER;
			came[cell] = isReached ? Late[cell] : 0.0f;
			coming[cell] = came[cell] * SeaSpeed;
			const float isNear =
				1.0f - Ramp(TURNED_AT * Made->Sea.Length, TURNS_FROM * Made->Sea.Length, off[cell]);
			const float calms = 1.0f - ASIDE_CALMS * aside[cell];
			Share[cell] = isReached && off[cell] < facing ? Share[cell] * isNear * calms * Edge[cell] : 0.0f;
		});

		// And on its way out again, from the nearest shore, once it has struck there.
		Add([this, &steep, &came, &thrown](int32_t z) {
			Clear(z, nullptr);
			for (int32_t x = 0; x < CellsX; x++) {
				const size_t cell = At(x, z);
				Late[cell] = came[cell];
				thrown[cell] = THROWN_BACK * steep[cell];
				if (IsWaterLine(x, z)) Offer(cell, 0.0f);
			}
		});
		Add([this](int32_t) { March(); }, 30);
		AddAlongWay(4, [this, &thrown](size_t cell) {
			if (Seconds[cell] <= 0.0f || Depth[cell] <= 0.0f) return;
			const Upwind from = From(cell);
			const float metres = Seconds[cell] - from.Of(Seconds);
			Late[cell] = from.Of(Late) + metres / Speed[cell];
			thrown[cell] = from.Of(thrown) * std::max(1.0f - metres / THROWN_LASTS, 0.0f);
		});
		AddCells([this, &leaving](size_t cell) { leaving[cell] = Late[cell] * SeaSpeed; });
		// Where the waves off two shores meet, the way back jumps, and nothing is to be seen of it.
		Add([this, &leaving](int32_t z) {
			for (int32_t x = 0; x < CellsX; x++) {
				const auto slope = SlopeOf(leaving, x, z);
				const float stretch = std::sqrt(slope[0] * slope[0] + slope[1] * slope[1]);
				const size_t cell = At(x, z);
				Torn[cell] = Depth[cell] > 0.0f ? Ramp(1.6f, 3.0f, stretch * Speed[cell] / SeaSpeed) : 0.0f;
			}
		});
		AddMost(Torn, 1.0f);
		AddSoften(Torn, 1.5f);
		AddSoften(coming, 0.7f);
		AddSoften(leaving, 0.7f);
		AddSoften(thrown, 1.5f);
		Add([this, &coming, &leaving, &thrown](int32_t z) {
			for (int32_t x = 0; x < CellsX; x++) {
				const size_t cell = At(x, z);
				float beside = Share[cell];
				for (int32_t near = 0; near < 9 && beside <= 0.0f; near++)
					beside = Share[At(
						std::clamp(x + near % 3 - 1, 0, CellsX - 1),
						std::clamp(z + near / 3 - 1, 0, CellsZ - 1)
					)];
				// Next to nothing, but not nothing, beside a cell that has some.
				const float share = Share[cell] > 0.0f ? Share[cell] : beside > 0.0f ? 1.0e-6f : 0.0f;
				Made->Walls.push_back(
					{coming[cell], leaving[cell], share, thrown[cell] * (1.0f - Torn[cell])}
				);
			}
		});
	}

	ShoreBake::ShoreBake(const ShoreGround &ground, const ShoreSea &sea) : State(std::make_unique<Work>()) {
		Plan(ground, sea, 0, SHORE_HEADINGS + 1);
	}

	ShoreBake::ShoreBake(const ShoreGround &ground, const ShoreSea &sea, int32_t heading)
		: State(std::make_unique<Work>()) {
		Plan(ground, sea, heading, heading + 1);
	}

	std::shared_ptr<const ShoreMap> ShoreBake::Join(std::span<const std::unique_ptr<ShoreBake>> parts) {
		std::shared_ptr<ShoreMap> map = std::move(parts.front()->State->Made);
		for (size_t heading = 1; heading < parts.size(); heading++) {
			const std::shared_ptr<ShoreMap> part = std::move(parts[heading]->State->Made);
			if (!part->Walls.empty()) map->Walls = std::move(part->Walls);
			if (heading >= map->Ways.size()) continue;
			map->Ways[heading] = std::move(part->Ways[heading]);
			// The one thing the headings share, and the least is the least in any order.
			for (size_t cell = 0; cell < map->Cells.size(); cell++)
				map->Cells[cell].Sideways = std::min(map->Cells[cell].Sideways, part->Cells[cell].Sideways);
		}
		return map;
	}

	void ShoreBake::Plan(const ShoreGround &ground, const ShoreSea &sea, int32_t first, int32_t last) {
		Work &work = *State;
		ShoreMap &map = *work.Made;
		map.CellsX = work.CellsX = std::clamp(ground.CellsX, 3, MAX_SHORE_CELLS);
		map.CellsZ = work.CellsZ = std::clamp(ground.CellsZ, 3, MAX_SHORE_CELLS);
		map.CellMetres = work.Cell = InRange(ground.CellMetres, 0.05f, 1.0e4f, 1.0f);
		map.Sea = {
			InRange(sea.Length, 0.25f, 2000.0f, 40.0f),
			InRange(sea.Height, 0.05f, 40.0f, 1.0f),
			InRange(sea.Depth, 0.1f, 1.0e4f, 20.0f),
			InRange(sea.Direction, -360.0f, 360.0f, 0.0f),
			InRange(sea.Spread, 0.0f, 60.0f, 25.0f),
			sea.Headings > 1 ? SHORE_HEADINGS : 1
		};
		work.Count = static_cast<size_t>(work.CellsX) * static_cast<size_t>(work.CellsZ);
		work.Floor = InRange(ground.Floor, 0.0f, 1.0e4f, 0.0f);
		work.Steps = ground.Steps;
		work.Steps.resize(work.Count, 0);
		const double waveNumber = 2.0 * PI / map.Sea.Length;
		work.Omega = static_cast<float>(std::sqrt(9.81 * waveNumber * Tanh(waveNumber * map.Sea.Depth)));
		work.SeaSpeed = static_cast<float>(work.Omega / waveNumber);
		const float deepness = static_cast<float>(waveNumber * map.Sea.Depth);
		const auto tangent = static_cast<float>(Tanh(deepness));
		work.SeaGroup = 0.5f * work.SeaSpeed * (1.0f + deepness * (1.0f - tangent * tangent) / tangent);

		// Only asks for the memory. Touching all of it at once takes tens of milliseconds, so
		// each row of the first pass claims a row of it.
		for (Work::Plane *plane : work.Planes())
			plane->reserve(work.Count);
		work.Reached.reserve(work.Count);
		work.Inflow.reserve(work.Count);
		work.Order.reserve(work.Count);
		map.Cells.reserve(work.Count);
		map.Ways.resize(static_cast<size_t>(map.Sea.Headings));
		const bool hasWalls = last > map.Sea.Headings;
		if (hasWalls) map.Walls.reserve(work.Count);
		last = std::min(last, map.Sea.Headings);
		for (int32_t heading = first; heading < last; heading++)
			map.Ways[static_cast<size_t>(heading)].reserve(work.Count);

		work.AddMemory();
		work.AddGround();
		// Waves from all round share four headings, so each fans out over its quarter.
		const float spread = map.Sea.Headings > 1 ? 45.0f : map.Sea.Spread;
		for (int32_t heading = first; heading < last; heading++) {
			const double middle = map.Sea.Direction + 360.0 * heading / map.Sea.Headings;
			for (size_t turn = 0; turn < SPREAD_TURN.size(); turn++)
				work.AddTurn(
					Heading(middle + static_cast<double>(SPREAD_TURN[turn] * spread)),
					SPREAD_SHARE[turn],
					turn == 1
				);
			work.AddWay(map.Ways[static_cast<size_t>(heading)]);
		}
		// Last, for it uses the planes of a heading.
		if (hasWalls) work.AddWalls();
	}

	ShoreBake::~ShoreBake() = default;

	bool ShoreBake::Step(size_t rows) {
		Work &work = *State;
		for (size_t spent = 0; spent < rows && work.AtPass < work.Passes.size();) {
			const Work::Pass &pass = work.Passes[work.AtPass];
			pass.Row(work.AtRow);
			spent += pass.Cost;
			work.Done += pass.Cost;
			if (++work.AtRow < pass.Rows) continue;
			work.AtRow = 0;
			work.AtPass++;
		}
		const bool isDone = work.AtPass >= work.Passes.size();
		// A hundred bytes a cell that nobody needs any more, while other parts may still run.
		if (isDone)
			for (Work::Plane *plane : work.Planes())
				Work::Plane().swap(*plane);
		return isDone;
	}

	size_t ShoreBake::Rows() const {
		return State->Total;
	}

	float ShoreBake::Progress() const {
		return static_cast<float>(State->Done) / static_cast<float>(State->Total);
	}

	std::shared_ptr<const ShoreMap> ShoreBake::Map() const {
		return State->AtPass >= State->Passes.size() ? State->Made : nullptr;
	}

	namespace {
		// Runs `add(cell, weight)` for the nine cells round a place, by the quadratic B-spline.
		template <typename Add> void EachNear(const ShoreMap &map, float x, float z, const Add &add) {
			struct Side {
				int32_t Middle = 0;
				std::array<float, 3> Weight{};
			};
			const auto sideOf = [&](float metres, int32_t cells) {
				const float place =
					std::clamp(metres / map.CellMetres - 0.5f, 0.0f, static_cast<float>(cells - 1));
				const auto middle = static_cast<int32_t>(place + 0.5f);
				const float off = place - static_cast<float>(middle);
				return Side{
					middle,
					{0.5f * (0.5f - off) * (0.5f - off),
					 0.75f - off * off,
					 0.5f * (0.5f + off) * (0.5f + off)}
				};
			};
			const Side sideX = sideOf(x, map.CellsX), sideZ = sideOf(z, map.CellsZ);
			for (int32_t row = 0; row < 3; row++)
				for (int32_t column = 0; column < 3; column++) {
					const int32_t cellX = std::clamp(sideX.Middle + column - 1, 0, map.CellsX - 1);
					const int32_t cellZ = std::clamp(sideZ.Middle + row - 1, 0, map.CellsZ - 1);
					add(static_cast<size_t>(cellZ) * static_cast<size_t>(map.CellsX) +
							static_cast<size_t>(cellX),
						sideX.Weight[static_cast<size_t>(column)] * sideZ.Weight[static_cast<size_t>(row)]);
				}
		}
	}

	ShoreCell ShoreMap::CellAt(float x, float z) const {
		ShoreCell result{0.0f, 0.0f, 0.0f, 0.0f};
		EachNear(*this, x, z, [&](size_t cell, float weight) {
			result.Ground += Cells[cell].Ground * weight;
			result.WaveDepth += Cells[cell].WaveDepth * weight;
			result.Sheet += Cells[cell].Sheet * weight;
			result.Sideways += Cells[cell].Sideways * weight;
		});
		return result;
	}

	ShoreWay ShoreMap::WayAt(int32_t heading, float x, float z) const {
		ShoreWay result{0.0f, 0.0f, 0.0f, 0.0f};
		const std::vector<ShoreWay> &ways = Ways[static_cast<size_t>(heading)];
		EachNear(*this, x, z, [&](size_t cell, float weight) {
			const ShoreWay &way = ways[cell];
			result.PlaceX += way.PlaceX * weight;
			result.PlaceZ += way.PlaceZ * weight;
			result.Height += way.Height * weight;
			result.RunUp += way.RunUp * weight;
		});
		return result;
	}

	ShoreWall ShoreMap::WallAt(float x, float z) const {
		if (Walls.empty()) return {};
		ShoreWall result;
		EachNear(*this, x, z, [&](size_t cell, float weight) {
			const ShoreWall &wall = Walls[cell];
			result.Coming += wall.Coming * weight;
			result.Leaving += wall.Leaving * weight;
			result.Share += wall.Share * weight;
			result.Thrown += wall.Thrown * weight;
		});
		return result;
	}

	uint64_t ShoreMap::Signature() const {
		uint64_t value = 14695981039346656037ull;
		const auto mix = [&](float part) {
			value = (value ^ std::bit_cast<uint32_t>(part)) * 1099511628211ull;
		};
		for (const ShoreCell &cell : Cells) {
			mix(cell.Ground);
			mix(cell.WaveDepth);
			mix(cell.Sheet);
			mix(cell.Sideways);
		}
		for (const std::vector<ShoreWay> &ways : Ways)
			for (const ShoreWay &way : ways)
				for (const float part : {way.PlaceX, way.PlaceZ, way.Height, way.RunUp})
					mix(part);
		for (const ShoreWall &wall : Walls)
			for (const float part : {wall.Coming, wall.Leaving, wall.Share, wall.Thrown})
				mix(part);
		return value;
	}
}
