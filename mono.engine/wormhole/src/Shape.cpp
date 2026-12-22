#include "Common.hpp"

#include <engine/wormhole/Shape.hpp>

#include <algorithm>
#include <cmath>

namespace engine::wormhole {

	namespace {

		double Length2(double x, double y) {
			return std::hypot(x, y);
		}

		// Raises a length to MINIMUM_LENGTH and caps it at MAXIMUM_LENGTH. NaN,
		// zero and negative lengths read as the floor, infinity as the cap.
		using detail::Floor;

		// Polynomial smooth minimum. Its gradient is the blend weight times each
		// side's gradient, so a central difference of it stays well behaved.
		double SmoothMin(double a, double b, double radius) {
			if (radius <= 0.0) {
				return std::min(a, b);
			}
			const double weight = std::clamp(0.5 + 0.5 * (b - a) / radius, 0.0, 1.0);
			return b + (a - b) * weight - radius * weight * (1.0 - weight);
		}

		// Exact distance to an equilateral triangle of side 2 * halfSide in XY,
		// centroid at the origin, apex on +Y.
		double TriangleDistance(double x, double y, double halfSide) {
			const double root3 = std::sqrt(3.0);
			double px = std::abs(x) - halfSide;
			double py = y + halfSide / root3;
			if (px + root3 * py > 0.0) {
				const double nx = (px - root3 * py) * 0.5;
				const double ny = (-root3 * px - py) * 0.5;
				px = nx;
				py = ny;
			}
			px -= std::clamp(px, -2.0 * halfSide, 0.0);
			const double sign = py > 0.0 ? 1.0 : (py < 0.0 ? -1.0 : 0.0);
			return -Length2(px, py) * sign;
		}

		// Exact distance to a 2D distance field extruded by halfDepth along one axis.
		double Extrude(double planar, double along, double halfDepth) {
			const double outside = std::abs(along) - halfDepth;
			return std::min(std::max(planar, outside), 0.0) +
				   Length2(std::max(planar, 0.0), std::max(outside, 0.0));
		}

		// The thinnest dimension, from floored sizes.
		double ShapeMinimum(ShapeKind kind, const Double3 &size) {
			switch (kind) {
			case ShapeKind::Sphere:
				return size.X;
			case ShapeKind::Disc:
				return std::min(size.X, size.Z);
			case ShapeKind::Box:
				return std::min({size.X, size.Y, size.Z});
			case ShapeKind::Prism:
				return std::min(size.X, size.Z);
			case ShapeKind::Torus:
				return size.Y;
			case ShapeKind::Cylinder:
				return std::min(size.X, size.Z);
			}
			return size.X;
		}

		// The radius containing the unsquashed shape, from floored sizes.
		double ShapeBound(ShapeKind kind, const Double3 &size) {
			switch (kind) {
			case ShapeKind::Sphere:
				return size.X;
			case ShapeKind::Disc:
				return size.X + size.Z;
			case ShapeKind::Box:
				return size.Length();
			case ShapeKind::Prism:
				return Length2(2.0 * size.X / std::sqrt(3.0), size.Z);
			case ShapeKind::Torus:
				return size.X + size.Y;
			case ShapeKind::Cylinder:
				return Length2(size.X, size.Z);
			}
			return size.X;
		}

		// Signed distance to the unsquashed shape, from floored sizes.
		double DistanceTo(ShapeKind kind, const Double3 &size, Double3 point) {
			const double x = point.X;
			const double y = point.Y;
			const double z = point.Z;
			switch (kind) {
			case ShapeKind::Sphere:
				return point.Length() - size.X;
			case ShapeKind::Disc: {
				const double radial = std::max(Length2(x, y) - size.X, 0.0);
				return Length2(radial, z) - size.Z;
			}
			case ShapeKind::Box: {
				const double qx = std::abs(x) - size.X;
				const double qy = std::abs(y) - size.Y;
				const double qz = std::abs(z) - size.Z;
				const Double3 outside{std::max(qx, 0.0), std::max(qy, 0.0), std::max(qz, 0.0)};
				return outside.Length() + std::min(std::max({qx, qy, qz}), 0.0);
			}
			case ShapeKind::Prism:
				return Extrude(TriangleDistance(x, y, size.X), z, size.Z);
			case ShapeKind::Torus:
				return Length2(Length2(x, y) - size.X, z) - size.Y;
			case ShapeKind::Cylinder:
				return Extrude(Length2(x, y) - size.X, z, size.Z);
			}
			return point.Length() - size.X;
		}

		double SquashScaleAt(double depth, double squash, double w) {
			if (std::abs(w) >= depth) {
				return 1.0;
			}
			const double along = w / depth;
			return 1.0 + (squash - 1.0) * (1.0 - along * along);
		}

		Double3 Floored(const Double3 &size) {
			return {Floor(size.X), Floor(size.Y), Floor(size.Z)};
		}

		double DepthFrom(double authored) {
			return std::min(Floor(authored), MAXIMUM_DEPTH);
		}

	}

	namespace detail {

