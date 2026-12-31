// See `PlanetRivers.hpp`.
//
// `+ - * /`, `floor` and the square root alone: see `IslandGround.cpp`.

#include "PlanetNoise.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <numbers>
#include <ranges>
#include <utility>

namespace engine::scene {
	namespace {
		constexpr uint32_t WAY_BITS = 15;
		constexpr uint32_t LEVELS = PlanetRivers::LEVELS;

		double Dot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		PlanetPlace Cross(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}
		PlanetPlace Off(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
		}
		PlanetPlace Plus(const PlanetPlace &a, const PlanetPlace &b, double by) {
			return {a[0] + b[0] * by, a[1] + b[1] * by, a[2] + b[2] * by};
		}
		PlanetPlace Unit(const PlanetPlace &a) {
			const double by = 1.0 / std::max(std::sqrt(Dot(a, a)), 1.0e-300);
			return {a[0] * by, a[1] * by, a[2] * by};
		}
		// The other end of a line whose middle is `middle`.
		PlanetPlace Past(const PlanetPlace &middle, const PlanetPlace &from) {
			return Plus(Plus(middle, middle, 1.0), from, -1.0);
		}

		// Metres that the land beside a course may be lower than in the middle of it where nobody looks, and
		// that land with a cliff in it may lie over the sea.
		constexpr float UNSEEN_LAND = 12.0f;
		constexpr double COAST = 90.0;
		// Where to look: the share of the way to the next point, and how many banks aside. All of them by the
		// sea. Elsewhere the first, and at every other point the two after it, does for land without a cliff.
		constexpr std::array<std::array<double, 2>, 7> BESIDE_COURSE{
			{{0.5, -1.0}, {0.5, 1.0}, {0.0, 0.0}, {0.0, -1.0}, {0.0, 1.0}, {0.33, 0.0}, {0.67, 0.0}}
		};

		// As wide and deep as rivers of this flow are where they run full: Moody and Troutman 2002,
		// "Characterization of the spatial variability of channel morphology".
		double WidthOf(double flow) {
			return std::min(7.2 * std::sqrt(flow), 260.0);
		}
		double DepthOf(double flow) {
			// The power is 0.375, for their 0.39.
			const double fourth = std::sqrt(std::sqrt(flow));
			return 0.3 * fourth * std::sqrt(fourth);
		}
	}

	// A river from one node to the next, in metres from the first.
	struct PlanetRivers::Course {
		uint64_t Of = 0;
		uint32_t Node = NOWHERE;
		// Of `POINTS + 1`, with one before and one after.
		// Metres its water rises in one behind its first point, where another comes down to it.
		double Climbs = 0.0;
		std::array<PlanetPlace, POINTS + 3> At{};
		std::array<double, POINTS + 1> Level{}, Width{}, Depth{}, Speed{};
		PlanetPlace Middle{};
		// Metres from `Middle` that hold it all, its water too.
		double Round = 0.0;
		// Metres a piece leaves its straight line at most.
		double Bulge = 0.0;
		double Floor = 0.0, Source = 0.0;
		// Metres its valley is wide, at both ends, and the wider of them.
		std::array<double, 2> Reaches{};
		double Reach = 0.0;
	};

	struct PlanetRivers::Near {
		uint32_t Node;
		double Away, Surface, Bed, Half, Depth, Speed;
		// Metres of water that lie under the bank there, and the share of its width it has.
		double Spare, Narrow;
		double Floor, Source, Reach;
		// Metres it falls in one.
		double Fall;
		PlanetPlace Along;
	};

	struct PlanetRivers::Meeting {
		uint32_t Into = NOWHERE;
		float End = 1.0f, There = 1.0f;
	};

