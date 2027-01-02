#pragma once

// The air of a planet summed plainly in many small steps, with no formula and no shader: what the
// suites of its sky are held against.

#include "sky/AirModel.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace engine::render::test {
	// What a metre takes away `high` metres over the zero height.
	inline glm::dvec3 TakesAt(const AirNumbers &air, double high) {
		const auto left = [&](int part) { return std::exp(-std::max(high, 0.0) / air.Thins[part]); };
		return left(0) * air.Gas + left(1) * air.HazeTakes + std::max(left(2) - left(3), 0.0) * air.Ozone;
	}

	// How high `far` metres along a way lie.
	inline double HeightAlong(double radius, double altitude, double level, double far) {
		const double out = radius + altitude;
		return std::sqrt(out * out + far * (2.0 * out * level + far)) - radius;
	}

	// Metres to the end of the air, for a way that begins in it.
	inline double AirEnds(const AirNumbers &air, double altitude, double level) {
		const double out = air.Radius + altitude, edge = air.Radius + air.Top;
		return -out * level + std::sqrt(out * out * (level * level - 1.0) + edge * edge);
	}

	// What is left of light from outside, along a way that meets no ground.
	inline glm::dvec3 LeavesSummed(const AirNumbers &air, double altitude, double level, int steps) {
		glm::dvec3 depth{0.0};
		double ends = 0.0;
		// Four times the end of the air: the formulas have no end.
		AirNumbers wide = air;
		wide.Top = std::max(4.0 * air.Top, 2.0 * altitude);
		ends = AirEnds(wide, altitude, level);
		double last = 0.0;
		for (int step = 1; step <= steps; ++step) {
			const double share = double(step) / steps, next = ends * share * share;
			depth +=
				TakesAt(air, HeightAlong(air.Radius, altitude, level, 0.5 * (last + next))) * (next - last);
			last = next;
		}
		return glm::exp(-depth);
	}

	// Later light from the table of `rows`, as `AirEcho` reads it.
	inline glm::dvec3 EchoOf(const PlaceRows &rows, double top, double altitude, double over) {
		const double at = over < 0.0 ? 0.25 - 0.25 * std::sqrt(std::min(-over / 0.35, 1.0))
									 : 0.25 + 0.75 * std::sqrt(std::min(over, 1.0));
		const double row = at * double(AIR_SUNS - 1);
		const double floor = std::sqrt(std::clamp(altitude / top, 0.0, 1.0)) * double(AIR_FLOORS - 1);
		const size_t sun = std::min(size_t(row), AIR_SUNS - 2), low = std::min(size_t(floor), AIR_FLOORS - 2);
		const auto on = [&](size_t which) {
			return glm::mix(
				glm::dvec3(rows.Table[which * AIR_SUNS + sun]),
				glm::dvec3(rows.Table[which * AIR_SUNS + sun + 1]),
				row - double(sun)
			);
		};
		return glm::mix(on(low), on(low + 1), floor - double(low));
	}

	// The light the air alone sends toward an eye, for one of sunlight.
	//
	// @param level The cosine of the ray with up at the eye, `sunLevel` that of the way to the sun, and
	//        `along` that between the two.
	// @param far Metres at which the ray ends, or less than zero for one that only the ground ends.
	inline glm::dvec3 AirSummed(
		const AirNumbers &air,
		const PlaceRows &rows,
		double altitude,
		double level,
		double sunLevel,
		double along,
		double far,
		int steps
	) {
		const double out = air.Radius + altitude, edge = air.Radius + air.Top, ahead = out * level;
		const double aside = out * out - ahead * ahead;
		double begins = 0.0, ends = 0.0;
		if (aside >= edge * edge || (altitude > air.Top && level >= 0.0)) return glm::dvec3{0.0};
		if (altitude > air.Top) begins = -ahead - std::sqrt(edge * edge - aside);
		ends = -ahead + std::sqrt(edge * edge - aside);
		if (level < 0.0 && aside < air.Radius * air.Radius)
			ends = -ahead - std::sqrt(air.Radius * air.Radius - aside);
		if (far >= 0.0) ends = std::min(ends, far);
		const double g = air.Ahead, pi = std::numbers::pi;
		const double gasWay = 3.0 / (16.0 * pi) * (1.0 + along * along);
		const double hazeWay = 3.0 / (8.0 * pi) * (1.0 - g * g) * (1.0 + along * along) /
							   ((2.0 + g * g) * std::pow(1.0 + g * g - 2.0 * g * along, 1.5));
		glm::dvec3 light{0.0}, through{1.0};
		for (int step = 0; step < steps; ++step) {
			const double wide = (ends - begins) / steps, at = begins + (double(step) + 0.5) * wide;
			const double high = std::max(HeightAlong(air.Radius, altitude, level, at), 0.0);
			const glm::dvec3 gas = std::exp(-high / air.Thins.x) * air.Gas;
			const glm::dvec3 haze = std::exp(-high / air.Thins.y) * air.Haze;
			const double sun = (out * sunLevel + at * along) / (air.Radius + high);
			const double dip = std::sqrt(high * (2.0 * air.Radius + high)) / (air.Radius + high);
			glm::dvec3 sent = (gas + haze) * EchoOf(rows, air.Top, high, sun + dip);
			if (sun > -dip) sent += LeavesSummed(air, high, sun, 96) * (gas * gasWay + haze * hazeWay);
			const glm::dvec3 leaves = glm::exp(-TakesAt(air, high) * wide);
			light += through * sent * wide * 0.5 * (1.0 + leaves);
			through *= leaves;
		}
		return light;
	}
}