		ResolvedShape Resolve(const WormholeShape &shape) {
			ResolvedShape out;
			out.Kind = shape.Kind;
			out.Size = Floored(shape.Size);
			const double bound = ShapeBound(out.Kind, out.Size);
			out.Depth = DepthFrom(shape.Depth);
			out.Squash = EffectiveSquash(shape);
			const double throat = ShapeMinimum(out.Kind, out.Size) * std::min(out.Squash, 1.0);
			out.Feature = std::max(std::min(out.Depth, throat), MINIMUM_LENGTH);
			const double floor = MINIMUM_SOFTNESS_RATIO * out.Feature;
			const double softness = std::isnan(shape.Softness) ? floor : shape.Softness;
			const double ceiling =
				std::min(out.Depth, std::max(MAXIMUM_SOFTNESS_RATIO * bound, MINIMUM_LENGTH));
			out.Softness = std::clamp(softness, floor, ceiling);
			out.Bound = bound * std::max(out.Squash, 1.0) + out.Softness;
			return out;
		}

		double SquashScale(const ResolvedShape &shape, double w) {
			return SquashScaleAt(shape.Depth, shape.Squash, w);
		}

		double ThroatDistance(const ResolvedShape &shape, Double4 point) {
			const double scale = SquashScaleAt(shape.Depth, shape.Squash, point.W);
			return scale * DistanceTo(shape.Kind, shape.Size, point.Spatial() * (1.0 / scale));
		}

		double SurfaceDistance(const ResolvedShape &shape, Double4 point) {
			const double throat = Extrude(ThroatDistance(shape, point), point.W, shape.Depth);
			return SmoothMin(shape.Depth - std::abs(point.W), throat, shape.Softness);
		}

		Double4 SurfaceNormal(const ResolvedShape &shape, Double4 point) {
			// 1e-5 of the feature keeps truncation (eps^2 / k) and cancellation
			// (ulp(|point|) / eps) both far below the 1e-9 the tests ask for.
			const double step = 1e-5 * shape.Feature;
			const auto difference = [&](double Double4::*axis) {
				Double4 ahead = point;
				Double4 behind = point;
				ahead.*axis += step;
				behind.*axis -= step;
				return SurfaceDistance(shape, ahead) - SurfaceDistance(shape, behind);
			};
			const Double4 gradient{
				difference(&Double4::X),
				difference(&Double4::Y),
				difference(&Double4::Z),
				difference(&Double4::W),
			};
			return gradient.Unit();
		}

	}

	double EffectiveDepth(const WormholeShape &shape) {
		return DepthFrom(shape.Depth);
	}

	double EffectiveSoftness(const WormholeShape &shape) {
		return detail::Resolve(shape).Softness;
	}

	double EffectiveSquash(const WormholeShape &shape) {
		if (std::isnan(shape.Squash)) return 1.0;
		return std::clamp(shape.Squash, MINIMUM_SQUASH, MAXIMUM_SQUASH);
	}

	WormholeShape Sanitized(const WormholeShape &shape) {
		WormholeShape out = shape;
		if (static_cast<uint8_t>(out.Kind) > static_cast<uint8_t>(ShapeKind::Cylinder))
			out.Kind = ShapeKind::Sphere;
		out.Size = {Floor(shape.Size.X), Floor(shape.Size.Y), Floor(shape.Size.Z)};
		out.Depth = EffectiveDepth(shape);
		out.Squash = EffectiveSquash(shape);
		out.Softness = EffectiveSoftness(shape);
		return out;
	}

	double SquashScale(const WormholeShape &shape, double w) {
		return SquashScaleAt(EffectiveDepth(shape), EffectiveSquash(shape), w);
	}

	double ShapeDistance(const WormholeShape &shape, Double3 point) {
		return DistanceTo(shape.Kind, Floored(shape.Size), point);
	}

	double OpeningDistance(const WormholeShape &shape, double x, double y) {
		const Double3 &size = shape.Size;
		switch (shape.Kind) {
		case ShapeKind::Box:
			return std::max(std::abs(x) - Floor(size.X), std::abs(y) - Floor(size.Y));
		case ShapeKind::Prism:
			return TriangleDistance(x, y, Floor(size.X));
		case ShapeKind::Torus:
			return Length2(x, y) - (Floor(size.X) - Floor(size.Y));
		default:
			return Length2(x, y) - Floor(size.X);
		}
	}

	double ThroatDistance(const WormholeShape &shape, Double4 point) {
		return detail::ThroatDistance(detail::Resolve(shape), point);
	}

	double SurfaceDistance(const WormholeShape &shape, Double4 point) {
		return detail::SurfaceDistance(detail::Resolve(shape), point);
	}

	Double4 SurfaceNormal(const WormholeShape &shape, Double4 point) {
		return detail::SurfaceNormal(detail::Resolve(shape), point);
	}

	double FeatureLength(const WormholeShape &shape) {
		return detail::Resolve(shape).Feature;
	}

	double BoundingRadius(const WormholeShape &shape) {
		return detail::Resolve(shape).Bound;
	}

	double DefaultLensRadius(const WormholeShape &shape) {
		return AUTO_LENS_RATIO * BoundingRadius(shape);
	}

	double LensBound(const WormholeShape &shape, double authored) {
		const double bound = BoundingRadius(shape);
		if (!std::isfinite(authored) || !(authored > 0.0)) return AUTO_LENS_RATIO * bound;
		return std::clamp(authored, MINIMUM_LENS_RATIO * bound, MAXIMUM_LENS_RATIO * bound);
	}

	MouthSide SideOf(Double4 point) {
		return point.W < 0.0 ? MouthSide::A : MouthSide::B;
	}

}