	std::shared_ptr<const PlanetRivers> PlanetRivers::Make(
		const PlanetMap &map,
		double radius,
		uint64_t seed,
		const std::function<double(const PlanetPlace &)> &land
	) {
		ENGINE_PROFILE_CAT("lay planet rivers", core::ProfileCategory::Terrain);
		const std::span<const PlanetCell> cells = map.Cells();
		const uint32_t side = map.About().Side;
		const auto still = [](const PlanetCell &cell) { return cell.IsSea() || cell.IsLake(); };
		const auto surface = [&](const PlanetCell &cell) {
			return cell.IsSea()	   ? double(map.About().SeaLevel)
				   : cell.IsLake() ? map.WaterOf(cell)
								   : map.HeightOf(cell);
		};
		const uint8_t least = [] {
			const uint8_t code = PlanetMap::FlowCode(LEAST_FLOW);
			return uint8_t(PlanetMap::FlowOf(code) < LEAST_FLOW ? code + 1 : code);
		}();
		const auto down = [&](uint32_t cell) {
			const uint32_t way = cells[cell].Way & WAY_BITS;
			return way < 8 ? PlanetMap::Beside(side, cell, way) : PlanetMap::NO_CELL;
		};
		// Through a lake as well, for a narrow one is not all water where the land between its cells
		// stands higher.
		const auto runs = [&](uint32_t cell) {
			if (cells[cell].Flow < least || cells[cell].IsSea()) return false;
			const uint32_t next = down(cell);
			return next != PlanetMap::NO_CELL;
		};

		// A river lies a little under the lowest land the map has there.
		const auto under = [&](const Node &node) {
			const PlanetCell &cell = cells[node.Cell];
			return float(still(cell) ? surface(cell) : surface(cell) - 0.5 - 0.5 * double(node.Depth));
		};

		auto made = std::make_shared<PlanetRivers>();
		static std::atomic<uint64_t> names{1};
		made->Name = names.fetch_add(1, std::memory_order_relaxed);
		made->Radius = radius;
		if (map.About().HasSea) made->Sea = double(map.About().SeaLevel);
		made->Cell = radius * (0.5 * std::numbers::pi) / side;
		made->Seed = detail::Mix(seed + 0x7269766572ull);
		std::vector<Node> &nodes = made->Held;
		std::vector<uint32_t> nodeOf(cells.size(), NOWHERE);
		const auto node = [&](uint32_t cell) {
			if (nodeOf[cell] != NOWHERE) return nodeOf[cell];
			nodeOf[cell] = uint32_t(nodes.size());
			nodes.push_back({.Way = map.WayOf(cell), .Cell = cell});
			return nodeOf[cell];
		};
		for (uint32_t cell = 0; cell < cells.size(); ++cell) {
			if (!runs(cell)) continue;
			const uint32_t from = node(cell), to = node(down(cell));
			nodes[from].Next = to;
		}
		if (nodes.empty()) return nullptr;

		// Two that run slantwise through the same corner would cross. The higher of them runs into
		// the other instead.
		for (uint32_t at = 0; at < nodes.size(); ++at) {
			if (nodes[at].Next == NOWHERE) continue;
			const uint32_t cell = nodes[at].Cell, way = cells[cell].Way & WAY_BITS;
			// Each pair once, from the end that runs along +x: ways 4 and 6.
			if (way != 4 && way != 6) continue;
			for (const uint32_t beside :
				 {PlanetMap::Beside(side, cell, 0), PlanetMap::Beside(side, cell, way == 4 ? 2 : 3)}) {
				if (beside == PlanetMap::NO_CELL || nodeOf[beside] == NOWHERE) continue;
				const uint32_t other = nodeOf[beside];
				if (nodes[other].Next == NOWHERE || nodes[at].Next == NOWHERE) continue;
				const uint32_t across = nodes[nodes[other].Next].Cell;
				const uint32_t ends = PlanetMap::Beside(side, cell, 0) == beside
										  ? PlanetMap::Beside(side, cell, way == 4 ? 2 : 3)
										  : PlanetMap::Beside(side, cell, 0);
				if (across != ends || nodes[nodes[at].Next].Cell == beside) continue;
				// Whether water at `from` ever comes to `to`, which lies no higher.
				const auto comes = [&](uint32_t from, uint32_t to) {
					for (; from != NOWHERE; from = nodes[from].Next) {
						if (from == to) return true;
						if (surface(cells[nodes[from].Cell]) < surface(cells[nodes[to].Cell])) return false;
					}
					return false;
				};
				const uint32_t mine = nodes[at].Next, its = nodes[other].Next;
				if (surface(cells[beside]) >= surface(cells[nodes[mine].Cell]) && !comes(mine, other))
					nodes[other].Next = mine;
				else
					nodes[at].Next = its;
			}
		}

		for (uint32_t at = 0; at < nodes.size(); ++at) {
			Node &here = nodes[at];
			const double flow = std::max(PlanetMap::FlowOf(cells[here.Cell].Flow), LEAST_FLOW);
			here.Width = float(WidthOf(flow));
			here.Depth = float(DepthOf(flow));
			if (here.Next == NOWHERE) continue;
			uint32_t &main = nodes[here.Next].Main;
			// The larger goes on where two meet, and of two alike the one with the lower number.
			if (main == NOWHERE || cells[here.Cell].Flow > cells[nodes[main].Cell].Flow) main = at;
		}
		// Water of the sea or a lake is as wide as what comes into it.
		for (Node &here : nodes)
			if (here.Next == NOWHERE && here.Main != NOWHERE)
				here.Width = nodes[here.Main].Width, here.Depth = nodes[here.Main].Depth;

		// The grid of the map shows in ways that turn by an eighth. They are made round, and never so
		// far that two rivers beside each other meet.
		const double wide = made->Cell / radius;
		std::vector<PlanetPlace> old(nodes.size()), moved(nodes.size());
		for (size_t at = 0; at < nodes.size(); ++at)
			moved[at] = nodes[at].Way;
		for (int pass = 0; pass < 3; ++pass) {
			old = moved;
			for (size_t at = 0; at < nodes.size(); ++at) {
				const Node &here = nodes[at];
				if (here.Next == NOWHERE || here.Main == NOWHERE) continue;
				PlanetPlace to{};
				for (size_t axis = 0; axis < 3; ++axis)
					to[axis] =
						0.25 * old[here.Main][axis] + 0.5 * old[at][axis] + 0.25 * old[here.Next][axis];
				PlanetPlace off = Off(to, here.Way);
				const double far = std::sqrt(Dot(off, off)), most = 0.28 * wide;
				moved[at] = Unit(Plus(here.Way, off, far > most ? most / far : 1.0));
			}
		}
		// The land asks its map a little beside each place, so its valley is there and not here.
		for (size_t at = 0; at < nodes.size(); ++at) {
			PlanetPlace way = moved[at];
			for (int step = 0; step < 12; ++step)
				way = Unit(Plus(way, Off(moved[at], detail::Wavered(seed + 5, way, 1.0 / wide)), 0.6));
			nodes[at].Way = way;
		}
		// Metres across the narrowest way of a cell. Toward the corners of the cube they are smaller and
		// lie aslant.
		const auto across = [&](uint32_t cell) {
			std::array<PlanetPlace, 4> to;
			for (uint32_t way = 0; way < 4; ++way)
				to[way] = Off(map.WayOf(PlanetMap::Beside(side, cell, way)), map.WayOf(cell));
			double least = 1.0e300;
			for (size_t a = 0; a < 4; ++a)
				for (size_t b = 0; b < a; ++b) {
					const PlanetPlace turned = Cross(to[a], to[b]);
					const double wideA = Dot(to[a], to[a]), wideB = Dot(to[b], to[b]);
					const double area = Dot(turned, turned);
					if (area > 0.05 * wideA * wideB) least = std::min(least, area / std::max(wideA, wideB));
				}
			return std::sqrt(least) * radius;
		};
		for (Node &here : nodes) {
			// The map has valleys as wide as its cells, and the land between them is too smooth to
			// show those. This gives them back. A cell asks for the rivers of those beside it and no
			// further, and there the valley has to have ended.
			const double wished = (0.5 + 0.15 * detail::Step(5.0, 60.0, double(here.Width))) * made->Cell;
			here.Reach = float(std::min(wished, 0.85 * across(map.CellAt(here.Way))));
			made->Widest = std::max(made->Widest, double(here.Reach));
		}

		for (Node &here : nodes)
			if (here.Next != NOWHERE) {
				const double falls = double(under(here) - under(nodes[here.Next]));
				here.Swing = float(1.0 - 0.75 * detail::Step(0.004, 0.05, falls / made->Cell));
			}
		made->JoinAtNodes();
		made->JoinAcross(map);

		// Exactly onto the middle of the other, or it would end a little past it.
		for (uint32_t at = 0; at < nodes.size(); ++at) {
			Node &here = nodes[at];
			if (here.Into == NOWHERE) continue;
			Course mine, other;
			made->Trace(here.Into, other), made->Trace(at, mine);
			// A course that ends sooner has its points elsewhere, and so has one that is moved. Either
			// may come over sooner still.
			for (int tries = 0; tries < 12; ++tries) {
				Meeting met;
				if (made->Meet(mine, other, met) && met.End < 0.995f) {
					here.End *= met.End, here.There = met.There;
					here.Shift = {};
					made->Trace(at, mine);
				} else if (tries > 0)
					break;
				const double there = std::min(double(here.There) * POINTS, POINTS - 1.0e-6);
				const auto piece = uint32_t(there);
				const PlanetPlace &a = other.At[piece + 1], &b = other.At[piece + 2];
				for (size_t axis = 0; axis < 3; ++axis)
					here.Shift[axis] += float(
						detail::Mix(a[axis], b[axis], there - piece) - mine.At[POINTS + 1][axis] +
						(nodes[here.Into].Way[axis] - here.Way[axis]) * radius
					);
				made->Trace(at, mine);
			}
		}

		// What the land is where they go, half a metre less, by the part of a course that begins there. The
		// map does not know how it falls inside its cells, nor where it is low, and a river over either would
		// run on a dam. Every other one is asked, and those between where it matters, further down.
		std::vector<std::array<float, LEVELS>> lies(nodes.size());
		parallel::Jobs::For(nodes.size(), 128, [&](size_t begin, size_t end) {
			Course course;
			for (size_t at = begin; at < end; ++at) {
				std::array<float, LEVELS> &here = lies[at];
				here[0] = float(land(nodes[at].Way) - 0.5);
				if (nodes[at].Next == NOWHERE) continue;
				made->Trace(uint32_t(at), course);
				for (uint32_t part = 2; part < LEVELS; part += 2)
					here[part] = float(land(Unit(Plus(course.At[part + 1], nodes[at].Way, radius))) - 0.5);
			}
		});
		// How the land goes on after each course.
		std::vector<float> starts(nodes.size());
		for (size_t at = 0; at < nodes.size(); ++at)
			starts[at] = lies[at][0];
		for (size_t at = 0; at < nodes.size(); ++at)
			if (nodes[at].Next != NOWHERE)
				for (uint32_t part = 1; part < LEVELS; part += 2)
					lies[at][part] =
						0.5f * (lies[at][part - 1] +
								(part + 1 < LEVELS ? lies[at][part + 1] : starts[nodes[at].Next]));

		// No river reaches further than a cell, so whoever is near one is in or beside a cell it runs
		// through.
		constexpr size_t PART = 2'048;
		std::vector<std::vector<std::array<uint32_t, 2>>> found(nodes.size() / PART + 1);
		parallel::Jobs::For(found.size(), 1, [&](size_t begin, size_t end) {
			for (size_t part = begin; part < end; ++part) {
				Course course;
				std::vector<uint32_t> near;
				for (size_t at = part * PART; at < std::min((part + 1) * PART, nodes.size()); ++at) {
					if (nodes[at].Next == NOWHERE) continue;
					made->Trace(uint32_t(at), course);
					near.clear();
					uint32_t last = NOWHERE;
					for (uint32_t point = 0; point <= POINTS; point += 2) {
						const uint32_t cell =
							map.CellAt(Unit(Plus(course.At[point + 1], nodes[at].Way, radius)));
						if (cell == last) continue;
						last = cell;
						near.push_back(cell);
						for (uint32_t way = 0; way < 8; ++way)
							if (const uint32_t beside = PlanetMap::Beside(side, cell, way);
								beside != PlanetMap::NO_CELL)
								near.push_back(beside);
					}
					std::ranges::sort(near);
					near.erase(std::ranges::unique(near).begin(), near.end());
					for (const uint32_t cell : near)
						found[part].push_back({cell, uint32_t(at)});
				}
			}
		});
		std::vector<uint32_t> count(cells.size());
		for (const auto &rows : found)
			for (const auto &[cell, item] : rows)
				++count[cell];
		made->Wet.assign(cells.size() / 64 + 1, 0);
		made->Before.reserve(made->Wet.size());
		uint32_t sum = 0;
		for (uint32_t cell = 0; cell < cells.size(); ++cell) {
			if (cell % 64 == 0) made->Before.push_back(uint32_t(made->First.size()));
			if (count[cell] == 0) continue;
			made->Wet[cell / 64] |= uint64_t(1) << (cell % 64);
			made->First.push_back(sum);
			// From here on where its next one goes.
			sum += std::exchange(count[cell], sum);
		}
		made->First.push_back(sum);
		made->Items.resize(sum);
		for (const auto &rows : found)
			for (const auto &[cell, item] : rows)
				made->Items[count[cell]++] = item;

		// No faster than the waves on it: Grant 1997, "Critical flow constrains flow hydraulics in
		// mobile-bed streams".
		const auto speed = [&](const Node &here) {
			const double steep = std::max(double(here.Level - nodes[here.Next].Level), 0.0) / made->Cell;
			return float(std::min(0.4 + 5.0 * std::sqrt(steep), std::sqrt(9.81 * double(here.Depth))));
		};
		// From where they end upwards.
		std::vector<uint32_t> upwards;
		const auto fall = [&] {
			upwards.clear();
			std::vector<uint32_t> open;
			std::vector<uint8_t> known(nodes.size());
			for (uint32_t from = 0; from < nodes.size(); ++from) {
				open.push_back(from);
				while (!open.empty()) {
					const uint32_t at = open.back();
					Node &here = nodes[at];
					// What it runs into comes first. 1 is on the way being followed, 2 is done.
					if (known[at] == 0) {
						known[at] = 1;
						if (here.Next != NOWHERE && known[here.Next] == 0) open.push_back(here.Next);
						if (here.Into != NOWHERE && known[here.Into] == 0) open.push_back(here.Into);
						if (open.back() != at) continue;
					}
					open.pop_back();
					if (known[at] == 2) continue;
					known[at] = 2;
					upwards.push_back(at);
					const PlanetCell &cell = cells[here.Cell];
					const double level = surface(cell);
					if (here.Next == NOWHERE || still(cell)) {
						here.Level = here.Ends = here.Floor = float(level);
						if (here.Next == NOWHERE) continue;
						here.Floor =
							cells[nodes[here.Next].Cell].IsLake() ? here.Level : nodes[here.Next].Floor;
						here.Ends = std::min(nodes[here.Next].Level, here.Level);
						if (cell.IsLake()) here.Source = here.Level;
						// Still water has none, but what runs out of it has.
						here.Speed = here.Ends < here.Level ? speed(here) : 0.0f;
						continue;
					}
					const Node &next = nodes[here.Next];
					float end = next.Level;
					if (here.Into != NOWHERE) end = float(made->LevelAt(here.Into, double(here.There)));
					// A spring comes out of the land, with no valley yet.
					const float low = here.Main == NOWHERE ? lies[at][0] : std::min(under(here), lies[at][0]);
					here.Level = std::max(low, end);
					here.Ends = end;
					float on = here.Level;
					// The sea begins where the land ends and not where the course does. A river is down
					// there, or what is left of its way would hang over the coast.
					uint32_t parts = LEVELS;
					if (cells[next.Cell].IsSea())
						for (parts = 1; parts < LEVELS && lies[at][parts] > end;)
							++parts;
					for (uint32_t part = 1; part < LEVELS; ++part) {
						const float evenly =
							here.Level + (end - here.Level) * float(std::min(part, parts)) / float(parts);
						on = std::max(std::min({on, evenly, lies[at][part]}), end);
						const float share = (on - end) / std::max(here.Level - end, 1.0e-3f);
						here.Down[part - 1] = uint8_t(std::clamp(share, 0.0f, 1.0f) * 255.0f);
					}
					here.Floor = still(cells[next.Cell]) ? next.Level : next.Floor;
					here.Speed = speed(here);
				}
			}
		};
		fall();

		// One that comes to a larger one goes down the sides of its valley, which the land did not have
		// till now.
		std::vector<uint8_t> comes(nodes.size());
		for (uint32_t at = 0; at < nodes.size(); ++at) {
			if (nodes[at].Next == NOWHERE || (nodes[nodes[at].Next].Main == at && nodes[at].Into == NOWHERE))
				continue;
			comes[at] = 1;
			if (nodes[at].Main != NOWHERE) comes[nodes[at].Main] = 1;
		}
		parallel::Jobs::For(nodes.size(), 128, [&](size_t begin, size_t end) {
			Course course;
			for (size_t at = begin; at < end; ++at) {
				const Node &here = nodes[at];
				if (here.Next == NOWHERE) continue;
				bool traced = false;
				const auto trace = [&] {
					if (!std::exchange(traced, true)) made->Trace(uint32_t(at), course);
				};
				const auto wayAt = [&](const PlanetPlace &place) {
					return Unit(Plus(place, here.Way, radius));
				};
				std::array<float, LEVELS> &lie = lies[at];
				if (comes[at] != 0)
					for (uint32_t part = 0; part < LEVELS; ++part) {
						trace();
						const PlanetPlace way = wayAt(course.At[part + 1]);
						double low = double(lie[part]) + 0.5;
						made->EachNear(way, map.CellAt(way), made->Widest, [&](const Near &near) {
							if (near.Node == at) return;
							const double out = detail::Step(0.0, 1.0, std::max(near.Away, 0.0) / near.Reach);
							low = std::min(low, near.Surface + 0.1 + std::max(low - near.Surface, 0.0) * out);
						});
						lie[part] = float(low - 0.5);
					}
				// Each part goes no higher than the lowest land on its way, that beside its water too. Most
				// rivers lie so deep in their valley that nobody has to look.
				float steps = 0.0f;
				for (uint32_t part = 1; part < LEVELS; ++part)
					steps = std::max(steps, std::abs(lie[part] - lie[part - 1]));
				const float beside = std::min(1.0f + 1.5f * steps, UNSEEN_LAND);
				for (uint32_t part = 0; part < LEVELS; ++part) {
					const float ahead = part + 1 < LEVELS ? lie[part + 1] : starts[here.Next];
					// A cliff may lie anywhere between two places. There are none but by the sea.
					const bool coast = double(std::min(lie[part], ahead)) < made->Sea + COAST;
					const float unseen = coast ? std::abs(ahead - lie[part]) : 0.0f;
					float &low = lie[part];
					low = std::min(low, ahead);
					const auto level = float(made->LevelAt(uint32_t(at), double(part) / LEVELS));
					// Nor does one that is down already go any lower.
					if (level < low - unseen - beside || level < here.Floor + 0.01f) continue;
					trace();
					const PlanetPlace &from = course.At[part + 1], &to = course.At[part + 2];
					const PlanetPlace aside = Unit(Cross(here.Way, Off(to, from)));
					const double bank = 0.5 * course.Width[part] + 10.0;
					const auto places = std::span(BESIDE_COURSE);
					for (const auto &[share, side] :
						 coast ? places : places.subspan(part % 2, 1 + part % 2)) {
						const PlanetPlace on = Plus(from, Off(to, from), share);
						low = std::min(low, float(land(wayAt(Plus(on, aside, side * bank))) - 0.5));
					}
				}
			}
		});
		// Where the land is lower than what comes after it, water cuts through that and does not stand on a
		// dam.
		for (const uint32_t at : upwards | std::views::reverse) {
			const Node &here = nodes[at];
			if (here.Next == NOWHERE || still(cells[here.Cell])) continue;
			const float low = *std::ranges::min_element(lies[at]) + 0.6f;
			const auto part = std::min(uint32_t(double(here.There) * LEVELS), LEVELS - 1);
			float &on = here.Into != NOWHERE ? lies[here.Into][part] : lies[here.Next][0];
			on = std::min(on, low);
		}
		fall();

		// As far as the land round a lake knows of it.
		for (int cellsOn = 0; cellsOn < 3; ++cellsOn) {
			std::vector<std::array<uint32_t, 2>> on;
			for (uint32_t at = 0; at < nodes.size(); ++at)
				if (const uint32_t next = nodes[at].Next;
					next != NOWHERE && nodes[next].Next != NOWHERE && nodes[at].Source > nodes[next].Source &&
					nodes[next].Main == at && !still(cells[nodes[next].Cell]))
					on.push_back({next, at});
			for (const auto &[next, at] : on)
				nodes[next].Source = nodes[at].Source;
		}

		// What threads kept of it so far is from before its levels were settled.
		made->Name = names.fetch_add(1, std::memory_order_relaxed);
		nodes.shrink_to_fit();
		return made;
	}

