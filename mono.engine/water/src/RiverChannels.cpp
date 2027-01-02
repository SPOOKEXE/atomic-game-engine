#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/core/types/Spline.hpp>
#include <engine/spatial/Query.hpp>
#include <engine/water/RiverChannels.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

namespace engine::water {
	namespace {
		using core::Vector3;

		// Slopes, in metres of fall per metre along, where a channel starts to
		// break up and where it is a fall.
		constexpr float RAPID_SLOPE = 0.06f;
		constexpr float FALL_SLOPE = 0.6f;
		// Metres across a cell of the grid, about the length of a piece.
		constexpr float PIECE_CELL_METRES = 64.0f;
		// Metres from the zero of the world past which a point is a mistake.
		constexpr float FARTHEST_POINT = 1.0e7f;
		constexpr float WIDEST_CHANNEL = 1.0e4f;
		// Metres past the end of a channel that still count as in it.
		constexpr float OVER_END_METRES = 0.01f;
		// How far foam is carried, in metres: the seconds it lasts at the speed of the water,
		// and a share of the height it fell from.
		constexpr float FOAM_SECONDS = 1.5f;
		constexpr float FOAM_FALL_SHARE = 0.3f;
		constexpr float LONGEST_FOAM = 8.0f;
		// Metres below a fall or rapids where none of their foam is left to see.
		constexpr float FOAM_REACH = 4.0f * LONGEST_FOAM;
		// Water over an edge is 0.715 times as deep as where it runs at critical depth (Rouse
		// 1936), and still water behind the edge stands 1.5 times that depth over it. So it
		// sinks by this share of the depth it came with.
		constexpr float LIP_SHARE = 0.52f;
		// It begins to this many depths before the edge, and never further off than that.
		constexpr float LIP_DEPTHS = 4.0f;
		constexpr float LONGEST_LIP = 20.0f;
		// Less than this apart in plan, in metres, and two places are one over the other.
		constexpr float PLUMB_METRES = 1.0e-4f;

		float EaseBetween(float value) {
			const float clamped = std::clamp(value, 0.0f, 1.0f);
			return clamped * clamped * (3.0f - 2.0f * clamped);
		}

		bool Usable(const Vector3 &place) {
			return std::fabs(place.X) < FARTHEST_POINT && std::fabs(place.Y) < FARTHEST_POINT &&
				   std::fabs(place.Z) < FARTHEST_POINT;
		}

		// The point with every number one a channel can have.
		ChannelPoint Sane(ChannelPoint point) {
			const auto within = [](float value, float low, float high) {
				return value >= low ? std::min(value, high) : low;
			};
			point.Shape.Width = within(point.Shape.Width, 0.1f, WIDEST_CHANNEL);
			point.Shape.Depth = within(point.Shape.Depth, 0.0f, WIDEST_CHANNEL);
			point.Shape.Speed = std::isfinite(point.Shape.Speed) ? point.Shape.Speed : 0.0f;
			point.Silt = within(point.Silt, 0.0f, 1.0f);
			point.Over = within(point.Over, -1.0e6f, 1.0e6f);
			return point;
		}

		bool SamePoint(const ChannelPoint &a, const ChannelPoint &b) {
			return a.Position == b.Position && a.Shape.Width == b.Shape.Width &&
				   a.Shape.Depth == b.Shape.Depth && a.Shape.Speed == b.Shape.Speed && a.Silt == b.Silt &&
				   a.Over == b.Over;
		}

		// How much the water between two points falls, 0 where it runs to 1 where it drops.
		float FallOf(const ChannelPoint &a, const ChannelPoint &b) {
			const float drop = a.Position.Y - b.Position.Y;
			const float flat = std::hypot(b.Position.X - a.Position.X, b.Position.Z - a.Position.Z);
			if (!(drop > 0.0f)) return 0.0f;
			return EaseBetween(
				(drop / std::max(flat, PLUMB_METRES) - RAPID_SLOPE) / (FALL_SLOPE - RAPID_SLOPE)
			);
		}

		// How far a segment is bent into the arc of falling water, 0 to 1. A fall is bent
		// from its lip to the next point, and below that it follows its points.
		float ArcOf(std::span<const ChannelPoint> points, uint32_t segment) {
			const float fall = FallOf(points[segment], points[segment + 1]);
			return segment == 0 ? fall : fall * (1.0f - FallOf(points[segment - 1], points[segment]));
		}

