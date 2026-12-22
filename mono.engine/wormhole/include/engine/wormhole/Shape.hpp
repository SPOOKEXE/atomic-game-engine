#pragma once

// Wormhole mouth parameters and the 4D surface that space near a mouth lies on.
//
// Everything is in mouth-local coordinates and doubles. World A is the
// hyperplane w = -h, world B is w = +h, and the throat is the mouth shape
// extruded along w between them. The surface is the boundary of
//
//     smooth_union(h - |w|, extrude_w(shape(p), h), k)
//
// so a point is on the surface where that field is zero. This file is the
// reference every later layer (lens shader, physics riders) is checked against;
// it deliberately knows nothing about worlds, transforms or devices. Mapping
// side B into the destination world is the caller's `destination * source^-1`.
//
// @tier L2 · shared

#include <cmath>
#include <cstdint>

namespace engine::wormhole {

	// A double-precision 3D vector in mouth-local units.
	struct Double3 {
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;

		constexpr Double3 operator+(const Double3 &other) const {
			return {X + other.X, Y + other.Y, Z + other.Z};
		}
		constexpr Double3 operator-(const Double3 &other) const {
			return {X - other.X, Y - other.Y, Z - other.Z};
		}
		constexpr Double3 operator-() const {
			return {-X, -Y, -Z};
		}
		constexpr Double3 operator*(double scalar) const {
			return {X * scalar, Y * scalar, Z * scalar};
		}
		constexpr double Dot(const Double3 &other) const {
			return X * other.X + Y * other.Y + Z * other.Z;
		}
		double Length() const {
			return std::sqrt(Dot(*this));
		}
		// The unit vector, or zero for the zero vector.
		Double3 Unit() const {
			const double length = Length();
			return length > 0.0 ? *this * (1.0 / length) : Double3{};
		}
	};

	// A point or direction on the 4D surface: X, Y, Z are mouth-local space, W runs
	// through the throat from side A (negative) to side B (positive).
	struct Double4 {
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		double W = 0.0;

		constexpr Double4 operator+(const Double4 &other) const {
			return {X + other.X, Y + other.Y, Z + other.Z, W + other.W};
		}
		constexpr Double4 operator-(const Double4 &other) const {
			return {X - other.X, Y - other.Y, Z - other.Z, W - other.W};
		}
		constexpr Double4 operator-() const {
			return {-X, -Y, -Z, -W};
		}
		constexpr Double4 operator*(double scalar) const {
			return {X * scalar, Y * scalar, Z * scalar, W * scalar};
		}
		constexpr double Dot(const Double4 &other) const {
			return X * other.X + Y * other.Y + Z * other.Z + W * other.W;
		}
		double Length() const {
			return std::sqrt(Dot(*this));
		}
		// The unit vector, or zero for the zero vector.
		Double4 Unit() const {
			const double length = Length();
			return length > 0.0 ? *this * (1.0 / length) : Double4{};
		}
		constexpr Double3 Spatial() const {
			return {X, Y, Z};
		}
	};

	// Which flat world a point or ray is in. A is w < 0, B is w > 0.
	enum class MouthSide : uint8_t { A, B };

	// The 3D shape of a mouth. Z is the through axis for every shape that has one.
	//
	// Size per kind: Sphere X = radius. Disc X = radius, Z = rim rounding (a coin).
	// Box XYZ = half extents. Prism X = half side of an equilateral triangle in XY,
	// Z = half depth. Torus X = ring radius, Y = tube radius, ring in XY. Cylinder
	// X = radius, Z = half height.
	enum class ShapeKind : uint8_t { Sphere, Disc, Box, Prism, Torus, Cylinder };

	// Every length below this is raised to it, so no feature is thinner than 1 mm.
	inline constexpr double MINIMUM_LENGTH = 1e-3;
	// Every length above this is lowered to it (10 km). Infinity reads as this.
	inline constexpr double MAXIMUM_LENGTH = 1e4;

	// Authored mouth and throat parameters.
	struct WormholeShape {
		ShapeKind Kind = ShapeKind::Sphere;
		Double3 Size{1.0, 1.0, 1.0};
		// Half-length of the throat along w (h). Read within
		// [MINIMUM_LENGTH, MAXIMUM_DEPTH].
		double Depth = 0.5;
		// Throat cross-section scale at w = 0 against the mouth, blended to 1 at
		// both rims. Below 1 pinches (hourglass), above 1 bulges.
		double Squash = 1.0;
		// Smooth-union radius at the rims (k). Zero is a hard crease. Capped at
		// Depth, because a larger radius makes the two rims' blends overlap and
		// leaves a crease at w = 0, and at MAXIMUM_SOFTNESS_RATIO of the size.
		double Softness = 0.1;
	};