	bool PlanetRivers::Meet(const Course &mine, const Course &other, Meeting &out) const {
		const PlanetPlace &up = Held[mine.Node].Way;
		const PlanetPlace turned = Off(Held[other.Node].Way, up);
		const PlanetPlace apart = Off(Plus(other.Middle, turned, Radius), mine.Middle);
		const double most = mine.Round + other.Round;
		if (Dot(apart, apart) > most * most) return false;
		std::array<PlanetPlace, POINTS + 1> its;
		for (uint32_t point = 0; point <= POINTS; ++point)
			its[point] = Plus(other.At[point + 1], turned, Radius);
		// Inside its water, a little off the middle.
		const double inside = 0.35 * double(Held[other.Node].Width);
		// Finer than its points, or a narrow one could be stepped over.
		constexpr uint32_t STEPS = POINTS * 2;
		PlanetPlace before = mine.At[1];
		for (uint32_t step = 0; step <= STEPS; ++step) {
			if (float(step) / STEPS > out.End) return false;
			const uint32_t point = step / 2;
			PlanetPlace place = mine.At[point + 1];
			if (step % 2 != 0) {
				const PlanetPlace &on = mine.At[point + 2];
				for (size_t axis = 0; axis < 3; ++axis)
					place[axis] = 0.5 * (place[axis] + on[axis]);
			}
			double nearest = inside * inside, there = -1.0, at = step;
			bool over = false;
			for (uint32_t piece = 0; piece < POINTS; ++piece) {
				const PlanetPlace &a = its[piece];
				const PlanetPlace along = Off(its[piece + 1], a), off = Off(place, a);
				const double square = std::max(Dot(along, along), 1.0e-9);
				const double share = std::clamp(Dot(off, along) / square, 0.0, 1.0);
				const PlanetPlace left = Plus(off, along, -share);
				if (const double far = Dot(left, left); !over && far < nearest)
					nearest = far, there = piece + share, at = step;
				if (step == 0) continue;
				// Or it has come over to the other side since the step before.
				const PlanetPlace aside = Cross(up, along);
				const double now = Dot(off, aside), then = Dot(Off(before, a), aside);
				if ((now < 0.0) == (then < 0.0)) continue;
				const double part = then / (then - now);
				const PlanetPlace where = Plus(before, Off(place, before), part);
				// Some more than the piece, for on a ball two pieces leave a slit between them.
				const double on = Dot(Off(where, a), along) / square;
				if (on >= -0.02 && on <= 1.02 && (!over || step - 1 + part < at))
					there = piece + on, at = step - 1 + part, over = true;
			}
			if (there >= 0.0 && float(at / STEPS) < out.End) {
				out = {other.Node, float(at / STEPS), float(std::clamp(there / POINTS, 0.0, 1.0))};
				return true;
			}
			before = place;
		}
		return false;
	}

