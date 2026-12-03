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
		// Half-length of the throat along w (h). Floored at MINIMUM_LENGTH.
		double Depth = 0.5;
		// Throat cross-section scale at w = 0 against the mouth, blended to 1 at
		// both rims. Below 1 pinches (hourglass), above 1 bulges.
		double Squash = 1.0;
		// Smooth-union radius at the rims (k). Zero is a hard crease. Capped at
		// Depth, because a larger radius makes the two rims' blends overlap and
		// leaves a crease at w = 0.
		double Softness = 0.1;
	};

	// Every length input is read through the floor and cap: NaN, zero and
	// negative read as MINIMUM_LENGTH. Squash NaN reads as 1, Softness NaN or
	// negative as 0, so no authored value reaches the march as a non-finite.

	// Depth after the 1 mm floor.
	double EffectiveDepth(const WormholeShape &shape);
	// Softness after clamping to [0, EffectiveDepth].
	double EffectiveSoftness(const WormholeShape &shape);
	// Squash after clamping to [0.05, 20].
	double EffectiveSquash(const WormholeShape &shape);
	// Cross-section scale at w: Squash at w = 0, 1 at and beyond |w| = h.
	double SquashScale(const WormholeShape &shape, double w);

	// Signed distance to the 3D mouth shape (negative inside), unsquashed.
	double ShapeDistance(const WormholeShape &shape, Double3 point);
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
	// A lens radius with flat space comfortably outside it: 3x the bounding radius.
	double DefaultLensRadius(const WormholeShape &shape);
	// The lens radius a march uses for an authored one: three bounding radii for
	// zero, negative or non-finite, otherwise clamped to [1.25, 64] bounding
	// radii, so the march always ends on a flat sheet and never runs unbounded.
	double LensBound(const WormholeShape &shape, double authored);
	// The side a surface point belongs to: A for w < 0, B otherwise.
	MouthSide SideOf(Double4 point);

}