		// The share of the drop between two points that is behind the water `share` of the
		// way. Falling water goes on ahead as fast as it came and drops ever faster, so it
		// leaves the lip level.
		float DropAt(float share, float arc) {
			return share + (share * share - share) * arc;
		}

		// Whether the water between a point and the next is a fall.
		bool Falls(std::span<const ChannelPoint> points, uint32_t segment) {
			return FallOf(points[segment], points[segment + 1]) > 0.5f;
		}

		// How far the water sinks at the lip of the fall that leaves point `lip`, in metres. A
		// low step sinks it by half its own height at most, so that it still runs down.
		float DipOf(std::span<const ChannelPoint> points, uint32_t lip, float height, float level) {
			const float depth = std::max(points[lip].Shape.Depth + level, 0.0f);
			return std::min(LIP_SHARE * depth, 0.5f * height);
		}

		// Metres from the lip of a fall down to where it ends. It may have points on its way.
		float HeightOf(std::span<const ChannelPoint> points, uint32_t lip) {
			uint32_t foot = lip + 1;
			while (foot + 1 < points.size() && Falls(points, foot))
				foot++;
			return points[lip].Position.Y - points[foot].Position.Y;
		}

		// `ChannelSection::Luck` of a fall. In steps of a decimetre, or of a quarter of a metre along `way`,
		// so that the last digits of a sum do not matter.
		float LuckOf(const Vector3 &lip, const float *way, uint64_t own) {
			const auto step = [](float metres, float steps) {
				return static_cast<uint64_t>(std::llround(double(metres) * steps));
			};
			const uint64_t mixed =
				way != nullptr
					? core::math::noise::Mix(step(*way, 4.0f))
					: core::math::noise::Mix(core::math::noise::Mix(step(lip.X, 10.0f)) ^ step(lip.Z, 10.0f));
			return static_cast<float>(core::math::noise::Mix(mixed ^ own) >> 48) / 65536.0f;
		}

		// The four points one segment of the curve depends on, in plan. With their heights
		// the ten metres of a fall would count as ten metres of way, and the sheet would run
		// out past its foot and back.
		using Reach = std::array<Vector3, 4>;
		Reach ReachOf(std::span<const ChannelPoint> points, uint32_t segment, const Vector3 &place) {
			const auto at = [&](uint32_t point) {
				const Vector3 from = points[point].Position - place;
				return Vector3{from.X, 0.0f, from.Z};
			};
			const Vector3 from = at(segment), to = at(segment + 1);
			return {
				segment > 0 ? at(segment - 1) : from * 2.0f - to,
				from,
				to,
				segment + 2 < points.size() ? at(segment + 2) : to * 2.0f - from
			};
		}

		// The same segment as a cubic with two handles, whose four points hold all of it.
		std::array<Vector3, 4> HandlesOf(const Reach &reach) {
			const auto knot = [](const Vector3 &a, const Vector3 &b) {
				return std::max(std::sqrt((b - a).Magnitude()), 1.0e-4f);
			};
			const float before = knot(reach[0], reach[1]), along = knot(reach[1], reach[2]),
						after = knot(reach[2], reach[3]);
			const Vector3 middle = (reach[2] - reach[1]) / along;
			const Vector3 leaving =
				(reach[1] - reach[0]) / before - (reach[2] - reach[0]) / (before + along) + middle;
			const Vector3 arriving =
				middle - (reach[3] - reach[1]) / (along + after) + (reach[3] - reach[2]) / after;
			return {
				reach[1], reach[1] + leaving * (along / 3.0f), reach[2] - arriving * (along / 3.0f), reach[2]
			};
		}

		// The point of that cubic at three different places at once, which between the
		// ends of a part of it gives the four points that hold the part.
		Vector3 Blossom(const std::array<Vector3, 4> &handles, float a, float b, float c) {
			const auto mix = [](const Vector3 &from, const Vector3 &to, float share) {
				return from + (to - from) * share;
			};
			const Vector3 first = mix(handles[0], handles[1], a), second = mix(handles[1], handles[2], a),
						  third = mix(handles[2], handles[3], a);
			return mix(mix(first, second, b), mix(second, third, b), c);
		}

		core::AABB Nowhere() {
			const float infinity = std::numeric_limits<float>::infinity();
			return {{infinity, infinity, infinity}, {-infinity, -infinity, -infinity}};
		}