	void PlanetRivers::Endings(std::vector<uint32_t> &first, std::vector<uint32_t> &ending) const {
		first.assign(Held.size() + 1, 0), ending.assign(Held.size(), 0);
		for (const Node &node : Held)
			if (node.Next != NOWHERE) ++first[node.Next + 1];
		for (size_t at = 1; at < first.size(); ++at)
			first[at] += first[at - 1];
		std::vector<uint32_t> next(first.begin(), first.end() - 1);
		for (uint32_t at = 0; at < Held.size(); ++at)
			if (Held[at].Next != NOWHERE) ending[next[Held[at].Next]++] = at;
	}

	void PlanetRivers::JoinAtNodes() {
		std::vector<uint32_t> first, ending;
		Endings(first, ending);
		// Each looks at whole courses alone, so it does not matter who is first.
		std::vector<Meeting> meetings(Held.size());
		const auto look = [&](uint32_t from, Course &mine, Course &other) {
			const Node &here = Held[from];
			if (here.Next == NOWHERE || Held[here.Next].Main == from) return;
			Trace(from, mine);
			const auto against = [&](uint32_t into) {
				Trace(into, other);
				Meet(mine, other, meetings[from]);
			};
			// The larger ones here, and of those that are no main one all with a lower number.
			if (Held[here.Next].Next != NOWHERE) against(here.Next);
			for (uint32_t at = first[here.Next]; at < first[here.Next + 1]; ++at)
				if (const uint32_t into = ending[at]; into == Held[here.Next].Main || into < from)
					against(into);
		};
		parallel::Jobs::For(Held.size(), 512, [&](size_t begin, size_t end) {
			Course mine, other;
			for (size_t at = begin; at < end; ++at)
				look(uint32_t(at), mine, other);
		});
		for (size_t at = 0; at < Held.size(); ++at)
			if (const Meeting &met = meetings[at]; met.Into != NOWHERE)
				Held[at].Into = met.Into, Held[at].End = met.End,
				Held[at].There = std::min(met.There / meetings[met.Into].End, 1.0f);
	}

