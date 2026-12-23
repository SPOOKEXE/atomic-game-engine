#pragma once

// Per-pixel maths of image.project, image.curves and image.normal_blend, mirrored in float by
// resources/shaders/imagegraph-nodes.glsl.

#include "Pixels.hpp"

#include <engine/imagegraph/Document.hpp>
#include <engine/imagegraph/Kernels.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace engine::imagegraph::detail {
	using Vector = std::array<double, 3>;

	inline double Dot(const Vector &a, const Vector &b) {
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}
	// Unit length, or +Z for a vector too short to have a direction.
	inline Vector Unit(const Vector &v) {
		const double length = std::sqrt(Dot(v, v));
		if (length < 1e-6) return {0, 0, 1};
		return {v[0] / length, v[1] / length, v[2] / length};
	}
	inline Vector ToProjector(const Projector &projector, const Vector &v) {
		return {Dot(projector.Rows[0], v), Dot(projector.Rows[1], v), Dot(projector.Rows[2], v)};
	}
	inline Vector DecodeNormal(const Pixel &pixel) {
		return {pixel[0] / 127.5 - 1, pixel[1] / 127.5 - 1, pixel[2] / 127.5 - 1};
	}

	// The projected image at one surface pixel. `normal` is null without a Normal input.
	template <class I>
	Pixel ProjectAt(
		const I &image,
		const Project &node,
		const Projector &projector,
		const Pixel &position,
		const Pixel *normal
	) {
		if (position[3] <= 0) return {};
		const imagegraph::Lookup sampling{.Filter = node.Filter, .Wrap = node.Wrap};
		const std::array<double, 3> centre{node.CentreX, node.CentreY, node.CentreZ};
		Vector at{};
		for (size_t axis = 0; axis < 3; ++axis)
			at[axis] = node.Minimum + position[axis] / 255.0 * (node.Maximum - node.Minimum) - centre[axis];
		at = ToProjector(projector, at);
		const Vector facing =
			normal == nullptr ? Vector{0, 0, 1} : Unit(ToProjector(projector, DecodeNormal(*normal)));
		if (node.Shape == ProjectionShape::Box) {
			Vector weights{};
			for (size_t axis = 0; axis < 3; ++axis)
				weights[axis] = std::pow(std::abs(facing[axis]), node.Sharpness);
			const double sum = weights[0] + weights[1] + weights[2];
			// Each side reads upright and unmirrored from outside; the top's upper edge is -Z.
			const std::array<std::array<double, 2>, 3> sides{{
				{facing[0] < 0 ? at[2] : -at[2], -at[1]},
				{at[0], facing[1] < 0 ? -at[2] : at[2]},
				{facing[2] < 0 ? -at[0] : at[0], -at[1]},
			}};
			Pixel total{};
			for (size_t side = 0; side < 3; ++side) {
				const double weight = weights[side] / sum;
				if (weight <= 0) continue;
				const Pixel pixel = Lookup(
					image, sides[side][0] / node.SizeX + 0.5, sides[side][1] / node.SizeY + 0.5, sampling
				);
				for (size_t channel = 0; channel < 3; ++channel)
					total[channel] += pixel[channel] * pixel[3] / 255.0 * weight;
				total[3] += pixel[3] * weight;
			}
			if (total[3] > 0)
				for (size_t channel = 0; channel < 3; ++channel)
					total[channel] *= 255.0 / total[3];
			return total;
		}
		double u = 0.5, v = 0.5;
		Vector back{0, 0, 1};
		switch (node.Shape) {
		case ProjectionShape::Planar:
		case ProjectionShape::Box:
			u += at[0] / node.SizeX;
			v -= at[1] / node.SizeY;
			break;
		case ProjectionShape::Cylinder:
			u += std::atan2(at[0], at[2]) / (2 * std::numbers::pi) / node.SizeX;
			v -= at[1] / node.SizeY;
			back = Unit({at[0], 0, at[2]});
			break;
		case ProjectionShape::Sphere:
			back = Unit(at);
			u += std::atan2(at[0], at[2]) / (2 * std::numbers::pi) / node.SizeX;
			v -= std::asin(std::clamp(back[1], -1.0, 1.0)) / std::numbers::pi / node.SizeY;
			break;
		case ProjectionShape::Camera: {
			const double depth = -at[2];
			if (depth <= 1e-6) return {};
			u += at[0] / (2 * depth * projector.Reach * node.SizeX / node.SizeY);
			v -= at[1] / (2 * depth * projector.Reach);
			back = Unit({-at[0], -at[1], -at[2]});
			break;
		}
		}
		if (node.Facing > -1 && Dot(facing, back) < node.Facing) return {};
		return Lookup(image, u, v, sampling);
	}

	// A curve at `x`, from the knots CurveKnots gives.
	inline double CurveAt(const std::vector<std::array<double, 3>> &knots, double x) {
		if (x <= knots.front()[0]) return knots.front()[1];
		if (x >= knots.back()[0]) return knots.back()[1];
		size_t upper = 1;
		while (upper + 1 < knots.size() && knots[upper][0] <= x)
			++upper;
		const auto &low = knots[upper - 1], &high = knots[upper];
		const double width = high[0] - low[0], t = (x - low[0]) / width;
		const double t2 = t * t, t3 = t2 * t;
		return low[1] * (2 * t3 - 3 * t2 + 1) + width * low[2] * (t3 - 2 * t2 + t) +
			   high[1] * (3 * t2 - 2 * t3) + width * high[2] * (t3 - t2);
	}

	// Turns the detail normal by the arc from +Z to the base normal. A null detail is flat.
	inline Pixel BlendNormals(const Pixel &base, const Pixel *detail, double strength) {
		const Vector under = Unit(DecodeNormal(base));
		Vector over{0, 0, 1};
		if (detail != nullptr) {
			over = Unit(DecodeNormal(*detail));
			over = Unit({over[0] * strength, over[1] * strength, over[2]});
		}
		const Vector t{under[0], under[1], std::max(under[2] + 1, 1e-4)};
		const Vector u{-over[0], -over[1], over[2]};
		const double along = Dot(t, u) / t[2];
		const Vector normal = Unit({t[0] * along - u[0], t[1] * along - u[1], t[2] * along - u[2]});
		return {
			(normal[0] * 0.5 + 0.5) * 255.0,
			(normal[1] * 0.5 + 0.5) * 255.0,
			(normal[2] * 0.5 + 0.5) * 255.0,
			base[3]
		};
	}
}