		core::AABB Flat(const core::AABB &box) {
			return {{box.Minimum.X, 0.0f, box.Minimum.Z}, {box.Maximum.X, 0.0f, box.Maximum.Z}};
		}

		// Runs `piece(id)` for every piece whose bounds lie over the level part of
		// `box`, in order.
		template <typename Piece>
		void
		EachOver(const spatial::HashGrid &grid, size_t pieces, const core::AABB &box, const Piece &piece) {
			std::array<uint64_t, 64> few;
			std::vector<uint64_t> many;
			std::span<uint64_t> found = few;
			auto result = spatial::OverlapBox(grid, Flat(box), spatial::LayerMask::All(), found);
			if (result.Overflowed) {
				many.resize(pieces);
				found = many;
				result = spatial::OverlapBox(grid, Flat(box), spatial::LayerMask::All(), found);
			}
			found = found.first(result.Written);
			std::ranges::sort(found);
			for (const uint64_t id : found)
				if (!piece(static_cast<uint32_t>(id))) return;
		}
	}

	float RapidsOf(float slope, float speed, float depth) {
		// Past a Froude number of one, water outruns its own waves and breaks.
		const float froude = std::fabs(speed) / std::sqrt(9.81f * std::max(depth, 0.05f));
		return std::max(
			EaseBetween((slope - RAPID_SLOPE) / (FALL_SLOPE - RAPID_SLOPE)),
			EaseBetween((froude - 0.8f) / 1.2f)
		);
	}

	RiverChannels::RiverChannels(
		std::span<const ChannelPoint> points,
		std::span<const RiverStretch> stretches,
		float level,
		std::span<const float> ways,
		uint64_t own
	)
		: Told(!ways.empty()), Own(own), Near(PIECE_CELL_METRES), Whole(Nowhere()), Rise(level) {
		ENGINE_PROFILE_CAT("water.rivers", core::ProfileCategory::Physics);
		ENGINE_DELTA("water.rivers.lay");
		// Which of the kept ones each point is.
		std::vector<uint32_t> places(points.size(), RiverStretch::NOWHERE);
		for (const RiverStretch &stretch : stretches) {
			const auto first = static_cast<uint32_t>(Kept.size());
			for (uint32_t at = stretch.First; at < stretch.First + stretch.Count; at++) {
				if (!Usable(points[at].Position)) continue;
				places[at] = static_cast<uint32_t>(Kept.size());
				Kept.push_back(Sane(points[at]));
				if (!ways.empty()) Ways.push_back(ways[at]);
			}
			const auto count = static_cast<uint32_t>(Kept.size()) - first;
			if (count < 2) {
				Kept.resize(first);
				if (!ways.empty()) Ways.resize(first);
				std::fill_n(places.begin() + stretch.First, stretch.Count, RiverStretch::NOWHERE);
				continue;
			}
			Runs.push_back({first, count, stretch.Into});
		}
		for (RiverStretch &run : Runs) {
			const uint32_t into = run.Into < places.size() ? places[run.Into] : RiverStretch::NOWHERE;
			run.Into = into < run.First + run.Count ? RiverStretch::NOWHERE : into;
		}
		Before.resize(Kept.size());
		Ways.resize(Kept.size());
		for (uint32_t stretch = 0; stretch < Runs.size(); stretch++) {
			const auto first = static_cast<uint32_t>(Cut.size());
			CutStretch(stretch, !ways.empty());
			FindFalls(stretch, first);
		}
		for (const ChannelPoint &point : Kept)
			Bed = std::max(Bed, point.Shape.Depth + Rise);

		Made = std::make_unique<std::atomic<const Sections *>[]>(Cut.size());
		std::vector<spatial::Proxy> proxies(Cut.size());
		for (size_t piece = 0; piece < Cut.size(); piece++) {
			Whole = Whole.Union(Cut[piece].Bounds);
			proxies[piece] = {piece, Flat(Cut[piece].Bounds), spatial::LayerMask::All()};
		}
		Near.Rebuild(proxies);
	}

	RiverChannels::~RiverChannels() {
		for (size_t piece = 0; piece < Cut.size(); piece++)
			delete Made[piece].load(std::memory_order_acquire);
	}