	void PlanetRivers::JoinAcross(const PlanetMap &map) {
		// By the cells they go through: two that cross are in one of them both.
		constexpr size_t MOST = 8;
		std::vector<std::array<uint32_t, 2>> through(Held.size() * MOST, {NOWHERE, NOWHERE});
		parallel::Jobs::For(Held.size(), 512, [&](size_t begin, size_t end) {
			Course course;
			for (size_t at = begin; at < end; ++at) {
				if (Held[at].Next == NOWHERE) continue;
				Trace(uint32_t(at), course);
				size_t count = 0;
				for (uint32_t point = 0; point <= POINTS && count < MOST; ++point) {
					const uint32_t cell = map.CellAt(Unit(Plus(course.At[point + 1], Held[at].Way, Radius)));
					if (count == 0 || through[at * MOST + count - 1][0] != cell)
						through[at * MOST + count++] = {cell, uint32_t(at)};
				}
			}
		});
		std::erase(through, std::array{NOWHERE, NOWHERE});
		std::ranges::sort(through);
		std::vector<std::array<uint32_t, 2>> pairs;
		for (size_t begin = 0; begin < through.size();) {
			size_t end = begin + 1;
			while (end < through.size() && through[end][0] == through[begin][0])
				++end;
			for (size_t one = begin; one < end; ++one)
				for (size_t two = one + 1; two < end; ++two) {
					const uint32_t a = through[one][1], b = through[two][1];
					if (a != b && Held[a].Next != b && Held[b].Next != a && Held[a].Next != Held[b].Next)
						pairs.push_back({a, b});
				}
			begin = end;
		}
		std::ranges::sort(pairs);
		pairs.erase(std::ranges::unique(pairs).begin(), pairs.end());
		std::vector<uint8_t> meet(pairs.size());
		parallel::Jobs::For(pairs.size(), 512, [&](size_t begin, size_t end) {
			Course one, two;
			for (size_t at = begin; at < end; ++at) {
				if (at == begin || pairs[at][0] != pairs[at - 1][0]) Trace(pairs[at][0], one);
				Trace(pairs[at][1], two);
				Meeting met;
				meet[at] = Meet(one, two, met) ? 1 : 0;
			}
		});
		// They are few, for the map has none: only where the land asks it far beside a place.
		const auto comes = [&](uint32_t from, uint32_t to) {
			for (; from != NOWHERE; from = Held[from].Into != NOWHERE ? Held[from].Into : Held[from].Next)
				if (from == to) return true;
			return false;
		};
		for (size_t at = 0; at < pairs.size(); ++at) {
			if (meet[at] == 0) continue;
			uint32_t mine = pairs[at][0], other = pairs[at][1];
			if (Held[mine].Width > Held[other].Width) std::swap(mine, other);
			if (comes(other, mine)) std::swap(mine, other);
			// One of them runs into the other already, which is as far as it goes.
			if (comes(other, mine)) continue;
			Course one, two;
			Trace(mine, one), Trace(other, two);
			Meeting met{.End = Held[mine].End};
			if (!Meet(one, two, met)) continue;
			Node &here = Held[mine];
			// What it was traced to is `End` of its whole way.
			here.Into = met.Into, here.End *= met.End, here.There = met.There;
			if (Held[here.Next].Main == mine) Held[here.Next].Main = NOWHERE;
		}
	}

	std::span<const uint32_t> PlanetRivers::Beside(uint32_t cell) const {
		if (cell / 64 >= Wet.size()) return {};
		const uint64_t word = Wet[cell / 64], bit = uint64_t(1) << (cell % 64);
		if ((word & bit) == 0) return {};
		const size_t at = Before[cell / 64] + size_t(std::popcount(word & (bit - 1)));
		return std::span(Items).subspan(First[at], First[at + 1] - First[at]);
	}

	double PlanetRivers::FallsOf(uint32_t node) const {
		const Node &here = Held[node];
		if (Held[here.Next].Main == node && here.Into == NOWHERE) return 1.0;
		// One that runs into a larger one is as high as that from its edge on.
		const Node &larger = Held[here.Into != NOWHERE ? here.Into : here.Next];
		const double wide = 2.0 * double(larger.Width + here.Width) / (double(here.End) * Cell);
		// At one of its points, or it would be down only at the next.
		return std::floor((1.0 - std::min(wide, 0.5)) * POINTS) / POINTS;
	}

	double PlanetRivers::LevelAt(uint32_t node, double share) const {
		const Node &here = Held[node];
		const double falls = FallsOf(node);
		const auto left = [&](uint32_t point) {
			const double at = std::min(double(point) / (falls * POINTS), 1.0) * LEVELS;
			const auto part = std::min(uint32_t(at), LEVELS - 1);
			const auto down = [&](uint32_t level) {
				return level == 0 ? 1.0 : level == LEVELS ? 0.0 : here.Down[level - 1] * (1.0 / 255.0);
			};
			return detail::Mix(down(part), down(part + 1), at - part);
		};
		// Straight from point to point, as its water is drawn. Where it falls steeply the bed would come
		// through that otherwise.
		const double at = std::clamp(share, 0.0, 1.0) * POINTS;
		const auto point = std::min(uint32_t(at), POINTS - 1);
		return detail::Mix(
			double(here.Ends), double(here.Level), detail::Mix(left(point), left(point + 1), at - point)
		);
	}

