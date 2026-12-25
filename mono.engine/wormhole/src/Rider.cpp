#include "Common.hpp"

#include <engine/wormhole/Rider.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <cmath>

namespace engine::wormhole {

	namespace {
		using detail::SETTLE_ITERATIONS;
	}

	namespace {
		// The nearest point a body could have come in by, for one that starts inside a
		// mouth: pushed there by others, or let go there. Neither sheet reaches in
		// there, so a rider placed at the point itself is lost on its first step, and
		// put back it is lost again every tick after. A doorway is come into by a
		// face, never by its rim. From the very middle it is the way it came.
		Double3 WhereItCameIn(const WormholeShape &shape, Double3 position, Double3 heading) {
			constexpr int PUSHES = 16;
			const bool thin = IsThinShape(shape);
			const double probe = 1e-6 * BoundingRadius(shape);
			for (int push = 0; push < PUSHES; ++push) {
				const double inside = -CaptureDistance(shape, position);
				if (!(inside > 0.0)) break;
				if (thin) {
					const double half = std::abs(position.Z) - CaptureDistance(shape, {0.0, 0.0, position.Z});
					const bool front = position.Z != 0.0 ? position.Z > 0.0 : heading.Z <= 0.0;
					position.Z = front ? half : -half;
					break;
				}
				const auto slope = [&](Double3 along) {
					return CaptureDistance(shape, position + along * probe) -
						   CaptureDistance(shape, position - along * probe);
				};
				const Double3 out{slope({1.0, 0.0, 0.0}), slope({0.0, 1.0, 0.0}), slope({0.0, 0.0, 1.0})};
				position = position + (out.Length() > 0.0 ? out.Unit() : heading * -1.0) * inside;
			}
			return position;
		}
	}

	std::optional<WormholeRider>
	EnterRider(const WormholeShape &shape, MouthSide side, Double3 position, Double3 velocity) {
		const double speed = velocity.Length();
		const Double3 heading = speed > 0.0 ? velocity * (1.0 / speed) : Double3{1.0, 0.0, 0.0};
		const std::optional<SurfaceState> state =
			PlaceOnSide(shape, side, WhereItCameIn(shape, position, heading), heading);
		if (!state) {
			return std::nullopt;
		}
		return WormholeRider{*state, speed};
	}

	bool RescaleRider(WormholeRider &rider, const WormholeShape &from, const WormholeShape &target) {
		const detail::ResolvedShape to = detail::Resolve(target);
		const double fraction = rider.State.Position.W / EffectiveDepth(from);
		Double4 position = rider.State.Position;
		position.W = fraction * to.Depth;
		const double tolerance = 1e-13 * to.Feature;
		const double probe = 1e-6 * to.Feature;
		// Newton in XYZ only, so w keeps its fraction. Inside the throat the wall
		// at this w comes first (the full field there can be the flat sheet's,
		// with no XYZ gradient), then the full field settles the rim blend.
		const auto settle = [&](auto field) {
			for (int iteration = 0; iteration < SETTLE_ITERATIONS; ++iteration) {
				const double distance = field(position);
				if (!std::isfinite(distance)) {
					return false;
				}
				if (std::abs(distance) <= tolerance) {
					return true;
				}
				const auto along = [&](Double4 axis) {
					return (field(position + axis * probe) - field(position - axis * probe)) / (2.0 * probe);
				};
				const Double3 gradient{
					along({1.0, 0.0, 0.0, 0.0}), along({0.0, 1.0, 0.0, 0.0}), along({0.0, 0.0, 1.0, 0.0})
				};
				const double squared = gradient.Dot(gradient);
				if (!(squared > 1e-12)) {
					return false;
				}
				const Double3 move = gradient * (distance / squared);
				position.X -= move.X;
				position.Y -= move.Y;
				position.Z -= move.Z;
			}
			return true;
		};
		const bool onSheet = std::abs(fraction) >= 1.0;
		if (!onSheet && !settle([&](Double4 point) { return detail::ThroatDistance(to, point); })) {
			return false;
		}
		if (!settle([&](Double4 point) { return detail::SurfaceDistance(to, point); })) {
			return false;
		}
		const Double4 normal = detail::SurfaceNormal(to, position);
		const Double4 tangent = rider.State.Direction - normal * rider.State.Direction.Dot(normal);
		if (!(tangent.Length() > 1e-12)) {
			return false;
		}
		rider.State = {position, tangent.Unit()};
		return true;
	}

}
