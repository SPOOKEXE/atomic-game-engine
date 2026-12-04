#include "Common.hpp"

#include <engine/wormhole/Rider.hpp>

#include <algorithm>
#include <cmath>

namespace engine::wormhole {

	namespace {
		using detail::SETTLE_ITERATIONS;
		using detail::STEP_HALVINGS;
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
		const WormholeShape &shape,
		double authoredLens,
		WormholeRider &rider,
		double seconds,
		const MarchSettings &settings
	) {
		const double lensRadius = LensBound(shape, authoredLens);
		RiderStep result;
		result.W = rider.State.Position.W;
		if (!(rider.Speed > 0.0) || !(seconds > 0.0)) {
			return result;
		}
		const double total = rider.Speed * seconds;
		double travelled = 0.0;
		// Stop a rounding hair short rather than take a step of 1e-18.
		const double finish = total - 1e-12 * FeatureLength(shape);
		while (travelled < finish) {
			if (result.Substeps >= settings.MaximumSteps) {
				result.Lost = true;
				break;
			}
			double length = std::min(StepLength(shape, rider.State, settings), total - travelled);
			std::optional<SurfaceState> next = Step(shape, rider.State, length);
			for (int halving = 0; !next && halving < STEP_HALVINGS; ++halving) {
				length *= 0.5;
				next = Step(shape, rider.State, length);
			}
			if (!next) {
				result.Lost = true;
				break;
			}
			const double before = rider.State.Position.W;
			const double after = next->Position.W;
			if (!result.CrossedCentre && (before < 0.0) != (after < 0.0)) {
				result.CrossedCentre = true;
				const double fraction = before / (before - after);
				result.CrossingSeconds = (travelled + fraction * length) / rider.Speed;
			}
			rider.State = *next;
			travelled += length;
			++result.Substeps;
			if (HasLeftLens(shape, lensRadius, rider.State)) {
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

	bool RescaleRider(WormholeRider &rider, const WormholeShape &from, const WormholeShape &to) {
		const double fraction = rider.State.Position.W / EffectiveDepth(from);
		Double4 position = rider.State.Position;
		position.W = fraction * EffectiveDepth(to);
		const double tolerance = 1e-13 * FeatureLength(to);
		const double probe = 1e-6 * FeatureLength(to);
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
		if (!onSheet && !settle([&](Double4 point) { return ThroatDistance(to, point); })) {
			return false;
		}
		if (!settle([&](Double4 point) { return SurfaceDistance(to, point); })) {
			return false;
		}
		const Double4 normal = SurfaceNormal(to, position);
		const Double4 tangent = rider.State.Direction - normal * rider.State.Direction.Dot(normal);
		if (!(tangent.Length() > 1e-12)) {
			return false;
		}
		rider.State = {position, tangent.Unit()};
		return true;
	}

}
