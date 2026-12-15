#include "Common.hpp"

#include <engine/wormhole/Rider.hpp>

#include <algorithm>
#include <cmath>

namespace engine::wormhole {

	namespace {
		using detail::PlacedState;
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

	RiderStep AdvanceRider(
		const WormholeShape &authored,
		double authoredLens,
		WormholeRider &rider,
		double seconds,
		const MarchSettings &settings
	) {
		const double lensRadius = LensBound(authored, authoredLens);
		RiderStep result;
		result.W = rider.State.Position.W;
		if (!(rider.Speed > 0.0) || !(seconds > 0.0)) {
			return result;
		}
		const double total = rider.Speed * seconds;
		const detail::ResolvedShape shape = detail::Resolve(authored);
		PlacedState placed = detail::Place(shape, rider.State);
		double travelled = 0.0;
		// Stop a rounding hair short rather than take a step of 1e-18.
		const double finish = total - 1e-12 * shape.Feature;
		while (travelled < finish) {
			if (result.Substeps >= settings.MaximumSteps) {
				result.Lost = true;
				break;
			}
			double length = std::min(detail::StepLength(shape, rider.State, settings), total - travelled);
			const std::optional<PlacedState> next = detail::StepHalving(shape, placed, length);
			if (!next) {
				result.Lost = true;
				break;
			}
			const double before = rider.State.Position.W;
			const double after = next->State.Position.W;
			if (!result.CrossedCentre && (before < 0.0) != (after < 0.0)) {
				result.CrossedCentre = true;
				const double fraction = before / (before - after);
				result.CrossingSeconds = (travelled + fraction * length) / rider.Speed;
			}
			placed = *next;
			rider.State = placed.State;
			travelled += length;
			++result.Substeps;
			if (detail::HasLeftLens(shape, lensRadius, rider.State)) {
				result.Left = true;
				result.LeftSide = SideOf(rider.State.Position);
				result.Position = rider.State.Position.Spatial();
				result.Velocity = rider.State.Direction.Spatial().Unit() * rider.Speed;
				result.RemainingSeconds = std::max(total - travelled, 0.0) / rider.Speed;
				break;
			}
		}
		result.W = rider.State.Position.W;
		return result;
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
