#include "Common.hpp"

#include <engine/wormhole/Rider.hpp>

#include <cmath>

namespace engine::wormhole {

	namespace {
		using detail::SETTLE_ITERATIONS;
	}

	std::optional<WormholeRider>
	EnterRider(const WormholeShape &shape, MouthSide side, Double3 position, Double3 velocity) {
		const double speed = velocity.Length();
		const Double3 heading = speed > 0.0 ? velocity * (1.0 / speed) : Double3{1.0, 0.0, 0.0};
		const std::optional<SurfaceState> state = PlaceOnSide(shape, side, position, heading);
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
