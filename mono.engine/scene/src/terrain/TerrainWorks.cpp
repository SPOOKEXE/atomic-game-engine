// See `engine/scene/terrain/TerrainWorks.hpp`.
//
// Every machine must come to the same bits, so this file uses `+ - * /`, `floor` and the
// square root alone. `CMakeLists.txt` keeps the compiler from fusing its products.

#include "GroundNoise.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <ranges>
#include <utility>

namespace engine::scene {
	namespace {
		using namespace detail;

		// Metres of bank for each metre that a work stands over the ground or lies under it.
		constexpr double BANK = 1.2;
		// The highest bank of a road and of a pad, in metres. What needs more ends steeper.
		constexpr double ROAD_BANK = 24.0, PAD_BANK = 40.0;
		// Metres that a road keeps over the sea and over the water it comes to.
		constexpr double OVER_SEA = 1.2, OVER_WATER = 1.4;
		// Metres from water at which a work has let go of the ground, and has all of it.
		constexpr double WATER_NONE = 0.4, WATER_WHOLE = 4.0;
		// Metres from water at which a road ends for a bridge.
		constexpr float WATER_GAP = 2.5f;
		// The most squares along a side, and points of one road.
		constexpr int32_t MOST_SQUARES = 512;
		constexpr size_t MOST_ROAD_LINE = 8192;

		// From whole at `edge` metres of zero or less to nothing at `wide`.
		double Falls(double away, double wide) {
			return 1.0 - Smooth(std::clamp(away / wide, 0.0, 1.0));
		}

		// Metres from the edge of a pad, below zero on it.
		double AwayFrom(const TerrainWorks::Pad &pad, double x, double z) {
			const double offX = x - pad.X, offZ = z - pad.Z;
			const double alongX =
				std::abs(offX * pad.TurnX + offZ * pad.TurnZ) - (double(pad.HalfX) - pad.Rounding);
			const double alongZ =
				std::abs(offZ * pad.TurnX - offX * pad.TurnZ) - (double(pad.HalfZ) - pad.Rounding);
			return Length(std::max(alongX, 0.0), std::max(alongZ, 0.0)) +
				   std::min(std::max(alongX, alongZ), 0.0) - pad.Rounding;
		}

		// The nearest place of a piece of road: how far along it is, and metres from it.
		std::array<double, 2>
		NearestOn(const TerrainWorks::Point &from, const TerrainWorks::Point &to, double x, double z) {
			const double wayX = double(to.X) - from.X, wayZ = double(to.Z) - from.Z;
			const double offX = x - from.X, offZ = z - from.Z;
			const double along = std::clamp(
				(offX * wayX + offZ * wayZ) / std::max(wayX * wayX + wayZ * wayZ, 1.0e-6), 0.0, 1.0
			);
			return {along, Length(offX - wayX * along, offZ - wayZ * along)};
		}