	// Cuts one stretch into pieces, and finds the bounds of each from its points.
	//
	// @param told Whether `Ways` are known.
	void RiverChannels::CutStretch(uint32_t stretch, bool told) {
		const RiverStretch run = Runs[stretch];
		const std::span<const ChannelPoint> points = std::span(Kept).subspan(run.First, run.Count);
		uint32_t sections = 0;
		double way = 0.0;
		RiverPiece piece;
		const auto close = [&] {
			// Room for the skew of a cross-section and for the last digits.
			const Vector3 room{0.1f, 0.01f, 0.1f};
			piece.Bounds = {piece.Bounds.Minimum - room, piece.Bounds.Maximum + room};
			Cut.push_back(piece);
		};
		for (uint32_t segment = 0; segment + 1 < run.Count; segment++) {
			const ChannelPoint &a = points[segment], &b = points[segment + 1];
			const Vector3 place{std::floor(a.Position.X), std::floor(a.Position.Y), std::floor(a.Position.Z)};
			const auto handles = HandlesOf(ReachOf(points, segment, place));
			// A cubic is longer than its chord and shorter than its handles.
			const float across =
				0.5f * ((handles[1] - handles[0]).Magnitude() + (handles[2] - handles[1]).Magnitude() +
						(handles[3] - handles[2]).Magnitude() + (handles[3] - handles[0]).Magnitude());
			const float length = std::hypot(across, b.Position.Y - a.Position.Y);
			const float fall = FallOf(a, b), arc = ArcOf(points, segment);
			const float metres = CHANNEL_STEP_METRES + (FALL_STEP_METRES - CHANNEL_STEP_METRES) * fall;
			const auto steps = static_cast<uint32_t>(
				std::clamp(std::ceil(length / metres), 1.0f, static_cast<float>(MAX_SEGMENT_STEPS))
			);
			Before[run.First + segment] = sections;
			if (!told) Ways[run.First + segment] = static_cast<float>(way);
			way += length;
			for (uint32_t step = 0; step < steps;) {
				if (piece.Steps == PIECE_STEPS) {
					close();
					piece.Steps = 0;
				}
				if (piece.Steps == 0) piece = {stretch, sections + step, 0, Nowhere(), place};
				const uint32_t taken = std::min(steps - step, PIECE_STEPS - piece.Steps);
				const float from = static_cast<float>(step) / static_cast<float>(steps);
				const float to = static_cast<float>(step + taken) / static_cast<float>(steps);
				const auto between = [](float start, float end, float share) {
					return start + (end - start) * share;
				};
				const float half = 0.5f * std::max(
											  between(a.Shape.Width, b.Shape.Width, from),
											  between(a.Shape.Width, b.Shape.Width, to)
										  );
				const float high = between(a.Position.Y, b.Position.Y, DropAt(from, arc)),
							low = between(a.Position.Y, b.Position.Y, DropAt(to, arc));
				const float deepest = std::max(std::max(a.Shape.Depth, b.Shape.Depth) + Rise, 0.0f);
				for (const Vector3 &corner :
					 {Blossom(handles, from, from, from),
					  Blossom(handles, from, from, to),
					  Blossom(handles, from, to, to),
					  Blossom(handles, to, to, to)}) {
					const Vector3 at = corner + place;
					const float reach = half * 1.05f;
					piece.Bounds = piece.Bounds.Union(
						{{at.X - reach, std::min(low, high) + Rise - deepest, at.Z - reach},
						 {at.X + reach, std::max(low, high) + Rise, at.Z + reach}}
					);
				}
				piece.Steps += taken;
				step += taken;
			}
			sections += steps;
		}
		close();
		Before[run.First + run.Count - 1] = sections;
		if (!told) Ways[run.First + run.Count - 1] = static_cast<float>(way);
	}

	void RiverChannels::FindFalls(uint32_t stretch, uint32_t firstPiece) {
		constexpr float WATER_WEIGHT = 9810.0f;
		const RiverStretch run = Runs[stretch];
		const std::span<const ChannelPoint> points = std::span(Kept).subspan(run.First, run.Count);
		uint32_t piece = firstPiece;
		for (uint32_t lip = 0; lip + 1 < run.Count; lip++) {
			if (!Falls(points, lip)) continue;
			uint32_t foot = lip + 1;
			while (foot + 1 < run.Count && Falls(points, foot))
				foot++;
			while (piece + 1 < Cut.size() && Cut[piece + 1].From <= Before[run.First + foot])
				piece++;
			const scene::WaterPoint &above = points[lip].Shape, &below = points[foot].Shape;
			const float height = points[lip].Position.Y - points[foot].Position.Y;
			// The water spreads on its way down, and at the foot is as wide as the pool.
			const float width = below.Width;
			const float brought =
				std::fabs(above.Speed) * std::max(above.Depth + Rise, 0.0f) * above.Width / width;
			Drops.push_back(
				{.Piece = piece,
				 .Foot = points[foot].Position + Vector3{0.0f, Rise, 0.0f},
				 .Along = HeadingAt(run.First + foot),
				 .HalfWidth = width * 0.5f,
				 .Height = height,
				 .Watts = WATER_WEIGHT * brought * height}
			);
			lip = foot - 1;
		}
	}

