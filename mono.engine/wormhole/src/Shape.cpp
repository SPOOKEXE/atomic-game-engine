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
		double Floor(double length) {
			if (!(length >= MINIMUM_LENGTH)) return MINIMUM_LENGTH;
			return std::min(length, MAXIMUM_LENGTH);
		}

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

		double ShapeMinimum(const WormholeShape &shape) {
			const Double3 &size = shape.Size;
			switch (shape.Kind) {
			case ShapeKind::Sphere:
				return Floor(size.X);
			case ShapeKind::Disc:
				return std::min(Floor(size.X), Floor(size.Z));
			case ShapeKind::Box:
				return std::min({Floor(size.X), Floor(size.Y), Floor(size.Z)});
			case ShapeKind::Prism:
				return std::min(Floor(size.X), Floor(size.Z));
			case ShapeKind::Torus:
				return Floor(size.Y);
			case ShapeKind::Cylinder:
				return std::min(Floor(size.X), Floor(size.Z));
			}
			return Floor(size.X);
		}

		double ShapeBound(const WormholeShape &shape) {
			const Double3 &size = shape.Size;
			switch (shape.Kind) {
			case ShapeKind::Sphere:
				return Floor(size.X);
			case ShapeKind::Disc:
				return Floor(size.X) + Floor(size.Z);
			case ShapeKind::Box:
				return Double3{Floor(size.X), Floor(size.Y), Floor(size.Z)}.Length();
			case ShapeKind::Prism:
				return Length2(2.0 * Floor(size.X) / std::sqrt(3.0), Floor(size.Z));
			case ShapeKind::Torus:
				return Floor(size.X) + Floor(size.Y);
			case ShapeKind::Cylinder:
				return Length2(Floor(size.X), Floor(size.Z));
			}
			return Floor(size.X);
		}

	}

	double EffectiveDepth(const WormholeShape &shape) {
		return std::min(Floor(shape.Depth), std::max(MAXIMUM_DEPTH_RATIO * ShapeBound(shape), MINIMUM_LENGTH));
	}

	double EffectiveSoftness(const WormholeShape &shape) {
		const double floor = MINIMUM_SOFTNESS_RATIO * FeatureLength(shape);
		const double softness = std::isnan(shape.Softness) ? floor : shape.Softness;
		return std::clamp(softness, floor, EffectiveDepth(shape));
	}

	double EffectiveSquash(const WormholeShape &shape) {
		if (std::isnan(shape.Squash)) return 1.0;
		return std::clamp(shape.Squash, MINIMUM_SQUASH, MAXIMUM_SQUASH);
	}

	WormholeShape Sanitized(const WormholeShape &shape) {
		WormholeShape out = shape;
		if (static_cast<uint8_t>(out.Kind) > static_cast<uint8_t>(ShapeKind::Cylinder)) out.Kind = ShapeKind::Sphere;
		out.Size = {Floor(shape.Size.X), Floor(shape.Size.Y), Floor(shape.Size.Z)};
		out.Depth = EffectiveDepth(shape);
		out.Squash = EffectiveSquash(shape);
		out.Softness = EffectiveSoftness(shape);
		return out;
	}

	double SquashScale(const WormholeShape &shape, double w) {
		const double depth = EffectiveDepth(shape);
		if (std::abs(w) >= depth) {
			return 1.0;
		}
		const double along = w / depth;
		return 1.0 + (EffectiveSquash(shape) - 1.0) * (1.0 - along * along);
	}

	double ShapeDistance(const WormholeShape &shape, Double3 point) {
		const Double3 &size = shape.Size;
		const double x = point.X;
		const double y = point.Y;
		const double z = point.Z;
		switch (shape.Kind) {
		case ShapeKind::Sphere:
			return point.Length() - Floor(size.X);
		case ShapeKind::Disc: {
			const double radial = std::max(Length2(x, y) - Floor(size.X), 0.0);
			return Length2(radial, z) - Floor(size.Z);
		}
		case ShapeKind::Box: {
			const double qx = std::abs(x) - Floor(size.X);
			const double qy = std::abs(y) - Floor(size.Y);
			const double qz = std::abs(z) - Floor(size.Z);
			const Double3 outside{std::max(qx, 0.0), std::max(qy, 0.0), std::max(qz, 0.0)};
			return outside.Length() + std::min(std::max({qx, qy, qz}), 0.0);
		}
		case ShapeKind::Prism:
			return Extrude(TriangleDistance(x, y, Floor(size.X)), z, Floor(size.Z));
		case ShapeKind::Torus:
			return Length2(Length2(x, y) - Floor(size.X), z) - Floor(size.Y);
		case ShapeKind::Cylinder:
			return Extrude(Length2(x, y) - Floor(size.X), z, Floor(size.Z));
		}
		return point.Length() - Floor(size.X);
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
		const double scale = SquashScale(shape, point.W);
		return scale * ShapeDistance(shape, point.Spatial() * (1.0 / scale));
	}

	double SurfaceDistance(const WormholeShape &shape, Double4 point) {
		const double depth = EffectiveDepth(shape);
		const double throat = Extrude(ThroatDistance(shape, point), point.W, depth);
		return SmoothMin(depth - std::abs(point.W), throat, EffectiveSoftness(shape));
	}

	Double4 SurfaceNormal(const WormholeShape &shape, Double4 point) {
		// 1e-5 of the feature keeps truncation (eps^2 / k) and cancellation
		// (ulp(|point|) / eps) both far below the 1e-9 the tests ask for.
		const double step = 1e-5 * FeatureLength(shape);
		const auto difference = [&](Double4 axis) {
			return SurfaceDistance(shape, point + axis * step) - SurfaceDistance(shape, point - axis * step);
		};
		const Double4 gradient{
			difference({1.0, 0.0, 0.0, 0.0}),
			difference({0.0, 1.0, 0.0, 0.0}),
			difference({0.0, 0.0, 1.0, 0.0}),
			difference({0.0, 0.0, 0.0, 1.0}),
		};
		return gradient.Unit();
	}

	double FeatureLength(const WormholeShape &shape) {
		const double throat = ShapeMinimum(shape) * std::min(EffectiveSquash(shape), 1.0);
		return std::max(std::min(EffectiveDepth(shape), throat), MINIMUM_LENGTH);
	}

	double BoundingRadius(const WormholeShape &shape) {
		return ShapeBound(shape) * std::max(EffectiveSquash(shape), 1.0) + EffectiveSoftness(shape);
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