	void PlanetRivers::Trace(uint32_t from, Course &out) const {
		const Node &here = Held[from], &next = Held[here.Next];
		out.Of = Name;
		out.Node = from;
		out.Floor = here.Floor, out.Source = here.Source;
		// A spring has no valley above it, and where one comes to a larger one it is in the valley of
		// that.
		out.Reaches = {
			double(here.Reach) * (here.Main == NOWHERE ? 0.12 : 1.0),
			next.Main == from && here.Into == NOWHERE ? double(next.Reach) : 0.75 * double(here.Reach)
		};
		out.Reach = std::max(out.Reaches[0], out.Reaches[1]);
		const auto metres = [&](const PlanetPlace &way) {
			const PlanetPlace off = Off(way, here.Way);
			return PlanetPlace{off[0] * Radius, off[1] * Radius, off[2] * Radius};
		};
		// The points of one part of a river, without the bends that are smaller than a cell of the map.
		const auto lay = [&](uint32_t node, double t) {
			const Node &one = Held[node], &two = Held[one.Next];
			const PlanetPlace b = metres(one.Way), c = metres(two.Way);
			const PlanetPlace a = one.Main != NOWHERE ? metres(Held[one.Main].Way) : Past(b, c);
			// One that ends in a larger one comes to it straight, or it would cross what comes there too.
			const PlanetPlace d =
				two.Main == node && two.Next != NOWHERE ? metres(Held[two.Next].Way) : Past(c, b);
			PlanetPlace at{}, along{};
			for (size_t axis = 0; axis < 3; ++axis) {
				const double first = c[axis] - a[axis];
				const double second = 2.0 * a[axis] - 5.0 * b[axis] + 4.0 * c[axis] - d[axis];
				const double third = 3.0 * b[axis] - a[axis] - 3.0 * c[axis] + d[axis];
				at[axis] = 0.5 * (2.0 * b[axis] + t * (first + t * (second + t * third)));
				along[axis] = first + t * (2.0 * second + t * 3.0 * third);
			}
			// Bends come every 7 to 12 widths of a river: Leopold and Wolman, "River channel
			// patterns", USGS Professional Paper 282-B. Those of a brook would be shorter than its
			// points can follow. Longer ones lead it round what the map does not know of.
			const PlanetPlace place = Plus(at, here.Way, Radius);
			const auto bend = [&](uint64_t which, double wave, double most) {
				const double by = 2.0 / wave;
				const double swing =
					detail::Noise(Seed + which, place[0] * by, place[1] * by, place[2] * by) * 1.6;
				return std::clamp(swing, -1.0, 1.0) * most;
			};
			const double held = detail::Step(0.0, 0.35, t) * (1.0 - detail::Step(0.65, 1.0, t));
			const double wave = std::max(9.0 * double(one.Width), 6.0 * Cell / POINTS);
			const double swing =
				(bend(7, wave, std::min(0.24 * wave, 0.07 * Cell)) * double(one.Swing) +
				 bend(8, 0.9 * Cell, 0.13 * Cell) * (0.4 + 0.6 * double(one.Swing)));
			const PlanetPlace aside = Unit(Cross(here.Way, along));
			// Back on the ball, for a cell of a small one is wide enough to cut metres off it.
			return metres(Unit(Plus(Plus(at, aside, swing * held), here.Way, Radius)));
		};
		for (uint32_t point = 0; point <= POINTS; ++point) {
			const double t = double(point) / POINTS;
			out.At[point + 1] = lay(from, t * double(here.End));
			for (size_t axis = 0; axis < 3; ++axis)
				out.At[point + 1][axis] += double(here.Shift[axis]) * t * t;
			out.Level[point] = LevelAt(from, t);
			out.Width[point] = detail::Mix(double(here.Width), double(next.Width), t);
			out.Depth[point] = detail::Mix(double(here.Depth), double(next.Depth), t);
			out.Speed[point] = detail::Mix(double(here.Speed), double(next.Speed), t);
		}
		// One that ends in a larger one keeps its own width up to there.
		if (next.Main != from)
			for (uint32_t point = 0; point <= POINTS; ++point)
				out.Width[point] = double(here.Width), out.Depth[point] = double(here.Depth),
				out.Speed[point] = double(here.Speed);
		// A spring starts as a trickle.
		if (here.Main == NOWHERE)
			for (uint32_t point = 0; point < POINTS / 2; ++point) {
				const double share = 0.4 + 0.6 * double(point) / (POINTS / 2);
				out.Width[point] *= share, out.Depth[point] *= share;
			}
		out.At[0] = here.Main != NOWHERE && Held[here.Main].Into == NOWHERE
						? lay(here.Main, 1.0 - 1.0 / POINTS)
						: Past(out.At[1], out.At[2]);
		out.At[POINTS + 2] = next.Main == from && here.Into == NOWHERE && next.Next != NOWHERE
								 ? lay(here.Next, double(next.End) / POINTS)
								 : Past(out.At[POINTS + 1], out.At[POINTS]);
		out.Climbs =
			here.Main == NOWHERE
				? 0.0
				: std::max(LevelAt(here.Main, 1.0 - 1.0 / POINTS) - double(here.Level), 0.0) * POINTS / Cell;
		out.Bulge = 0.0;
		out.Middle = out.At[POINTS / 2 + 1];
		out.Round = 0.0;
		for (uint32_t point = 0; point <= POINTS; ++point) {
			const PlanetPlace &at = out.At[point + 1];
			const PlanetPlace off = Off(at, out.Middle);
			out.Round = std::max(out.Round, std::sqrt(Dot(off, off)) + 0.5 * out.Width[point]);
			const PlanetPlace bend = Plus(Plus(out.At[point], out.At[point + 2], 1.0), at, -2.0);
			out.Bulge = std::max(out.Bulge, 0.125 * std::sqrt(Dot(bend, bend)));
		}
		// The curve between two points leaves their line by about an eighth of its bend.
		out.Bulge = 1.5 * out.Bulge + 0.05;
		out.Round += out.Bulge;
	}

	const PlanetRivers::Course &PlanetRivers::CourseOf(uint32_t node) const {
		// Whoever walks over the ground asks for the same few again and again.
		constexpr size_t KEPT = 256;
		thread_local std::vector<Course> kept(KEPT);
		Course &held = kept[(node * 0x9e3779b1u) >> 24];
		if (held.Of != Name || held.Node != node) Trace(node, held);
		return held;
	}

	std::array<PlanetRivers::Point, PlanetRivers::POINTS + 1> PlanetRivers::PointsFrom(uint32_t node) const {
		const Course &course = CourseOf(node);
		std::array<Point, POINTS + 1> out;
		for (uint32_t point = 0; point <= POINTS; ++point)
			out[point] = {
				Unit(Plus(course.At[point + 1], Held[node].Way, Radius)),
				course.Level[point],
				course.Width[point],
				course.Depth[point],
				course.Speed[point]
			};
		return out;
	}