		uint64_t MixFloats(uint64_t key, std::initializer_list<float> values) {
			for (const float value : values)
				// Zero has two signs and one meaning.
				key = TerrainMix(key, std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value));
			return key;
		}
	}

	std::span<const uint32_t> TerrainWorks::Squares::At(double x, double z) const {
		const double column = std::floor((x - LowX) / Side), row = std::floor((z - LowZ) / Side);
		if (!(column >= 0.0 && row >= 0.0 && column < Across && row < Down)) return {};
		const size_t square = size_t(row) * size_t(Across) + size_t(column);
		return std::span(Items).subspan(Start[square], Start[square + 1] - Start[square]);
	}

	// The middle lines, still without heights.
	void TerrainWorks::Trace(std::span<const TerrainRoad> roads) {
		for (const TerrainRoad &road : roads) {
			Road way{uint32_t(Line.size()), 0, road.Width * 0.5f, road.Blend, road.Wear, road.Layer};
			const auto at = [&](ptrdiff_t index) -> std::array<double, 2> {
				const auto last = ptrdiff_t(road.Points.size()) - 1;
				const auto point = [&](ptrdiff_t of) {
					return std::array{double(road.Points[size_t(of)].X), double(road.Points[size_t(of)].Y)};
				};
				if (index >= 0 && index <= last) return point(index);
				// Past an end it goes on as it came.
				const auto end = point(index < 0 ? 0 : last), next = point(index < 0 ? 1 : last - 1);
				return {2.0 * end[0] - next[0], 2.0 * end[1] - next[1]};
			};
			double length = 0.0;
			for (size_t index = 1; index < road.Points.size(); ++index)
				length += Length(
					double(road.Points[index].X) - road.Points[index - 1].X,
					double(road.Points[index].Y) - road.Points[index - 1].Y
				);
			const double step = std::max(STEP, length / double(MOST_ROAD_LINE - 2 * MAXIMUM_ROAD_POINTS));
			for (size_t index = 0; index + 1 < road.Points.size(); ++index) {
				const auto a = at(ptrdiff_t(index) - 1), b = at(ptrdiff_t(index)),
						   c = at(ptrdiff_t(index) + 1), d = at(ptrdiff_t(index) + 2);
				const double chord = Length(c[0] - b[0], c[1] - b[1]);
				// The slopes at both ends, no longer than the way between them: a short way
				// beside a long one would otherwise loop.
				const auto slope = [&](const std::array<double, 2> &from, const std::array<double, 2> &to) {
					std::array<double, 2> out{0.5 * (to[0] - from[0]), 0.5 * (to[1] - from[1])};
					const double size = Length(out[0], out[1]), most = chord;
					if (size > most)
						for (double &part : out)
							part *= most / size;
					return out;
				};
				const auto leaves = slope(a, c), comes = slope(b, d);
				const int pieces = std::max(int(std::floor(chord / step + 0.999)), 1);
				for (int piece = 0; piece < pieces; ++piece) {
					const double t = double(piece) / pieces, u = 1.0 - t;
					const auto on = [&](size_t axis) {
						return float(
							(1.0 + 2.0 * t) * u * u * b[axis] + t * u * u * leaves[axis] +
							t * t * (3.0 - 2.0 * t) * c[axis] - t * t * u * comes[axis]
						);
					};
					Line.push_back({on(0), 0.0f, on(1), 0.0f});
				}
			}
			Line.push_back({road.Points.back().X, 0.0f, road.Points.back().Y, 0.0f});
			way.Count = uint32_t(Line.size()) - way.First;
			Of.insert(Of.end(), way.Count, uint32_t(Ways.size()));
			Ways.push_back(way);
			WayKeys.push_back(TerrainRoadSignature(road));
		}
	}

	TerrainWorks::Squares TerrainWorks::File(bool banks) const {
		struct Box {
			double LowX, LowZ, HighX, HighZ;
			uint32_t Item;
		};
		const auto beyond = [&](double bank) {
			return banks ? std::max(bank, double(COVER)) : double(COVER);
		};
		std::vector<Box> boxes;
		boxes.reserve(Line.size() + Places.size());
		for (const Road &road : Ways)
			for (uint32_t at = road.First; at + 1 < road.First + road.Count; ++at) {
				const Point &from = Line[at], &to = Line[at + 1];
				const double reach =
					double(road.Half) + 0.01 + beyond(double(road.Blend) + BANK * std::max(from.Cut, to.Cut));
				boxes.push_back(
					{std::min(from.X, to.X) - reach,
					 std::min(from.Z, to.Z) - reach,
					 std::max(from.X, to.X) + reach,
					 std::max(from.Z, to.Z) + reach,
					 at}
				);
			}
		for (size_t at = 0; at < Places.size(); ++at) {
			const Pad &pad = Places[at];
			const double reach = beyond(double(pad.Blend) + BANK * pad.Cut) + 0.01;
			const double turnX = std::abs(pad.TurnX), turnZ = std::abs(pad.TurnZ);
			const double wideX = pad.HalfX * turnX + pad.HalfZ * turnZ + reach;
			const double wideZ = pad.HalfX * turnZ + pad.HalfZ * turnX + reach;
			boxes.push_back(
				{pad.X - wideX, pad.Z - wideZ, pad.X + wideX, pad.Z + wideZ, uint32_t(Line.size() + at)}
			);
		}
		Squares table;
		if (boxes.empty()) return table;
		double highX = -1.0e300, highZ = -1.0e300;
		table.LowX = table.LowZ = 1.0e300;
		for (const Box &box : boxes) {
			table.LowX = std::min(table.LowX, box.LowX), table.LowZ = std::min(table.LowZ, box.LowZ);
			highX = std::max(highX, box.HighX), highZ = std::max(highZ, box.HighZ);
		}
		while (std::max(highX - table.LowX, highZ - table.LowZ) >= table.Side * MOST_SQUARES)
			table.Side *= 2.0;
		table.Across = int32_t(std::floor((highX - table.LowX) / table.Side)) + 1;
		table.Down = int32_t(std::floor((highZ - table.LowZ) / table.Side)) + 1;
		table.Start.assign(size_t(table.Across) * size_t(table.Down) + 1, 0);
		const auto each = [&](const Box &box, const auto &with) {
			const auto cell = [&](double at, double low) {
				return int32_t(std::floor((at - low) / table.Side));
			};
			for (int32_t row = cell(box.LowZ, table.LowZ); row <= cell(box.HighZ, table.LowZ); ++row)
				for (int32_t column = cell(box.LowX, table.LowX); column <= cell(box.HighX, table.LowX);
					 ++column)
					with(size_t(row) * size_t(table.Across) + size_t(column));
		};
		for (const Box &box : boxes)
			each(box, [&](size_t square) { ++table.Start[square + 1]; });
		std::partial_sum(table.Start.begin(), table.Start.end(), table.Start.begin());
		table.Items.resize(table.Start.back());
		std::vector<uint32_t> next(table.Start.begin(), table.Start.end() - 1);
		for (const Box &box : boxes)
			each(box, [&](size_t square) { table.Items[next[square]++] = box.Item; });
		return table;
	}

	// The ground with the first `roads` of the roads in it.
	float TerrainWorks::LevelOf(
		double x, double z, float height, std::span<const uint32_t> near, uint32_t roads
	) const {
		double left = 1.0, all = 0.0, level = 0.0;
		for (size_t entry = 0; entry < near.size() && near[entry] < Line.size();) {
			const uint32_t of = Of[near[entry]];
			const Road &road = Ways[of];
			double away = 1.0e300, total = 0.0, rises = 0.0, cuts = 0.0;
			for (; entry < near.size() && near[entry] < Line.size() && Of[near[entry]] == of; ++entry) {
				const Point &from = Line[near[entry]], &to = Line[near[entry] + 1];
				const auto [along, off] = NearestOn(from, to, x, z);
				away = std::min(away, off);
				// Between the two arms of a bend the ground goes from one to the other.
				const double square = 1.0 / (off * off + 0.05), counts = square * square * square * square;
				total += counts;
				rises += counts * Mix(from.Y, to.Y, along);
				cuts += counts * Mix(from.Cut, to.Cut, along);
			}
			if (of >= roads || !(total > 0.0)) continue;
			const double half = road.Half, beside = std::min(away / half, 1.0);
			// Rain runs off it to both sides.
			const double rise = rises / total + std::min(0.03 * half, 0.12) * (1.0 - beside * beside);
			const double bank = BANK * std::min(std::abs(height - rise), cuts / total);
			const double share = Falls(away - half, road.Blend + bank);
			left *= 1.0 - share;
			all += share * share;
			level += share * share * rise;
		}
		return all > 0.0 ? float(Mix(height, level / all, 1.0 - left)) : height;
	}

	float TerrainWorks::Shape(double x, double z, float height) const {
		const std::span<const uint32_t> near = Table.At(x, z);
		if (near.empty()) return height;
		float shaped = LevelOf(x, z, height, near, uint32_t(Ways.size()));
		double left = 1.0, all = 0.0, level = 0.0;
		// They lie past the last road.
		for (size_t entry = near.size(); entry-- > 0 && near[entry] >= Line.size();) {
			const Pad &pad = Places[near[entry] - Line.size()];
			const double bank = BANK * std::min(std::abs(double(shaped) - pad.Y), double(pad.Cut));
			const double share = Falls(AwayFrom(pad, x, z), pad.Blend + bank);
			if (share <= 0.0) continue;
			left *= 1.0 - share;
			// Where one is whole the bank of another beside it has no say.
			const double counts = share / (1.0 - share + 1.0e-6);
			all += counts;
			level += counts * pad.Y;
		}
		if (all > 0.0) shaped = float(Mix(shaped, level / all, 1.0 - left));
		if (shaped == height || Rivers == nullptr) return shaped;
		RiverShore shore;
		if (!Rivers->ShoreAt(x, z, shore)) return shaped;
		return float(Mix(height, shaped, Step(WATER_NONE, WATER_WHOLE, shore.Away)));
	}

	TerrainWorks::Cover TerrainWorks::CoverAt(double x, double z) const {
		Cover cover;
		const std::span<const uint32_t> near = Table.At(x, z);
		for (size_t entry = 0; entry < near.size();) {
			double away = 1.0e300, share = 0.0;
			if (near[entry] >= Line.size()) {
				const Pad &pad = Places[near[entry] - Line.size()];
				++entry;
				away = AwayFrom(pad, x, z);
				share = 1.0 - Step(-0.25 - 0.9 * pad.Wear, 0.1 + 0.5 * pad.Wear, away);
			} else {
				const uint32_t of = Of[near[entry]];
				const Road &road = Ways[of];
				double half = road.Half;
				for (; entry < near.size() && near[entry] < Line.size() && Of[near[entry]] == of; ++entry) {
					const Point &from = Line[near[entry]], &to = Line[near[entry] + 1];
					const auto [along, off] = NearestOn(from, to, x, z);
					if (off < away) away = off, half = road.Half * Mix(from.Covered, to.Covered, along);
				}
				share =
					1.0 - Step(half * (1.0 - 0.35 * road.Wear) - 0.15, half + 0.15 + 0.35 * road.Wear, away);
				// See `terrain-works.glsl`: wheels go where `WheelAway` is, and grass is left
				// between them and beside them.
				const double wheel = std::abs(away - std::min(0.55 * half, 0.85));
				share *= 1.0 - std::min(1.4 * road.Wear, 0.92) * Step(0.2, 0.5, wheel) * Step(0.9, 1.3, half);
				away -= half;
			}
			cover.Share = float(std::max(double(cover.Share), share));
			cover.Away = float(std::min(double(cover.Away), away));
		}
		return cover;
	}

	int32_t TerrainWorks::RoadOf(uint64_t signature) const {
		const auto found = std::ranges::find(WayKeys, signature);
		return found == WayKeys.end() ? -1 : int32_t(found - WayKeys.begin());
	}

	// The heights of a road: near the ground, no steeper than it may be, over water, and at
	// the height of the pads and the wider roads it meets.
	void TerrainWorks::Grade(size_t index, const TerrainRoad &numbers, Ground ground, const void *context) {
		const Road &road = Ways[index];
		const std::span<Point> line = std::span(Line).subspan(road.First, road.Count);
		const size_t count = line.size();
		std::vector<double> way(count, 0.0), land(count), least(count, -1.0e300), pinned(count, 1.0e300);
		RiverShore shore;
		for (size_t at = 0; at < count; ++at) {
			const Point &point = line[at];
			if (at > 0)
				way[at] = std::max(
					Length(double(point.X) - line[at - 1].X, double(point.Z) - line[at - 1].Z), 1.0e-3
				);
			land[at] = std::max(double(ground(context, point.X, point.Z)), OVER_SEA);
			least[at] = OVER_SEA;
			if (Rivers != nullptr && Rivers->ShoreAt(point.X, point.Z, shore)) {
				least[at] = std::max(least[at], double(shore.Surface) + OVER_WATER);
				land[at] = std::max(land[at], least[at]);
			}
			const std::span<const uint32_t> near = Table.At(point.X, point.Z);
			double from = 1.0e300;
			for (const uint32_t entry : near) {
				if (entry >= Line.size()) {
					const Pad &pad = Places[entry - Line.size()];
					if (AwayFrom(pad, point.X, point.Z) <= 0.0) pinned[at] = pad.Y, from = -1.0;
				} else if (Of[entry] < index) {
					const auto [along, off] = NearestOn(Line[entry], Line[entry + 1], point.X, point.Z);
					if (off < std::min(from, double(Ways[Of[entry]].Half)))
						from = off, pinned[at] = Mix(Line[entry].Y, Line[entry + 1].Y, along);
				}
			}
			if (pinned[at] < 1.0e299) land[at] = pinned[at];
		}
		const double grade = numbers.Grade;
		// The lowest line over `of` that is nowhere steeper, or with `sign` -1 the highest
		// under it. Where it says nothing the value is past 1e299.
		const auto hull = [&](std::vector<double> of, double sign) {
			for (double &value : of)
				value = std::abs(value) > 1.0e299 ? -1.0e300 : value * sign;
			for (size_t at = 1; at < count; ++at)
				of[at] = std::max(of[at], of[at - 1] - grade * way[at]);
			for (size_t at = count - 1; at-- > 0;)
				of[at] = std::max(of[at], of[at + 1] - grade * way[at + 1]);
			for (double &value : of)
				value *= sign;
			return of;
		};
		// Half way between the two, so it cuts as much as it fills.
		const auto held = [&](const std::vector<double> &of) {
			std::vector<double> over = hull(of, 1.0);
			const std::vector<double> under = hull(of, -1.0);
			for (size_t at = 0; at < count; ++at)
				over[at] = 0.5 * (over[at] + under[at]);
			return over;
		};
		std::vector<double> level = held(land), smooth(count);
		for (int round = 0; round < 3; ++round) {
			for (size_t at = 0; at < count; ++at) {
				double sum = 0.0, total = 0.0;
				for (ptrdiff_t off = -3; off <= 3; ++off) {
					const ptrdiff_t from = ptrdiff_t(at) + off;
					if (from < 0 || from >= ptrdiff_t(count)) continue;
					sum += level[size_t(from)];
					total += 1.0;
				}
				smooth[at] = sum / total;
			}
			std::swap(level, smooth);
		}
		// The points do not lie evenly, so what was smoothed may be a little steeper again.
		level = held(level);
		const std::vector<double> floor = hull(least, 1.0);
		const std::vector<double> pinLow = hull(pinned, 1.0), pinHigh = hull(pinned, -1.0);
		for (size_t at = 0; at < count; ++at) {
			level[at] = std::max(level[at], floor[at]);
			// Two pins too far above each other for the grade meet half way.
			const double low = pinLow[at], high = pinHigh[at];
			if (low > high)
				level[at] = 0.5 * (low + high);
			else
				level[at] = std::clamp(level[at], low, high);
			line[at].Y = float(level[at]);
		}
		// What its banks have to bridge, on both sides, here and a little further on.
		std::vector<double> cut(count);
		for (size_t at = 0; at < count; ++at) {
			const Point &point = line[at];
			const Point &before = line[at > 0 ? at - 1 : 0], &after = line[std::min(at + 1, count - 1)];
			const double wayX = double(after.X) - before.X, wayZ = double(after.Z) - before.Z;
			const double size = std::max(Length(wayX, wayZ), 1.0e-6),
						 side = double(road.Half) + road.Blend * 0.5;
			for (const double to : {-side, 0.0, side}) {
				const double height = ground(context, point.X - wayZ / size * to, point.Z + wayX / size * to);
				cut[at] = std::max(cut[at], std::abs(height - point.Y));
			}
		}
		for (size_t at = 0; at < count; ++at) {
			double most = 0.0;
			for (size_t from = at > 2 ? at - 2 : 0; from < std::min(at + 3, count); ++from)
				most = std::max(most, cut[from]);
			line[at].Cut = float(std::min(most * 1.3 + 0.5, ROAD_BANK));
		}
	}

	// A worn road that ends at no pad and no other road, nor where it began, runs out in the grass.
	void TerrainWorks::Taper(size_t index) {
		constexpr double MEETS = 5.0, NARROWEST = 0.2;
		const Road &road = Ways[index];
		const auto line = std::span(Line).subspan(road.First, road.Count);
		const auto open = [&](const Point &end) {
			for (const uint32_t entry : Table.At(end.X, end.Z)) {
				if (entry >= Line.size()) {
					if (AwayFrom(Places[entry - Line.size()], end.X, end.Z) < MEETS) return false;
				} else if (Of[entry] != index) {
					const double off = NearestOn(Line[entry], Line[entry + 1], end.X, end.Z)[1];
					if (off < double(Ways[Of[entry]].Half) + MEETS) return false;
				}
			}
			return true;
		};
		double length = 0.0;
		for (size_t at = 1; at < line.size(); ++at)
			length += Length(double(line[at].X) - line[at - 1].X, double(line[at].Z) - line[at - 1].Z);
		const double over = std::min(6.0 * road.Half + 4.0, 0.4 * length);
		const auto narrow = [&](const auto &points) {
			double way = 0.0;
			const Point *before = nullptr;
			for (Point &point : points) {
				if (before != nullptr)
					way += Length(double(point.X) - before->X, double(point.Z) - before->Z);
				if (way >= over) break;
				before = &point;
				point.Covered = float(Mix(1.0, Mix(NARROWEST, 1.0, Step(0.0, over, way)), road.Wear));
			}
		};
		// Both are asked before one is changed, so neither end depends on the order.
		const Point &start = line.front(), &end = line.back();
		if (Length(double(start.X) - end.X, double(start.Z) - end.Z) < road.Half + MEETS) return;
		const bool first = open(start), last = open(end);
		if (first) narrow(line);
		if (last) narrow(std::views::reverse(line));
	}

	void TerrainWorks::FindGaps(size_t index) {
		if (Rivers == nullptr) return;
		const Road &road = Ways[index];
		core::Vector3 dry{};
		bool known = false, open = false;
		RiverShore shore;
		Gap gap;
		for (uint32_t at = road.First; at + 1 < road.First + road.Count; ++at) {
			const Point &from = Line[at], &to = Line[at + 1];
			const int pieces = std::max(int(Length(double(to.X) - from.X, double(to.Z) - from.Z)), 1);
			for (int piece = 0; piece <= pieces; ++piece) {
				const double along = double(piece) / pieces;
				const core::Vector3 here{
					float(Mix(from.X, to.X, along)),
					float(Mix(from.Y, to.Y, along)),
					float(Mix(from.Z, to.Z, along))
				};
				const bool wet = Rivers->ShoreAt(here.X, here.Z, shore) && shore.Away < WATER_GAP;
				// Beside the water without going in is no gap, so it has to have been wet.
				if (wet && known && shore.Away < 0.0f) {
					if (!open) gap = {uint32_t(index), dry, dry, shore.Surface};
					open = true;
				}
				if (wet) continue;
				if (open) {
					gap.To = here;
					Waters.push_back(gap);
					open = false;
				}
				dry = here;
				known = true;
			}
		}
	}

	// The signatures of what lies in a place, for `SignatureOver`.
	void TerrainWorks::Sign() {
		// Points of one part: a hundred metres or so.
		constexpr uint32_t RUN = 24;
		const auto add = [&](double lowX, double lowZ, double highX, double highZ, uint64_t hash) {
			Parts.push_back({{lowX, lowZ}, {highX, highZ}, hash == 0 ? 1 : hash});
			Hash = TerrainMix(Hash, hash);
		};
		for (const Road &road : Ways)
			for (uint32_t first = road.First; first + 1 < road.First + road.Count; first += RUN) {
				uint64_t hash =
					TerrainMix(MixFloats(0x51ab, {road.Half, road.Blend, road.Wear}), uint32_t(road.Layer));
				double lowX = 1.0e300, lowZ = 1.0e300, highX = -1.0e300, highZ = -1.0e300;
				for (uint32_t at = first; at < std::min(first + RUN + 1, road.First + road.Count); ++at) {
					const Point &point = Line[at];
					const double reach = double(road.Half) +
										 std::max(double(road.Blend) + BANK * point.Cut, double(COVER)) +
										 STEP;
					hash = MixFloats(hash, {point.X, point.Y, point.Z, point.Cut, point.Covered});
					lowX = std::min(lowX, point.X - reach), lowZ = std::min(lowZ, point.Z - reach);
					highX = std::max(highX, point.X + reach), highZ = std::max(highZ, point.Z + reach);
				}
				add(lowX, lowZ, highX, highZ, hash);
			}
		for (const Pad &pad : Places) {
			const double reach = Length(pad.HalfX, pad.HalfZ) +
								 std::max(double(pad.Blend) + BANK * pad.Cut, double(COVER)) + 0.01;
			const uint64_t hash = TerrainMix(
				MixFloats(
					0x9d31,
					{pad.X,
					 pad.Y,
					 pad.Z,
					 pad.HalfX,
					 pad.HalfZ,
					 pad.Rounding,
					 pad.TurnX,
					 pad.TurnZ,
					 pad.Blend,
					 pad.Wear,
					 pad.Cut}
				),
				uint32_t(pad.Layer)
			);
			add(pad.X - reach, pad.Z - reach, pad.X + reach, pad.Z + reach, hash);
		}
		if (Hash == 0) Hash = 1;
	}

	uint64_t
	TerrainWorks::SignatureOver(const std::array<double, 2> &low, const std::array<double, 2> &high) const {
		uint64_t sum = 0;
		for (const Part &part : Parts)
			if (part.Low[0] <= high[0] && part.High[0] >= low[0] && part.Low[1] <= high[1] &&
				part.High[1] >= low[1])
				sum += part.Hash;
		return sum;
	}

	std::shared_ptr<const TerrainWorks> TerrainWorks::Make(
		std::span<const TerrainPad> pads,
		std::span<const TerrainRoad> roads,
		Ground ground,
		const void *context,
		std::shared_ptr<const RiverNetwork> rivers
	) {
		std::vector<TerrainRoad> ways;
		for (const TerrainRoad &road : roads.first(std::min(roads.size(), MAXIMUM_TERRAIN_ROADS)))
			if (TerrainRoad clean = SanitizedRoad(road); clean.Points.size() >= 2)
				ways.push_back(std::move(clean));
		std::ranges::sort(ways, [](const TerrainRoad &a, const TerrainRoad &b) {
			return a.Width != b.Width ? a.Width > b.Width : TerrainRoadSignature(a) < TerrainRoadSignature(b);
		});
		pads = pads.first(std::min(pads.size(), MAXIMUM_TERRAIN_PADS));
		if (pads.empty() && ways.empty()) return nullptr;
		ENGINE_PROFILE_CAT("make terrain works", core::ProfileCategory::Terrain);
		ENGINE_DELTA("scene.terrain.works.make");
		auto made = std::make_shared<TerrainWorks>();
		made->Rivers = std::move(rivers);
		for (const TerrainPad &given : pads) {
			const TerrainPad pad = SanitizedPad(given);
			const Wave turn = WaveOf(double(pad.Turn) / 360.0);
			Pad place{
				pad.Position.X,
				pad.Position.Y,
				pad.Position.Z,
				pad.Size.X * 0.5f,
				pad.Size.Y * 0.5f,
				pad.Rounding,
				float(turn.Cosine),
				float(-turn.Sine),
				pad.Blend,
				pad.Wear,
				0.0f,
				pad.Layer
			};
			const auto heightAt = [&](double alongX, double alongZ) {
				return double(ground(
					context,
					place.X + alongX * place.TurnX - alongZ * place.TurnZ,
					place.Z + alongX * place.TurnZ + alongZ * place.TurnX
				));
			};
			if (pad.FollowsGround) {
				double sum = 0.0, least = OVER_SEA;
				for (int row = -2; row <= 2; ++row)
					for (int column = -2; column <= 2; ++column) {
						const double alongX = 0.45 * column * place.HalfX, alongZ = 0.45 * row * place.HalfZ;
						sum += heightAt(alongX, alongZ);
						RiverShore shore;
						if (made->Rivers != nullptr &&
							made->Rivers->ShoreAt(
								place.X + alongX * place.TurnX - alongZ * place.TurnZ,
								place.Z + alongX * place.TurnZ + alongZ * place.TurnX,
								shore
							))
							least = std::max(least, double(shore.Surface) + 0.6);
					}
				place.Y = float(std::max(sum / 25.0, least));
			}
			double cut = 0.0;
			for (int row = -4; row <= 4; ++row)
				for (int column = -4; column <= 4; ++column) {
					if (std::max(std::abs(row), std::abs(column)) != 4) continue;
					const double beside = place.Blend * 0.5;
					const double height =
						heightAt(0.25 * column * (place.HalfX + beside), 0.25 * row * (place.HalfZ + beside));
					cut = std::max(cut, std::abs(height - place.Y));
				}
			place.Cut = float(std::min(cut * 1.3 + 0.5, PAD_BANK));
			made->Places.push_back(place);
		}
		// Their order is that of what they are, not of who made them first.
		std::ranges::sort(made->Places, {}, [](const Pad &pad) {
			return std::array{
				pad.X,
				pad.Z,
				pad.Y,
				pad.HalfX,
				pad.HalfZ,
				pad.TurnX,
				pad.TurnZ,
				pad.Rounding,
				pad.Blend,
				pad.Wear,
				float(pad.Layer)
			};
		});
		made->Trace(ways);
		// Once to know what crosses what, and again when it is known how wide the banks are.
		made->Table = made->File(true);
		for (size_t road = 0; road < ways.size(); ++road)
			made->Grade(road, ways[road], ground, context);
		for (size_t road = 0; road < ways.size(); ++road) {
			made->FindGaps(road);
			made->Taper(road);
		}
		made->Table = made->File(true);
		made->Sign();
		return made;
	}
}
