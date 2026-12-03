#include <engine/wormhole/March.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::wormhole {

	namespace {

		// Newton settles on the surface to this fraction of the feature length.
		constexpr double SETTLE_TOLERANCE = 1e-13;
		constexpr int SETTLE_ITERATIONS = 64;
		constexpr int ROOT_ITERATIONS = 80;
		// Each end of the chord bracket may halve this many times.
		constexpr int BRACKET_HALVINGS = 40;
		// A failed step is retried at half length this many times.
		constexpr int STEP_HALVINGS = 8;

		Double4 Tangent(Double4 direction, Double4 normal) {
			return direction - normal * direction.Dot(normal);
		}

		// The state at the end of a chord: velocity is the chord in the tangent
		// space there, renormalised.
		std::optional<SurfaceState> EndOfChord(const WormholeShape &shape, Double4 start, Double4 chord) {
			const Double4 end = start + chord;
			const Double4 direction = Tangent(chord, SurfaceNormal(shape, end));
			if (!(direction.Length() > 0.0) || !std::isfinite(end.Dot(end))) {
				return std::nullopt;
			}
			return SurfaceState{end, direction.Unit()};
		}

		MarchExit Finish(const SurfaceState &state, double path, int steps, bool lost) {
			MarchExit exit;
			exit.Lost = lost;
			exit.Side = SideOf(state.Position);
			exit.Position = state.Position.Spatial();
			exit.Direction = state.Direction.Spatial().Unit();
			exit.PathLength = path;
			exit.Steps = steps;
			return exit;
		}

		// Distance along a unit direction from inside a sphere to its surface.
		double ToSphere(Double3 origin, Double3 direction, double radius) {
			const double along = origin.Dot(direction);
			const double inside = origin.Dot(origin) - radius * radius;
			return -along + std::sqrt(std::max(along * along - inside, 0.0));
		}

		// A step clamped to the settings' bounds. The minimum wins when the bounds
		// cross (a mouth smaller than its own feature floor), so a march always
		// progresses; std::clamp asserts on crossed bounds.
		double Bounded(double step, const MarchSettings &settings) {
			return std::max(std::min(step, settings.MaximumStep), settings.MinimumStep);
		}

		bool OnFlatSheet(const WormholeShape &shape, const SurfaceState &state) {
			return ThroatDistance(shape, state.Position) >
				   EffectiveSoftness(shape) + 1e-9 * FeatureLength(shape);
		}

	}

	MarchSettings RenderSettings(const WormholeShape &shape) {
		MarchSettings settings;
		settings.MaximumSteps = 96;
		settings.StepScale = 0.5;
		settings.MinimumStep = 0.05 * FeatureLength(shape);
		settings.MaximumStep = 0.25 * BoundingRadius(shape);
		return settings;
	}

	MarchSettings ReferenceSettings(const WormholeShape &shape) {
		MarchSettings settings;
		settings.MaximumSteps = 1'000'000;
		settings.StepScale = 0.05;
		settings.MinimumStep = 0.002 * FeatureLength(shape);
		settings.MaximumStep = 0.025 * BoundingRadius(shape);
		return settings;
	}

	MarchSettings RiderSettings(const WormholeShape &shape) {
		MarchSettings settings = RenderSettings(shape);
		settings.MaximumSteps = 4096;
		settings.StepScale = 0.1;
		return settings;
	}

	MarchSettings FixedStepSettings(double step, int maximumSteps) {
		MarchSettings settings;
		settings.MaximumSteps = maximumSteps;
		settings.FixedStep = step;
		settings.MinimumStep = step;
		settings.MaximumStep = step;
		return settings;
	}

	std::optional<SurfaceState> Settle(const WormholeShape &shape, Double4 position, Double4 direction) {
		const double tolerance = SETTLE_TOLERANCE * FeatureLength(shape);
		for (int iteration = 0; iteration < SETTLE_ITERATIONS; ++iteration) {
			const double distance = SurfaceDistance(shape, position);
			if (!std::isfinite(distance)) {
				return std::nullopt;
			}
			if (std::abs(distance) <= tolerance) {
				break;
			}
			position = position - SurfaceNormal(shape, position) * distance;
		}
		const Double4 tangent = Tangent(direction, SurfaceNormal(shape, position));
		if (!(tangent.Length() > 1e-12)) {
			return std::nullopt;
		}
		return SurfaceState{position, tangent.Unit()};
	}

	std::optional<SurfaceState>
	PlaceOnSide(const WormholeShape &shape, MouthSide side, Double3 position, Double3 direction) {
		const double depth = EffectiveDepth(shape);
		const double w = side == MouthSide::A ? -depth : depth;
		return Settle(
			shape, {position.X, position.Y, position.Z, w}, {direction.X, direction.Y, direction.Z, 0.0}
		);
	}

	double StepLength(const WormholeShape &shape, const SurfaceState &state, const MarchSettings &settings) {
		if (settings.FixedStep > 0.0) {
			return settings.FixedStep;
		}
		const double depth = EffectiveDepth(shape);
		const double softness = EffectiveSoftness(shape);
		const double toShape = ThroatDistance(shape, state.Position);
		// On a flat sheet the next rim blend is at least toShape - softness away and
		// the path to it is straight, so that whole distance is one exact step
		// (sphere tracing, unscaled).
		if (toShape > softness) {
			return Bounded(toShape - softness + settings.MinimumStep, settings);
		}
		// In the blend or on the throat wall: the way to the nearer rim, capped at
		// the feature length because the wall itself bends on that scale (a thin
		// box's edges, a squashed waist), and no finer than the blend radius.
		const double toRim = std::max(depth - std::abs(state.Position.W), 0.0);
		const double feature =
			std::max(std::max(toShape, 0.0) + std::min(toRim, FeatureLength(shape)), softness);
		return Bounded(settings.StepScale * feature, settings);
	}

	std::optional<SurfaceState> Step(const WormholeShape &shape, const SurfaceState &state, double length) {
		const Double4 start = state.Position;
		const Double4 normal = SurfaceNormal(shape, start);
		const Double4 velocity = Tangent(state.Direction, normal).Unit();
		// The chord leaves at angle `turn` from the velocity toward the normal. The
		// field is positive toward the normal and negative away, so a bracket in
		// (-quarter turn, +quarter turn) holds the root nearest the straight chord.
		const auto chord = [&](double turn) {
			return (velocity * std::cos(turn) + normal * std::sin(turn)) * length;
		};
		const auto field = [&](double turn) { return SurfaceDistance(shape, start + chord(turn)); };

		double turn = 0.0;
		double value = field(turn);
		if (value == 0.0) {
			return EndOfChord(shape, start, chord(turn));
		}
		// Shrink each end of the bracket until it has the right sign: a long chord
		// over a thin throat can reach the far sheet at a quarter turn.
		double low = -0.5 * std::numbers::pi;
		double high = 0.5 * std::numbers::pi;
		for (int halving = 0; halving < BRACKET_HALVINGS && !(field(low) < 0.0); ++halving) {
			low *= 0.5;
		}
		for (int halving = 0; halving < BRACKET_HALVINGS && !(field(high) > 0.0); ++halving) {
			high *= 0.5;
		}
		if (!(field(low) < 0.0 && field(high) > 0.0)) {
			return std::nullopt;
		}
		// Safeguarded Newton from the straight chord, bisecting whenever Newton
		// leaves the bracket. Converging to rounding is what makes a reversed step
		// land on the start.
		const double probe = 1e-7;
		for (int iteration = 0; iteration < ROOT_ITERATIONS && value != 0.0; ++iteration) {
			(value < 0.0 ? low : high) = turn;
			const double slope = (field(turn + probe) - field(turn - probe)) / (2.0 * probe);
			double next = turn - value / slope;
			if (!std::isfinite(next) || next <= low || next >= high) {
				next = 0.5 * (low + high);
			}
			const double change = std::abs(next - turn);
			turn = next;
			value = field(turn);
			if (change <= 1e-16 || high - low <= 1e-16) {
				break;
			}
		}
		return EndOfChord(shape, start, chord(turn));
	}

	bool HasLeftLens(const WormholeShape &shape, double lensRadius, const SurfaceState &state) {
		const Double3 position = state.Position.Spatial();
		return position.Dot(position) >= lensRadius * lensRadius &&
			   position.Dot(state.Direction.Spatial()) >= 0.0 && OnFlatSheet(shape, state);
	}

	MarchExit MarchFrom(
		const WormholeShape &shape,
		double authoredLens,
		const SurfaceState &start,
		const MarchSettings &settings
	) {
		const double lensRadius = LensBound(shape, authoredLens);
		const double bound = BoundingRadius(shape);
		SurfaceState state = start;
		double path = 0.0;
		std::vector<SurfaceState> trace;
		for (int steps = 0; steps < settings.MaximumSteps;) {
			double length = StepLength(shape, state, settings);
			std::optional<SurfaceState> next = Step(shape, state, length);
			for (int halving = 0; !next && halving < STEP_HALVINGS; ++halving) {
				length *= 0.5;
				next = Step(shape, state, length);
			}
			if (!next) {
				MarchExit exit = Finish(state, path, steps, true);
				exit.Trace = std::move(trace);
				return exit;
			}
			state = *next;
			path += length;
			++steps;
			if (settings.RecordTrace) {
				trace.push_back(state);
			}
			if (HasLeftLens(shape, lensRadius, state)) {
				MarchExit exit = Finish(state, path, steps, false);
				exit.Trace = std::move(trace);
				return exit;
			}
			// Adaptive marches finish a flat run outward in one straight move: past
			// the bounding radius, moving away, nothing can bend the ray again.
			const Double3 position = state.Position.Spatial();
			const Double3 direction = state.Direction.Spatial().Unit();
			if (settings.FixedStep <= 0.0 && position.Length() > bound && position.Dot(direction) >= 0.0 &&
				OnFlatSheet(shape, state)) {
				const double run = ToSphere(position, direction, lensRadius);
				MarchExit exit = Finish(state, path + run, steps, false);
				exit.Position = position + direction * run;
				exit.Direction = direction;
				exit.Trace = std::move(trace);
				return exit;
			}
		}
		MarchExit exit = Finish(state, path, settings.MaximumSteps, true);
		exit.Trace = std::move(trace);
		return exit;
	}

	MarchExit March(
		const WormholeShape &shape, double authoredLens, const WormholeRay &ray, const MarchSettings &settings
	) {
		const double lensRadius = LensBound(shape, authoredLens);
		const Double3 direction = ray.Direction.Unit();
		MarchExit unchanged;
		unchanged.Side = ray.Side;
		unchanged.Position = ray.Origin;
		unchanged.Direction = direction;
		if (direction.Length() == 0.0) {
			unchanged.Lost = true;
			return unchanged;
		}
		Double3 origin = ray.Origin;
		double run = 0.0;
		const double along = origin.Dot(direction);
		const double outside = origin.Dot(origin) - lensRadius * lensRadius;
		if (outside > 0.0) {
			const double discriminant = along * along - outside;
			if (along >= 0.0 || discriminant <= 0.0) {
				return unchanged;
			}
			run = -along - std::sqrt(discriminant);
			if (settings.FixedStep > 0.0) {
				run = std::floor(run / settings.FixedStep) * settings.FixedStep;
			}
			origin = origin + direction * run;
		}
		const std::optional<SurfaceState> start = PlaceOnSide(shape, ray.Side, origin, direction);
		if (!start) {
			unchanged.Lost = true;
			return unchanged;
		}
		MarchExit exit = MarchFrom(shape, lensRadius, *start, settings);
		exit.PathLength += run;
		return exit;
	}

}