	bool RiverChannels::MadeFrom(std::span<const ChannelPoint> points, float level) const {
		if (level != Rise || Runs.size() != 1) return false;
		size_t at = 0;
		for (const ChannelPoint &point : points) {
			if (!Usable(point.Position)) continue;
			if (at == Kept.size() || !SamePoint(Kept[at], Sane(point))) return false;
			at++;
		}
		return at == Kept.size();
	}

	// The way a segment with no heading of its own runs in plan: as the last one
	// before it that has, or the first one after it.
	Vector3 RiverChannels::Heading(const RiverStretch &run, uint32_t segment) const {
		const auto of = [&](uint32_t at) {
			const Vector3 way = Kept[run.First + at + 1].Position - Kept[run.First + at].Position;
			return Vector3{way.X, 0.0f, way.Z};
		};
		for (uint32_t at = segment + 1; at-- > 0;)
			if (const Vector3 way = of(at); way.Magnitude() > PLUMB_METRES) return way.Unit();
		for (uint32_t at = segment + 1; at + 1 < run.Count; at++)
			if (const Vector3 way = of(at); way.Magnitude() > PLUMB_METRES) return way.Unit();
		return {1.0f, 0.0f, 0.0f};
	}

	Vector3 RiverChannels::HeadingAt(uint32_t point) const {
		const RiverStretch run = *(std::ranges::upper_bound(Runs, point, {}, &RiverStretch::First) - 1);
		const uint32_t at = point - run.First, segment = std::min(at, run.Count - 2);
		const std::span<const ChannelPoint> points = std::span(Kept).subspan(run.First, run.Count);
		const auto handles = HandlesOf(ReachOf(points, segment, points[at].Position));
		const Vector3 way = at == segment ? handles[1] - handles[0] : handles[3] - handles[2];
		return way.Magnitude() > PLUMB_METRES ? way.Unit() : Heading(run, segment);
	}