	// The valid ranges. Every reader goes through the Effective functions or
	// `Sanitized`, so these are the one place the rules live; the `Wormhole`
	// component resolves through them and documents them on each property.
	//
	// Depth: [MINIMUM_LENGTH, MAXIMUM_DEPTH], in studs whatever the shape's size.
	// `RenderSettings` raises its step cap for a throat that is long against
	// its cross-section.
	inline constexpr double MAXIMUM_DEPTH = 10.0;
	// Squash: [MINIMUM_SQUASH, MAXIMUM_SQUASH]. Above 3 the bulge makes the
	// bounding radius, and so the lens, over 3x the mouth and the render march starts losing rays the
	// reference keeps; below 0.25 the waist is the feature length, and every step and tolerance shrinks with
	// it.
	inline constexpr double MINIMUM_SQUASH = 0.25;
	inline constexpr double MAXIMUM_SQUASH = 3.0;
	// Softness: [MINIMUM_SOFTNESS_RATIO x FeatureLength, the smaller of Depth and
	// MAXIMUM_SOFTNESS_RATIO x the shape's bounding size]. Zero means the
	// hardest edge allowed; a true crease has no normal at the rim, and the
	// float march loses every ray that touches it. The size-relative cap keeps a
	// long throat's rim from swelling the bounding radius past the mouth.
	inline constexpr double MINIMUM_SOFTNESS_RATIO = 0.2;
	inline constexpr double MAXIMUM_SOFTNESS_RATIO = 0.25;
	// LensRadius: zero or below (or non-finite) is AUTO_LENS_RATIO x the
	// bounding radius; an explicit value is clamped to [MINIMUM_LENS_RATIO,
	// MAXIMUM_LENS_RATIO] x the bounding radius, so the lens always contains
	// the bent region and never dwarfs it.
	inline constexpr double AUTO_LENS_RATIO = 1.5;
	inline constexpr double MINIMUM_LENS_RATIO = 1.1;
	inline constexpr double MAXIMUM_LENS_RATIO = 8.0;
	// NaN, zero and negative lengths read as MINIMUM_LENGTH, infinity as
	// MAXIMUM_LENGTH, Squash NaN as 1 and Softness NaN as its floor, so no
	// authored value reaches the march as a non-finite.

	// The shape with every field replaced by its effective value.
	WormholeShape Sanitized(const WormholeShape &shape);
	// Depth after clamping to [MINIMUM_LENGTH, MAXIMUM_DEPTH].
	double EffectiveDepth(const WormholeShape &shape);
	// Softness after clamping to its range above.
	double EffectiveSoftness(const WormholeShape &shape);
	// Squash after clamping to [MINIMUM_SQUASH, MAXIMUM_SQUASH].
	double EffectiveSquash(const WormholeShape &shape);
	// Cross-section scale at w: Squash at w = 0, 1 at and beyond |w| = h.
	double SquashScale(const WormholeShape &shape, double w);

	// Signed distance to the 3D mouth shape (negative inside), unsquashed.
	double ShapeDistance(const WormholeShape &shape, Double3 point);
	// Signed distance in the XY plane to the opening a doorway shape leaves:
	// the disc's flat face, the box's rectangle, the prism's triangle. A
	// lower bound of the Euclidean distance outside, so it can be sphere traced.
	double OpeningDistance(const WormholeShape &shape, double x, double y);
	// Distance to the mouth shape's cross-section at height w (squash applied).
	double ThroatDistance(const WormholeShape &shape, Double4 point);
	// The 4D field whose zero set is the surface. Positive off the solid side.
	double SurfaceDistance(const WormholeShape &shape, Double4 point);
	// Unit surface normal by central differences, scaled to FeatureLength.
	Double4 SurfaceNormal(const WormholeShape &shape, Double4 point);

	// Smallest length the surface has: depth, the thinnest shape dimension, and
	// the squashed throat. Steps and tolerances are fractions of this, which is
	// what keeps a 1 mm throat as well resolved as a 1 m one.
	double FeatureLength(const WormholeShape &shape);
	// Radius around the mouth centre containing the shape, throat bulge and rim blend.
	double BoundingRadius(const WormholeShape &shape);
	// The automatic lens radius: AUTO_LENS_RATIO x the bounding radius.
	double DefaultLensRadius(const WormholeShape &shape);
	// The lens radius a march uses for an authored one: the automatic radius for
	// zero, negative or non-finite, otherwise clamped to [MINIMUM_LENS_RATIO,
	// MAXIMUM_LENS_RATIO] bounding radii.
	double LensBound(const WormholeShape &shape, double authored);
	// The side a surface point belongs to: A for w < 0, B otherwise.
	MouthSide SideOf(Double4 point);

}
