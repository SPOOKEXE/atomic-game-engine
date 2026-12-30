// See RoundRivers.hpp.

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/water/RoundRivers.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::water {
	namespace {
		using scene::PlanetPlace;
		using scene::PlanetRivers;

		// Metres that a river is drawn under the still water it has run into, so that only one of the
		// two is seen.
		constexpr double LAID_UNDER = 0.4;
		// So close to the level of still water it is a part of that.
		constexpr double LAID_LEVEL = 0.02;
		// How much of what is round a place has to be a lake for its water to cover the middle of a river.
		constexpr float LAID_IN_LAKE = 0.3f;
		// The same for a picture from afar. Ground drawn coarse covers the narrow arms of a lake, and a line
		// goes on through those, but it would be seen on the bed of a wide one.
		constexpr float LAID_IN_WIDE_LAKE = 0.9f;

		double LaidDot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}

		// A point of a river in the window.
		struct LaidPoint {
			double X = 0.0, Z = 0.0, Level = 0.0, Width = 0.0, Depth = 0.0, Speed = 0.0;
			// Whose it is, and how many of the points of that one come before it.
			uint32_t Node = 0;
			double At = 0.0;
			// Whether other water covers it.
			bool Still = false;
		};

		// Between the second and the third of four points, by the curve that the bed goes by.
		LaidPoint LaidBetween(const std::array<const LaidPoint *, 4> &by, double t) {
			const auto curve = [&](double LaidPoint::*of) {
				const double a = by[0]->*of, b = by[1]->*of, c = by[2]->*of, d = by[3]->*of;
				return b + 0.5 * t *
							   (c - a + t * (2.0 * a - 5.0 * b + 4.0 * c - d + t * (3.0 * (b - c) + d - a)));
			};
			const auto line = [&](double LaidPoint::*of) {
				return by[1]->*of + (by[2]->*of - by[1]->*of) * t;
			};
			LaidPoint out;
			out.X = curve(&LaidPoint::X), out.Z = curve(&LaidPoint::Z);
			out.Level = line(&LaidPoint::Level), out.Width = line(&LaidPoint::Width);
			out.Depth = line(&LaidPoint::Depth), out.Speed = line(&LaidPoint::Speed);
			out.Node = by[1]->Node, out.At = by[1]->At + t;
			out.Still = by[1]->Still && by[2]->Still;
			return out;
		}

		// The rivers of a chain, each the main one that comes to the next.
		struct LaidChain {
			std::vector<uint32_t> Nodes;
			std::vector<LaidPoint> Points;
			// Which one it runs into, or none, and how many others that one runs into in turn.
			uint32_t Into = PlanetRivers::NOWHERE;
			uint32_t Ends = 0;
			// Where the ones that come to it do, by `LaidPoint::Node` and `LaidPoint::At`.
			std::vector<std::pair<uint32_t, double>> Meets;
		};
	}

	std::array<double, 2> RiverWindow::To(const PlanetPlace &way) const {
		const double x = LaidDot(way, AxisX), z = LaidDot(way, AxisZ);
		const double aside = std::sqrt(x * x + z * z);
		if (!(aside > 0.0)) return {0.0, 0.0};
		const double far = Radius * std::atan2(aside, LaidDot(way, Up)) / aside;
		return {x * far, z * far};
	}

	PlanetPlace RiverWindow::WayAt(double x, double z) const {
		const double far = std::sqrt(x * x + z * z);
		if (!(far > 0.0)) return Up;
		const double up = std::cos(far / Radius), aside = std::sin(far / Radius) / far;
		PlanetPlace out;
		for (size_t axis = 0; axis < 3; ++axis)
			out[axis] = Up[axis] * up + (AxisX[axis] * x + AxisZ[axis] * z) * aside;
		return out;
	}

	RiverWindow
	LayRivers(const RoundWater::Ball &ball, const PlanetPlace &up, double reach, RiverDetail detail) {
		const bool lines = detail == RiverDetail::Lines;
		RiverWindow window;
		window.Radius = ball.Radius;
		window.Reach = std::min(reach, (lines ? 0.25 : 0.1) * ball.Radius);
		window.Up = up;
		// Any way along the ground does. The one across the axis it leans on least is never short.
		const size_t least = std::abs(up[0]) < 0.6 ? 0 : 1;
		PlanetPlace x{};
		for (size_t axis = 0; axis < 3; ++axis)
			x[axis] = (axis == least ? 1.0 : 0.0) - up[least] * up[axis];
		const double length = std::sqrt(LaidDot(x, x));
		for (double &part : x)
			part /= length;
		window.AxisX = x;
		window.AxisZ = {
			x[1] * up[2] - x[2] * up[1], x[2] * up[0] - x[0] * up[2], x[0] * up[1] - x[1] * up[0]
		};

		const PlanetRivers *const rivers = ball.Land != nullptr ? ball.Land->AllRivers() : nullptr;
		if (rivers == nullptr) return window;
		const std::span<const PlanetRivers::Node> nodes = rivers->Nodes();
		constexpr uint32_t NOWHERE = PlanetRivers::NOWHERE, POINTS = PlanetRivers::POINTS;

		// Those that may come near: none is longer than the way from its start to its end is by much.
		std::unordered_map<uint32_t, uint32_t> chainOf;
		const double wide = std::cos(std::min(window.Reach / ball.Radius, 1.5));
		std::vector<uint32_t> near;
		for (uint32_t at = 0; at < nodes.size(); ++at) {
			const PlanetRivers::Node &node = nodes[at];
			if (node.Next == NOWHERE) continue;
			if (LaidDot(node.Way, up) < wide && LaidDot(nodes[node.Next].Way, up) < wide) continue;
			near.push_back(at);
			chainOf.emplace(at, NOWHERE);
		}
		const auto runsOn = [&](uint32_t at) {
			const PlanetRivers::Node &node = nodes[at];
			return node.Into == NOWHERE && nodes[node.Next].Main == at && chainOf.contains(node.Next);
		};
		std::vector<LaidChain> chains;
		for (const uint32_t first : near) {
			const uint32_t before = nodes[first].Main;
			if (before != NOWHERE && chainOf.contains(before) && runsOn(before)) continue;
			LaidChain &chain = chains.emplace_back();
			for (uint32_t at = first;; at = nodes[at].Next) {
				chainOf[at] = uint32_t(chains.size() - 1);
				chain.Nodes.push_back(at);
				if (!runsOn(at)) break;
			}
		}
		for (LaidChain &chain : chains) {
			const PlanetRivers::Node &last = nodes[chain.Nodes.back()];
			const uint32_t other = last.Into != NOWHERE ? last.Into : last.Next;
			const auto into = chainOf.find(other);
			if (into == chainOf.end() || &chains[into->second] == &chain) continue;
			chain.Into = into->second;
			chains[chain.Into].Meets.emplace_back(
				other, last.Into != NOWHERE ? double(last.There) * POINTS : 0.0
			);
		}
		for (LaidChain &chain : chains)
			// No ring is longer than all of them, and there is none.
			for (uint32_t at = chain.Into; at != NOWHERE && chain.Ends <= chains.size(); at = chains[at].Into)
				++chain.Ends;

		const auto still = [&](const PlanetRivers::Point &point) {
			if (ball.HasSea && point.Level <= ball.Sea + LAID_LEVEL) return true;
			const scene::PlanetLake lake = ball.Land->LakeAt(point.Way);
			return lake.Share > (lines ? LAID_IN_WIDE_LAKE : LAID_IN_LAKE) &&
				   point.Level <= double(lake.Level) + LAID_LEVEL;
		};
		for (LaidChain &chain : chains) {
			std::vector<LaidPoint> &points = chain.Points;
			for (const uint32_t at : chain.Nodes) {
				const auto course = rivers->PointsFrom(at);
				const bool ends = at == chain.Nodes.back();
				for (uint32_t point = 0; point < POINTS + (ends ? 1 : 0); ++point) {
					const PlanetRivers::Point &from = course[point];
					const std::array<double, 2> place = window.To(from.Way);
					points.push_back(
						{place[0],
						 place[1],
						 from.Level,
						 from.Width,
						 from.Depth,
						 from.Speed,
						 at,
						 double(point),
						 still(from)}
					);
				}
			}
		}

		// Between those points the curve of `RiverChannels` is another one than that of the bed, so it
		// gets three more between each two, and the places where others come in.
		std::vector<ChannelPoint> all;
		std::vector<RiverStretch> stretches;
		struct Meeting {
			uint32_t Node;
			double At;
			uint32_t Point;
		};
		std::vector<Meeting> meetings;
		std::vector<std::pair<size_t, uint32_t>> waits;
		std::vector<uint32_t> order(chains.size());
		for (uint32_t at = 0; at < order.size(); ++at)
			order[at] = at;
		std::ranges::stable_sort(order, std::ranges::greater{}, [&](uint32_t at) { return chains[at].Ends; });
		std::vector<LaidPoint> finer;
		for (const uint32_t which : order) {
			const LaidChain &chain = chains[which];
			const std::vector<LaidPoint> &points = chain.Points;
			finer.clear();
			for (size_t at = 0; at + 1 < points.size(); ++at) {
				const LaidPoint past{
					2.0 * points[at].X - points[at + 1].X, 2.0 * points[at].Z - points[at + 1].Z
				};
				const LaidPoint beyond{
					2.0 * points[at + 1].X - points[at].X, 2.0 * points[at + 1].Z - points[at].Z
				};
				const std::array<const LaidPoint *, 4> by{
					at > 0 ? &points[at - 1] : &past,
					&points[at],
					&points[at + 1],
					at + 2 < points.size() ? &points[at + 2] : &beyond
				};
				finer.push_back(points[at]);
				if (lines) continue;
				std::vector<double> shares{0.25, 0.5, 0.75};
				for (const auto &[node, meets] : chain.Meets) {
					const double share = meets - points[at].At;
					const bool known = std::ranges::any_of(shares, [&](double other) {
						return std::abs(other - share) < 0.02;
					});
					if (node == points[at].Node && share > 0.02 && share < 0.98 && !known)
						shares.push_back(share);
				}
				std::ranges::sort(shares);
				for (const double share : shares)
					finer.push_back(LaidBetween(by, share));
			}
			finer.push_back(points.back());

			// Runs of what other water does not cover, each with a point in that at both ends and one
			// under it past those.
			const auto shown = [&](size_t at) {
				return !finer[at].Still || (at > 0 && !finer[at - 1].Still) ||
					   (at + 1 < finer.size() && !finer[at + 1].Still);
			};
			const auto kept = [&](size_t at) {
				return shown(at) || (at > 0 && shown(at - 1)) || (at + 1 < finer.size() && shown(at + 1));
			};
			for (size_t from = 0; from < finer.size(); ++from) {
				if (!kept(from)) continue;
				RiverStretch stretch;
				stretch.First = uint32_t(all.size());
				size_t to = from;
				for (; to < finer.size() && kept(to); ++to) {
					const LaidPoint &point = finer[to];
					meetings.push_back({point.Node, point.At, uint32_t(all.size())});
					ChannelPoint laid;
					laid.Position = {
						float(point.X), float(point.Level - (shown(to) ? 0.0 : LAID_UNDER)), float(point.Z)
					};
					laid.Shape.Width = float(point.Width);
					laid.Shape.Depth = float(point.Depth);
					laid.Shape.Speed = float(point.Speed);
					all.push_back(laid);
				}
				stretch.Count = uint32_t(all.size()) - stretch.First;
				if (stretch.Count < 2) {
					all.resize(stretch.First);
					meetings.resize(stretch.First);
				} else {
					if (to == finer.size() && chain.Into != NOWHERE && !finer.back().Still)
						waits.emplace_back(stretches.size(), which);
					stretches.push_back(stretch);
				}
				from = to;
			}
		}
		if (lines) {
			window.Points = std::move(all);
			window.Stretches = std::move(stretches);
			return window;
		}
		for (const auto &[stretch, which] : waits) {
			const PlanetRivers::Node &last = nodes[chains[which].Nodes.back()];
			const uint32_t other = last.Into != NOWHERE ? last.Into : last.Next;
			const double meets = last.Into != NOWHERE ? double(last.There) * POINTS : 0.0;
			const Meeting *best = nullptr;
			for (const Meeting &meeting : meetings)
				if (meeting.Node == other &&
					(best == nullptr || std::abs(meeting.At - meets) < std::abs(best->At - meets)))
					best = &meeting;
			if (best != nullptr && std::abs(best->At - meets) < 0.03) stretches[stretch].Into = best->Point;
		}
		if (!stretches.empty()) window.Channels = std::make_shared<const RiverChannels>(all, stretches, 0.0f);
		return window;
	}
}