	std::unique_ptr<const RiverChannels::Sections> RiverChannels::Make(const RiverPiece &piece) const {
		const RiverStretch run = Runs[piece.Stretch];
		const std::span<const ChannelPoint> points = std::span(Kept).subspan(run.First, run.Count);
		const std::span<const uint32_t> before = std::span(Before).subspan(run.First, run.Count);
		const std::span<const float> ways = std::span(Ways).subspan(run.First, run.Count);
		const uint32_t segments = run.Count - 1, last = before.back();
		const auto wayAt = [&](uint32_t segment, uint32_t index) {
			const float share = static_cast<float>(index - before[segment]) /
								static_cast<float>(before[segment + 1] - before[segment]);
			return ways[segment] + (ways[segment + 1] - ways[segment]) * share;
		};
		// Those upstream whose foam comes down to it, and one more below, which the
		// direction at the end depends on.
		auto segment =
			static_cast<uint32_t>(std::ranges::upper_bound(before, piece.From) - before.begin() - 1);
		uint32_t from = piece.From;
		const float farthest = wayAt(segment, from) - FOAM_REACH;
		while (from > 0 && wayAt(segment, from) >= farthest) {
			from--;
			if (from < before[segment]) segment--;
		}
		const uint32_t to = std::min(piece.From + piece.Steps + 1, last);

		Sections made;
		std::vector<uint32_t> segmentOf;
		// The last fall come past, where it ended and how high it was.
		float foot = ways.front(), height = 0.0f, luck = 0.0f;
		for (uint32_t index = from; index <= to; index++) {
			while (segment + 1 < segments && index >= before[segment + 1])
				segment++;
			const float share = static_cast<float>(index - before[segment]) /
								static_cast<float>(before[segment + 1] - before[segment]);
			const ChannelPoint &a = points[segment], &b = points[segment + 1];
			const Reach reach = ReachOf(points, segment, piece.Place);
			ChannelSection section;
			section.Centre = core::CatmullRomPoint(reach[0], reach[1], reach[2], reach[3], share);
			const float high = a.Position.Y - piece.Place.Y, low = b.Position.Y - piece.Place.Y;
			const float drop = DropAt(share, ArcOf(points, segment));
			section.Centre.Y = high + (low - high) * drop + Rise;
			section.Way = wayAt(segment, index);
			section.HalfWidth = (a.Shape.Width + (b.Shape.Width - a.Shape.Width) * share) * 0.5f;
			section.Depth = std::max(a.Shape.Depth + (b.Shape.Depth - a.Shape.Depth) * share + Rise, 0.0f);
			section.Speed = a.Shape.Speed + (b.Shape.Speed - a.Shape.Speed) * share;
			section.Silt = a.Silt + (b.Silt - a.Silt) * share;
			section.Over = a.Over + (b.Over - a.Over) * drop;
			if (Falls(points, segment)) {
				// A fall may have points on its way down.
				uint32_t lip = segment;
				while (lip > 0 && Falls(points, lip - 1))
					lip--;
				section.Fallen = points[lip].Position.Y - piece.Place.Y + Rise - section.Centre.Y;
				foot = ways[segment + 1];
				height = points[lip].Position.Y - b.Position.Y;
				luck = section.Luck = LuckOf(points[lip].Position, Told ? &ways[lip] : nullptr, Own);
				// Gone by the foot, where it meets the water below at its height.
				const float whole = HeightOf(points, lip);
				section.Dip = DipOf(points, lip, whole, Rise) * std::max(1.0f - section.Fallen / whole, 0.0f);
			} else {
				if (section.Way - foot < FOAM_REACH) {
					section.Fallen = height;
					section.Luck = luck;
				}
				const float lipReach = std::min(LIP_DEPTHS * section.Depth, LONGEST_LIP);
				for (uint32_t lip = segment + 1; lip < segments && ways[lip] - section.Way < lipReach;
					 lip++) {
					if (!Falls(points, lip)) continue;
					section.Dip = DipOf(points, lip, HeightOf(points, lip), Rise) *
								  EaseBetween(1.0f - (ways[lip] - section.Way) / lipReach);
					break;
				}
			}
			section.Dip = std::min(section.Dip, LIP_SHARE * section.Depth);
			made.push_back(section);
			segmentOf.push_back(segment);
		}
		for (size_t index = 0; index < made.size(); index++) {
			ChannelSection &section = made[index];
			const Vector3 before3 = made[index == 0 ? 0 : index - 1].Centre;
			const Vector3 run3 = made[std::min(index + 1, made.size() - 1)].Centre - before3;
			const Vector3 level{run3.X, 0.0f, run3.Z};
			const float flat = level.Magnitude();
			const Vector3 heading = flat > PLUMB_METRES ? level / flat : Heading(run, segmentOf[index]);
			section.Right = {-heading.Z, 0.0f, heading.X};
			section.Along = run3.Magnitude() > PLUMB_METRES ? run3.Unit() : heading;
			float slope = flat > PLUMB_METRES ? std::max(-run3.Y / flat, 0.0f) : FALL_SLOPE;
			// Water is as calm at the lip of a fall as it came there.
			const uint32_t at = segmentOf[index];
			if (from + index == before[at] && Falls(points, at) && (at == 0 || !Falls(points, at - 1))) {
				const Vector3 came = section.Centre - before3;
				const float level3 = std::hypot(came.X, came.Z);
				slope = level3 > PLUMB_METRES ? std::max(-came.Y / level3, 0.0f) : 0.0f;
			}
			section.Rapids = RapidsOf(slope, section.Speed, section.Depth);
		}
		for (size_t index = 0; index < made.size(); index++) {
			ChannelSection &section = made[index];
			section.Foam = section.Rapids;
			if (index == 0) continue;
			const ChannelSection &above = made[index - 1];
			const float carried = std::clamp(
				FOAM_SECONDS * std::fabs(section.Speed) + FOAM_FALL_SHARE * section.Fallen, 1.0f, LONGEST_FOAM
			);
			section.Foam = std::max(section.Foam, above.Foam * std::exp((above.Way - section.Way) / carried));
		}
		const auto first = made.begin() + (piece.From - from);
		return std::make_unique<const Sections>(first, first + piece.Steps + 1);
	}

