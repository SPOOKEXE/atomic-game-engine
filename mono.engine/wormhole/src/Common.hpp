#pragma once

// Helpers the surface march, riders and traversal share. One copy, so the
// module's unity build (release, bench) sees each name once.

#include <engine/wormhole/March.hpp>
#include <engine/wormhole/Shape.hpp>

#include <algorithm>
#include <optional>

namespace engine::wormhole::detail {
	// Settling a point onto the surface gives up after this many iterations.
	inline constexpr int SETTLE_ITERATIONS = 64;
	// A failed step is retried at half length this many times.
	inline constexpr int STEP_HALVINGS = 8;

	// The library's length floor and cap.
	inline double Floor(double length) {
		if (!(length >= MINIMUM_LENGTH)) return MINIMUM_LENGTH;
		return std::min(length, MAXIMUM_LENGTH);
	}

	// A shape with its floors, caps and derived lengths worked out. One field
	// lookup reads all of them and a march makes thousands of lookups, so every
	// loop here resolves the shape once and passes this down.
	struct ResolvedShape {
		ShapeKind Kind = ShapeKind::Sphere;
		// Each length floored and capped.
		Double3 Size;
		double Depth = 0.0;
		double Squash = 1.0;
		double Softness = 0.0;
		double Feature = 0.0;
		// `BoundingRadius` of the shape.
		double Bound = 0.0;
	};
	ResolvedShape Resolve(const WormholeShape &shape);

	// `wormhole::SquashScale` on a resolved shape.
	double SquashScale(const ResolvedShape &shape, double w);
	// Distance to the mouth shape's cross-section at height w (squash applied).
	double ThroatDistance(const ResolvedShape &shape, Double4 point);
	// The public functions of the same names, on a resolved shape.
	double SurfaceDistance(const ResolvedShape &shape, Double4 point);
	Double4 SurfaceNormal(const ResolvedShape &shape, Double4 point);
	// The adaptive step length at a state.
	double StepLength(const ResolvedShape &shape, const SurfaceState &state, const MarchSettings &settings);
	// `StepLength` for a rider, which may walk along an opening instead of through
	// it: longer where the way ahead is straight. Rays keep the shader's steps.
	double
	RiderStepLength(const ResolvedShape &shape, const SurfaceState &state, const MarchSettings &settings);
	// Whether a state is on a flat sheet outside the lens, moving away from the mouth.
	bool HasLeftLens(const ResolvedShape &shape, double lensRadius, const SurfaceState &state);

	// A state with the surface normal there, which one step computes for its end
	// and the next needs for its start.
	struct PlacedState {
		SurfaceState State;
		Double4 Normal;
	};
	PlacedState Place(const ResolvedShape &shape, const SurfaceState &state);
	// One chord step of the given length. Empty when no surface point is found
	// within a quarter turn of the velocity (the step is too long for the bend).
	std::optional<PlacedState> Step(const ResolvedShape &shape, const PlacedState &from, double length);
	// `Step`, retried at half the length up to STEP_HALVINGS times. `length` comes
	// back as the length taken.
	std::optional<PlacedState>
	StepHalving(const ResolvedShape &shape, const PlacedState &from, double &length);

	// Whether a surface state is on a flat sheet, past the rim blend.
	inline bool OnFlatSheet(const ResolvedShape &shape, const SurfaceState &state) {
		return ThroatDistance(shape, state.Position) > shape.Softness + 1e-9 * shape.Feature;
	}

	// The part of `vector` tangent to the surface with unit `normal`.
	inline Double4 Tangent(Double4 vector, Double4 normal) {
		return vector - normal * vector.Dot(normal);
	}
}