	template <class F>
	void PlanetRivers::EachNear(const PlanetPlace &way, uint32_t cell, double within, F &&with) const {
		const std::span<const uint32_t> beside = Beside(cell);
		if (beside.empty()) return;
		// The bends of the banks at this place, asked for once: some hundred metres long, some dozen, and a
		// few.
		std::array<double, 3> bends{};
		bool bent = false;
		// The share of `half` metres that the bed has of them. Short bends are a few steps deep at any
		// river, or ground whose cells are metres wide would have teeth there.
		const auto narrowing = [&bends](double half) {
			const double some = std::min(0.1, 1.5 / half), fine = std::min(0.06, 0.25 / half);
			return 0.84 + (0.16 - some - fine) * bends[0] + some * bends[1] + fine * bends[2];
		};
		for (const uint32_t node : beside) {
			const PlanetPlace turned = Off(way, Held[node].Way);
			const PlanetPlace at{turned[0] * Radius, turned[1] * Radius, turned[2] * Radius};
			const Course &course = CourseOf(node);
			const PlanetPlace to = Off(at, course.Middle);
			const double most = course.Round + std::min(within, course.Reach);
			if (Dot(to, to) > most * most) continue;

			// The nearest piece by its straight line, and then all whose curve may be nearer.
			std::array<double, POINTS> away, share;
			double least = 1.0e300;
			for (uint32_t piece = 0; piece < POINTS; ++piece) {
				const PlanetPlace &from = course.At[piece + 1];
				const PlanetPlace along = Off(course.At[piece + 2], from), off = Off(at, from);
				share[piece] = std::clamp(Dot(off, along) / std::max(Dot(along, along), 1.0e-9), 0.0, 1.0);
				const PlanetPlace left = Plus(off, along, -share[piece]);
				away[piece] = std::sqrt(Dot(left, left));
				least = std::min(least, away[piece]);
			}
			if (least > 0.5 * std::max(course.Width.front(), course.Width.back()) + within + course.Bulge)
				continue;
			// Behind its first point the land is as high as the river that comes down to it there. The valley
			// of a steep one would dig away what holds that otherwise.
			double behind = 0.0;
			if (course.Climbs > 0.0 && share[0] <= 0.0) {
				const PlanetPlace along = Off(course.At[2], course.At[1]);
				behind = -Dot(Off(at, course.At[1]), along) / std::sqrt(std::max(Dot(along, along), 1.0e-9)) *
						 course.Climbs;
			}
			const auto levelOn = [&](uint32_t piece, double t) {
				return detail::Mix(course.Level[piece], course.Level[piece + 1], t) +
					   (piece == 0 ? behind : 0.0);
			};
			Near best{};
			double nearest = 1.0e300, nearReach = 0.0;
			// How far the place counts as off the river as a whole, and not beside its water.
			// Its bends leave the straight lines by `Bulge`.
			const double apart = detail::Step(
				3.0 + course.Bulge,
				20.0 + 3.0 * course.Bulge,
				least - 0.5 * std::max(course.Width.front(), course.Width.back())
			);
			if (apart < 1.0 && !bent) {
				bent = true;
				const double x = way[0] * Radius, y = way[1] * Radius, z = way[2] * Radius;
				bends = {
					detail::Noise(Seed + 5, x / 130.0, y / 130.0, z / 130.0),
					detail::Noise(Seed + 1, x / 22.0, y / 22.0, z / 22.0),
					detail::Noise(Seed + 2, x / 6.0, y / 6.0, z / 6.0)
				};
			}
			if (apart < 1.0)
				for (uint32_t piece = 0; piece < POINTS; ++piece) {
					if (away[piece] > least + 2.0 * course.Bulge) continue;
					const PlanetPlace &a = course.At[piece], &b = course.At[piece + 1];
					const PlanetPlace &c = course.At[piece + 2], &d = course.At[piece + 3];
					PlanetPlace one{}, two{}, three{};
					for (size_t axis = 0; axis < 3; ++axis) {
						one[axis] = 0.5 * (c[axis] - a[axis]);
						two[axis] = 0.5 * (2.0 * a[axis] - 5.0 * b[axis] + 4.0 * c[axis] - d[axis]);
						three[axis] = 0.5 * (3.0 * b[axis] - a[axis] - 3.0 * c[axis] + d[axis]);
					}
					const PlanetPlace off = Off(at, b);
					const auto left = [&](double t) {
						PlanetPlace out;
						for (size_t axis = 0; axis < 3; ++axis)
							out[axis] = off[axis] - t * (one[axis] + t * (two[axis] + t * three[axis]));
						return out;
					};
					const auto runs = [&](double t) {
						PlanetPlace out;
						for (size_t axis = 0; axis < 3; ++axis)
							out[axis] = one[axis] + t * (2.0 * two[axis] + t * 3.0 * three[axis]);
						return out;
					};
					double t = share[piece];
					for (int step = 0; step < 3; ++step) {
						const PlanetPlace along = runs(t);
						t = std::clamp(
							t + Dot(left(t), along) / std::max(Dot(along, along), 1.0e-9), 0.0, 1.0
						);
					}
					const PlanetPlace rest = left(t);
					const double far = std::sqrt(Dot(rest, rest));
					if (far >= nearest) continue;
					nearest = far;
					const double half = 0.5 * detail::Mix(course.Width[piece], course.Width[piece + 1], t);
					const double narrow = narrowing(half);
					best.Half = half * narrow;
					best.Away = far - best.Half;
					best.Spare = best.Half * (1.0 / narrow - 1.0);
					best.Narrow = narrow;
					best.Surface = levelOn(piece, t);
					best.Depth = detail::Mix(course.Depth[piece], course.Depth[piece + 1], t);
					best.Speed = detail::Mix(course.Speed[piece], course.Speed[piece + 1], t);
					nearReach = detail::Mix(course.Reaches[0], course.Reaches[1], (piece + t) / POINTS);
					const double beyond = far / std::max(best.Half, 1.0e-3);
					best.Bed = best.Surface - best.Depth * (1.0 - beyond * beyond);
					best.Along = runs(t);
				}
			// Further than a bend is round there is no one nearest place on the curve. The land there takes
			// from every piece that is about as near, or it would have a step where another becomes the
			// nearest, and a crease inside each bend.
			if (apart > 0.0) {
				const double soft = 0.25 * least + 0.01;
				// What the bends of the bank are about, which the sides of a valley know nothing of.
				constexpr double PLAIN = 0.92;
				double sum = 0.0, level = 0.0, reach = 0.0, half = 0.0, off = 0.0;
				uint32_t closest = 0;
				for (uint32_t piece = 0; piece < POINTS; ++piece) {
					const double weight = 1.0 - (away[piece] - least) / soft;
					if (weight <= 0.0) continue;
					if (away[piece] < away[closest]) closest = piece;
					const double much = weight * weight, t = share[piece];
					sum += much, off += much * away[piece];
					level += much * levelOn(piece, t);
					half += much * detail::Mix(course.Width[piece], course.Width[piece + 1], t);
					reach += much * (piece + t);
				}
				off /= sum;
				half *= 0.5 / sum * PLAIN;
				if (apart >= 1.0) {
					const double t = share[closest];
					best.Narrow = PLAIN;
					best.Depth = detail::Mix(course.Depth[closest], course.Depth[closest + 1], t);
					best.Speed = detail::Mix(course.Speed[closest], course.Speed[closest + 1], t);
					best.Bed = level / sum - best.Depth;
					best.Along = Off(course.At[closest + 2], course.At[closest + 1]);
				}
				best.Surface = detail::Mix(best.Surface, level / sum, apart);
				best.Half = detail::Mix(best.Half, half, apart);
				best.Narrow = detail::Mix(best.Narrow, PLAIN, apart);
				best.Spare = best.Half * (1.0 / best.Narrow - 1.0);
				best.Away = detail::Mix(best.Away, off - half, apart);
				nearReach = detail::Mix(
					nearReach, detail::Mix(course.Reaches[0], course.Reaches[1], reach / sum / POINTS), apart
				);
			}
			best.Node = node, best.Fall = (course.Level.front() - course.Level.back()) / Cell;
			best.Floor = course.Floor, best.Source = course.Source;
			best.Reach = nearReach;
			if (best.Away <= within) with(best);
		}
	}

