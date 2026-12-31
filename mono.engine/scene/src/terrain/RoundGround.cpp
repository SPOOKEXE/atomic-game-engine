// See `engine/scene/terrain/RoundGround.hpp`. One of the files `CMakeLists.txt` compiles
// without fusing products: a server and its clients stand on what comes out of it.

#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace engine::scene {
	namespace {
		struct Offset {
			PlanetPlace Way{};
			double Length = 0.0;
		};
		Offset From(const PlanetPlace &middle, const PlanetPlace &place) {
			const PlanetPlace way{place[0] - middle[0], place[1] - middle[1], place[2] - middle[2]};
			return {way, std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2])};
		}

		// In the very middle every way is out.
		PlanetPlace OutOf(const Offset &offset) {
			if (!(offset.Length > 1.0e-6)) return {0.0, 1.0, 0.0};
			return {
				offset.Way[0] / offset.Length, offset.Way[1] / offset.Length, offset.Way[2] / offset.Length
			};
		}

		// The least of what the bodies give for a place. The nearest first: that is less than how far
		// off all the others are at least, so theirs, of which each may cost microseconds, are not
		// worked out.
		//
		// @param reads What a body gives, from itself and where the place is from its middle.
		template <class Reads>
		double LeastOf(const RoundGround &ground, const PlanetPlace &place, Reads &&reads) {
			const RoundGround::Body &nearest = ground.Nearest(place);
			double least = reads(nearest, From(nearest.Middle, place));
			for (const RoundGround::Body &body : ground.Bodies()) {
				if (&body == &nearest) continue;
				const Offset out = From(body.Middle, place);
				if (out.Length - body.Outer < least) least = std::min(least, reads(body, out));
			}
			return least;
		}
	}

	std::shared_ptr<const RoundGround>
	RoundGround::Make(const PlanetSet &planets, std::span<const std::shared_ptr<const PlanetGround>> lands) {
		auto ground = std::make_shared<RoundGround>();
		const std::span<const PlanetSet::Body> bodies = planets.All();
		for (size_t index = 0; index < std::min(bodies.size(), lands.size()); ++index) {
			const double radius = bodies[index].Planet.Radius;
			const std::shared_ptr<const PlanetGround> &land = lands[index];
			ground->Held.push_back(
				{bodies[index].Middle, radius, radius + land->Lowest(), radius + land->Highest(), land}
			);
			ground->Key = TerrainMix(ground->Key, land->Signature());
		}
		if (ground->Held.empty()) return nullptr;
		if (ground->Key == 0) ground->Key = 1;
		return ground;
	}

	double RoundGround::DistanceAt(const PlanetPlace &place) const {
		return LeastOf(*this, place, [](const Body &body, const Offset &out) {
			return out.Length - body.Radius - body.Land->HeightAt(OutOf(out));
		});
	}

	double RoundGround::RoughAt(const PlanetPlace &place, double slack) const {
		return LeastOf(*this, place, [&](const Body &body, const Offset &out) {
			const double over = out.Length - body.Outer, under = out.Length - body.Inner;
			if (over > slack) return over;
			if (under < -slack) return under;
			// Off by a twentieth of the slack at most.
			return out.Length - body.Radius - body.Land->HeightAt(OutOf(out), slack * 0.5);
		});
	}

	void RoundGround::DistancesAt(std::span<const PlanetPlace> places, std::span<double> out) const {
		Read(places, std::nullopt, out);
	}

	void
	RoundGround::RoughsAt(std::span<const PlanetPlace> places, double slack, std::span<double> out) const {
		Read(places, slack, out);
	}

	void RoundGround::Read(
		std::span<const PlanetPlace> places, std::optional<double> slack, std::span<double> out
	) const {
		// So many of one body at a time.
		constexpr size_t MOST = 64;
		std::array<PlanetPlace, MOST> ways;
		std::array<double, MOST> lengths, heights;
		std::array<size_t, MOST> rows;
		for (size_t at = 0; at < places.size();) {
			const Body &body = Nearest(places[at]);
			size_t count = 0;
			for (; at < places.size() && count < MOST; ++at) {
				if (Held.size() > 1 && &Nearest(places[at]) != &body) break;
				const Offset offset = From(body.Middle, places[at]);
				// The same two ways out as `RoughAt` has.
				if (slack && offset.Length - body.Outer > *slack) {
					out[at] = offset.Length - body.Outer;
					continue;
				}
				if (slack && offset.Length - body.Inner < -*slack) {
					out[at] = offset.Length - body.Inner;
					continue;
				}
				ways[count] = OutOf(offset);
				lengths[count] = offset.Length;
				rows[count++] = at;
			}
			body.Land->HeightsAt(
				std::span(ways).first(count), slack ? *slack * 0.5 : 0.0, std::span(heights).first(count)
			);
			for (size_t row = 0; row < count; ++row)
				out[rows[row]] = lengths[row] - body.Radius - heights[row];
		}
		if (Held.size() < 2) return;
		// Where another body may be nearer still.
		for (size_t at = 0; at < places.size(); ++at) {
			const Body &nearest = Nearest(places[at]);
			const bool other = std::ranges::any_of(Held, [&](const Body &body) {
				return &body != &nearest && From(body.Middle, places[at]).Length - body.Outer < out[at];
			});
			if (other) out[at] = slack ? RoughAt(places[at], *slack) : DistanceAt(places[at]);
		}
	}

	bool RoundGround::IsShore(const PlanetPlace &place, double away) const {
		// Metres under and over the sea that a cliff of `PlanetGround` stands between.
		constexpr double FOOT = 8.0, TOP = 40.0;
		const Body &body = Nearest(place);
		const PlanetMap *const map = body.Land->Map();
		if (map == nullptr || !map->About().HasSea) return false;
		const double land =
			From(body.Middle, place).Length - body.Radius - away - double(map->About().SeaLevel);
		return land > -FOOT && land < TOP;
	}

	bool RoundGround::MayPass(const PlanetPlace &place, double within) const {
		return std::ranges::any_of(Held, [&](const Body &body) {
			const double length = From(body.Middle, place).Length;
			return length <= body.Outer + within && length >= body.Inner - within;
		});
	}

	const RoundGround::Body &RoundGround::Nearest(const PlanetPlace &place) const {
		const Body *best = &Held.front();
		double least = std::numeric_limits<double>::max();
		for (const Body &body : Held) {
			const double away = From(body.Middle, place).Length - body.Radius;
			if (away < least) best = &body, least = away;
		}
		return *best;
	}

	PlanetPlace RoundGround::UpAt(const PlanetPlace &place) const {
		return OutOf(From(Nearest(place).Middle, place));
	}

	double RoundGround::ClearanceAt(const PlanetPlace &place) const {
		double least = std::numeric_limits<double>::max();
		for (const Body &body : Held)
			least = std::min(least, From(body.Middle, place).Length - body.Outer);
		return std::max(least, 0.0);
	}

	void RoundGround::Cross(
		const PlanetPlace &from, const PlanetPlace &way, double reach, std::vector<Stretch> &out
	) const {
		for (const Body &body : Held) {
			const Offset offset = From(body.Middle, from);
			const double along = -(offset.Way[0] * way[0] + offset.Way[1] * way[1] + offset.Way[2] * way[2]);
			// The square of how near the line comes to the middle.
			double side = 0.0;
			for (size_t axis = 0; axis < 3; ++axis) {
				const double part = offset.Way[axis] + way[axis] * along;
				side += part * part;
			}
			const auto half = [&](double radius) {
				const double left = radius * radius - side;
				return radius > 0.0 && left > 0.0 ? std::sqrt(left) : -1.0;
			};
			const double outer = half(body.Outer);
			if (outer < 0.0) continue;
			const auto add = [&](double first, double last) {
				first = std::max(first, 0.0);
				last = std::min(last, reach);
				if (first < last) out.push_back({first, last});
			};
			// Through the solid inside it would have met ground, but for a tunnel, whose bricks
			// are looked at by themselves.
			const double inner = half(body.Inner);
			if (inner < 0.0)
				add(along - outer, along + outer);
			else {
				add(along - outer, along - inner);
				add(along + inner, along + outer);
			}
		}
	}
}