	std::span<const ChannelSection> RiverChannels::SectionsOf(size_t piece) const {
		std::atomic<const Sections *> &slot = Made[piece];
		const Sections *held = slot.load(std::memory_order_acquire);
		if (held == nullptr) {
			// Two askers at once make the same sections, and the second drops its own.
			auto made = Make(Cut[piece]);
			if (slot.compare_exchange_strong(
					held, made.get(), std::memory_order_acq_rel, std::memory_order_acquire
				))
				held = made.release();
		}
		return *held;
	}

	std::optional<RiverSpot> RiverChannels::At(float x, float z) const {
		std::optional<RiverSpot> best, inStretch;
		float nearest = std::numeric_limits<float>::infinity();
		uint32_t stretch = 0;
		// Beside itself in a bend a river has one surface, the nearest. Two that meet
		// have two.
		const auto settle = [&] {
			if (inStretch && (!best || inStretch->SurfaceY > best->SurfaceY)) best = inStretch;
			inStretch.reset();
			nearest = std::numeric_limits<float>::infinity();
		};
		EachOver(Near, Cut.size(), {{x, 0.0f, z}, {x, 0.0f, z}}, [&](uint32_t id) {
			const RiverPiece &piece = Cut[id];
			if (piece.Stretch != stretch) settle();
			stretch = piece.Stretch;
			const std::span<const ChannelSection> sections = SectionsOf(id);
			const bool last = id + 1 == Cut.size() || Cut[id + 1].Stretch != stretch;
			const float placeX = x - piece.Place.X, placeZ = z - piece.Place.Z;
			for (size_t index = 0; index + 1 < sections.size(); index++) {
				const ChannelSection &a = sections[index], &b = sections[index + 1];
				const float runX = b.Centre.X - a.Centre.X, runZ = b.Centre.Z - a.Centre.Z;
				const float run = runX * runX + runZ * runZ;
				if (!(run > 0.0f)) continue;
				const float along = ((placeX - a.Centre.X) * runX + (placeZ - a.Centre.Z) * runZ) / run;
				const float share = std::clamp(along, 0.0f, 1.0f);
				const float offX = placeX - a.Centre.X - runX * share,
							offZ = placeZ - a.Centre.Z - runZ * share;
				const float squared = offX * offX + offZ * offZ;
				if (!(squared < nearest)) continue;
				const auto mix = [&](float from, float to) { return from + (to - from) * share; };
				const float half = mix(a.HalfWidth, b.HalfWidth);
				if (squared > half * half) continue;
				// A channel is cut straight across at its two ends. Between two sections in a
				// bend the outer bank is round.
				const bool beyond = (along < 0.0f && index == 0 && piece.From == 0) ||
									(along > 1.0f && index + 2 == sections.size() && last);
				if (beyond && std::fabs(along - share) * std::sqrt(run) > OVER_END_METRES) continue;
				const Vector3 right = (a.Right + (b.Right - a.Right) * share).Unit();
				const float side = offX * right.X + offZ * right.Z;
				nearest = squared;
				inStretch = RiverSpot{
					.SurfaceY = piece.Place.Y + mix(a.Centre.Y, b.Centre.Y) -
								ChannelSection::DipAt(mix(a.Dip, b.Dip), side, half),
					.HalfWidth = half,
					.Depth = mix(a.Depth, b.Depth),
					.Speed = mix(a.Speed, b.Speed),
					.Rapids = mix(a.Rapids, b.Rapids),
					.Along = (a.Along + (b.Along - a.Along) * share).Unit(),
					.Side = side,
					.Silt = mix(a.Silt, b.Silt),
					.Over = mix(a.Over, b.Over)
				};
			}
			return true;
		});
		settle();
		return best;
	}

	bool RiverChannels::Touches(const core::AABB &box, float above) const {
		bool touched = false;
		EachOver(Near, Cut.size(), box, [&](uint32_t id) {
			const core::AABB &bounds = Cut[id].Bounds;
			touched = box.Minimum.Y <= bounds.Maximum.Y + above && box.Maximum.Y >= bounds.Minimum.Y - above;
			return !touched;
		});
		return touched;
	}

	void RiverChannels::Over(const core::AABB &box, std::vector<uint32_t> &found) const {
		found.clear();
		EachOver(Near, Cut.size(), box, [&](uint32_t id) {
			found.push_back(id);
			return true;
		});
	}
}