	bool PlanetRivers::At(const PlanetPlace &way, uint32_t cell, double within, PlanetRiver &out) const {
		bool any = false;
		// Where waters meet, their levels run into each other.
		double levels = 0.0, weights = 0.0;
		EachNear(way, cell, std::min(within, Widest), [&](const Near &near) {
			if (near.Away < 0.0) {
				const double weight = near.Away * near.Away;
				levels += weight * near.Surface, weights += weight;
			}
			if (any && near.Away >= out.Away) return;
			any = true;
			out = {
				near.Away, near.Surface, near.Bed, near.Along, near.Speed, near.Half, near.Depth, near.Source
			};
		});
		if (!any) return false;
		if (weights > 0.0) out.Surface = levels / weights;
		out.Along = Unit(out.Along);
		return true;
	}

	double PlanetRivers::Carve(
		const PlanetPlace &way, uint32_t cell, double land, double rock, double steep, const PlanetLake &lake
	) const {
		using detail::Mix, detail::Step;
		// Hard rock on a slope is cut to a gorge, and everything else lies back.
		const double hard = Step(0.45, 0.8, rock) * Step(0.08, 0.35, steep);
		const double level = 1.0 - Step(0.01, 0.08, steep);
		// How much there is a lake, and what holds it.
		const double about = Step(0.0, 0.08, lake.Share);
		const double rimmed = lake.Share > 0.0 ? lake.Level + 0.4 - 200.0 * (1.0 - about) : -1.0e300;
		bool wet = false;
		double bed = 1.0e300, over = 1.0e300;
		// The valley each river makes, and how far that is over the lowest it may be there.
		struct Valley {
			double Ground, Room;
		};
		std::array<Valley, 16> valleys;
		size_t cuts = 0;
		double wander = 0.0;
		bool asked = false;
		// The least the ground is beside a river, so that no lower place near by lets its water out.
		struct Lip {
			double Rise, Stands;
		};
		std::array<Lip, 16> lips;
		size_t held = 0;
		EachNear(way, cell, Widest, [&](const Near &near) {
			// Where it comes to the still water it ends in, or out of a lake, land may lie lower than its
			// surface. There is a sea wherever that is under it, and of a lake we know where it is.
			const double still = near.Floor > Sea + 0.01 ? about : 1.0;
			const double stands = (1.0 - still * (1.0 - Step(0.0, 0.8, near.Surface - near.Floor) *
															Step(-6.0, 0.0, land - near.Floor))) *
								  (near.Source < near.Surface - 1.0
									   ? 1.0
									   : 1.0 - about * (1.0 - Step(0.0, 0.8, near.Source - near.Surface)));
			if (near.Away < 0.0) {
				bed = std::min(bed, land < near.Bed ? Mix(land, near.Bed, stands) : near.Bed);
				over = std::min(over, near.Surface);
				wet = true;
				return;
			}
			// Up out of the water, then nearly level, from a hand's width where the stream is wide to
			// a step of a metre where it is narrow.
			const double closed = 1.0 - near.Narrow, rim = Step(0.0, 1.5, near.Away);
			const double bank = near.Surface + (0.12 + 7.0 * closed * closed) * rim + 0.03 * near.Away;
			over = std::min(over, bank + 3.0 * near.Away);
			const double least =
				std::abs(near.Source - lake.Level) < 0.01 ? -1.0e300 : std::min(rimmed, land);
			if (land > bank && near.Away < near.Reach) {
				if (!asked) {
					asked = true;
					const double x = way[0] * Radius, y = way[1] * Radius, z = way[2] * Radius;
					wander = 0.9 * detail::Noise(Seed + 3, x / 740.0, y / 740.0, z / 740.0) +
							 0.4 * detail::Noise(Seed + 4, x / 270.0, y / 270.0, z / 270.0);
				}
				// A plain the river floods, on level land some times its width, and then sides that are
				// the steeper the further. What stands higher keeps some of its own shape.
				const double wide = near.Reach * (1.0 - 0.6 * hard);
				const double flat = level * (1.0 - Step(0.004, 0.04, near.Fall));
				const double plain = std::min(near.Half * (1.0 + 4.0 * flat) * (1.0 - hard), 0.3 * wide);
				double out = std::clamp((near.Away - plain) / (wide - plain), 0.0, 1.0);
				out += wander * out * (1.0 - out);
				const double shown = Step(0.0, 1.0, out) * (1.0 - 0.35 * hard) + 0.35 * hard * out;
				const double foot = std::max(bank, least);
				const double ground = std::max(bank + (land - bank) * shown, least);
				if (ground < land && cuts < valleys.size()) valleys[cuts++] = {ground, ground - foot};
			}
			// It falls ever steeper, so that nothing is left of it where the river is no longer asked.
			const double left = 1.0 - near.Away / near.Reach;
			if (left <= 0.01) return;
			const double rise = near.Surface + 0.1 * std::min(near.Away * 2.0, 1.0) -
								0.5 * std::max(near.Away - near.Spare - 1.5, 0.0) / (left * left);
			if (held < lips.size()) lips[held++] = {rise, stands};
		});
		if (wet) return std::min(bed, over);
		double cut = land;
		for (size_t at = 0; at < cuts; ++at)
			cut = std::min(cut, valleys[at].Ground);
		// The land between two valleys is rounded off, or it would be a crest as sharp as a knife. All of
		// this is a sum over them alike and goes to nothing where one begins or is at its foot. Whatever
		// asks for the lowest leaves a groove along the crest, where another becomes that.
		if (cuts > 1) {
			double cubes = 0.0, squares = 0.0, tight = 0.0;
			for (size_t at = 0; at < cuts; ++at) {
				const auto &[ground, room] = valleys[at];
				const double deep = land - ground;
				cubes += deep * deep * deep, squares += deep * deep;
			}
			const double most = cubes / squares;
			for (size_t at = 0; at < cuts; ++at) {
				const auto &[ground, room] = valleys[at];
				const double deep = land - ground, all = deep + room, share = 2.0 * all / (all + most);
				tight += share * share * share * deep / (all * (room * room + 1.0e-6));
			}
			const double round = 0.8 / std::sqrt(tight + 1.0 / (most * most + 1.0e-6));
			if (round > 1.0e-3) {
				double less = -0.25 * round;
				for (size_t at = 0; at < cuts; ++at) {
					const double much = std::max(round - (valleys[at].Ground - cut), 0.0);
					less += 0.25 * much * much / round;
				}
				cut -= std::min(less, round);
			}
		}
		double height = cut;
		for (size_t at = 0; at < held; ++at)
			if (lips[at].Rise > cut) height = std::max(height, Mix(cut, lips[at].Rise, lips[at].Stands));
		return std::min(height, over);
	}

	size_t PlanetRivers::Bytes() const {
		const auto of = [](const auto &rows) { return rows.capacity() * sizeof(rows[0]); };
		return of(Held) + of(Wet) + of(Before) + of(First) + of(Items);
	}
}
