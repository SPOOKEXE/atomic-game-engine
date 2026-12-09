#pragma once

// The sphere fast path: one 2D table answers every ray through a sphere mouth.
//
// A sphere mouth's surface is symmetric under rotations of XYZ, so it is a
// surface of revolution with profile (rho(l), w(l)) and metric
// dl^2 + rho(l)^2 dphi^2, the Ellis form. A ray stays in the plane through the
// eye, the mouth centre and its direction. The bake takes the profile from a
// fine radial march (so the table and the general march share one surface),
// then integrates each ray with RK4 on the reduced equations.
//
// Table axes: l, the signed arc length along the profile, over the curved part
// only, from -FlatLength (side A) through w = 0 to +FlatLength (side B), since
// an eye on a flat sheet first runs straight to that edge; and theta in [0, pi], the angle between the ray
// and +l (the direction toward B through the throat; on side A that is toward the centre, on side B away from
// it). The angle axis is warped: thirds of it cover [0, c], [c, pi - c] and [pi - c, pi], where c is the
// critical angle whose impact parameter equals the waist radius, packed toward c and pi - c, where the exit
// angle diverges (the photon ring). Angles in a sample are in the ray plane, measured from the eye's radial
// direction toward the ray's sideways component. They are integrated, not wrapped, so neighbours interpolate
// without seams.
//
// @tier L2 · shared

#include <engine/wormhole/March.hpp>
#include <engine/wormhole/Shape.hpp>

#include <atomic>
#include <optional>
#include <vector>

namespace engine::wormhole {

	// The profile of a sphere mouth's surface, sampled uniformly in l.
	struct LensProfile {
		// l between samples.
		double Spacing = 0.0;
		// l at the B lens boundary; the A boundary is -HalfLength.
		double HalfLength = 0.0;
		// The narrowest rho along the profile. A ray with impact parameter below it
		// passes through; above it, it turns back.
		double WaistRadius = 0.0;
		// Beyond |l| = FlatLength the profile is a straight line (flat space).
		double FlatLength = 0.0;
		// rho = |XYZ| at l = -HalfLength + index * Spacing.
		std::vector<double> Radius;
		// w at the same l.
		std::vector<double> W;
	};

	// One table cell: where the ray from (l, theta) leaves the lens.
	struct LensSample {
		// +1 for B, -1 for A, 0 for lost (an orbit past the turn limit).
		double Side = 0.0;
		// Exit direction angle in the ray plane.
		double DirectionAngle = 0.0;
		// Angle of the exit point on the lens sphere, in the ray plane.
		double PositionAngle = 0.0;
		// Surface distance from the eye to the lens boundary.
		double Distance = 0.0;
	};

	// A baked table for one sphere mouth and lens radius.
	struct LensTable {
		WormholeShape Shape;
		double LensRadius = 0.0;
		LensProfile Profile;
		int LengthSamples = 0;
		int AngleSamples = 0;
		// Row-major over (l, v): index = angleIndex * LengthSamples + lengthIndex.
		std::vector<LensSample> Samples;
	};

	// Samples a sphere mouth's profile with a fixed-step radial march. Empty for
	// any other shape, or when the radial ray does not come out on side B.
	std::optional<LensProfile> BakeLensProfile(const WormholeShape &shape, double lensRadius);
	// rho and w at signed arc length l, Catmull-Rom between samples, straight
	// outside the lens.
	Double4 ProfilePoint(const LensProfile &profile, double l);
	// d(rho, w)/dl at l, as X and W of the result.
	Double4 ProfileTangent(const LensProfile &profile, double l);
	// The l of the profile point nearest a surface point.
	double ProfileCoordinate(const LensProfile &profile, Double4 point);

	// The critical angle at l: asin(WaistRadius / rho(l)).
	double CriticalAngle(const LensProfile &profile, double l);
	// theta for table angle coordinate v in [0, 1] at l. The shader must use the same warp.
	double AngleFromCoordinate(const LensProfile &profile, double l, double v);
	// The inverse of AngleFromCoordinate.
	double CoordinateFromAngle(const LensProfile &profile, double l, double theta);

	// Bakes the table. Empty for non-sphere shapes, and when `cancel` is set
	// while it runs: it is checked once per angle row, so a host shutting
	// down does not wait out a bake (seconds in a debug build).
	std::optional<LensTable> BakeLensTable(
		const WormholeShape &shape,
		double lensRadius,
		int lengthSamples,
		int angleSamples,
		const std::atomic<bool> *cancel = nullptr
	);
	// Integrates one table cell directly, without the table.
	LensSample TraceLens(const LensProfile &profile, double lensRadius, double l, double theta);
	// Bilinear sample at (l, theta), l clamped to [-FlatLength, FlatLength]. Corners on the minority side are
	// dropped, so a cell straddling the A/B split takes the side of the nearer corners.
	LensSample SampleLens(const LensTable &table, double l, double theta);

	// The same answer as March for a sphere mouth, from the table.
	MarchExit LookupLens(const LensTable &table, const WormholeRay &ray);
	// The same answer as MarchFrom for a sphere mouth, from the table. The eye
	// must be on the curved part, |l| <= FlatLength; LookupLens gets it there.
	MarchExit LookupLensFrom(const LensTable &table, const SurfaceState &eye);

}
