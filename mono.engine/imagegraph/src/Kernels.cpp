#include <engine/imagegraph/Kernels.hpp>

#include <cmath>
#include <numbers>

namespace engine::imagegraph {
	Projector ProjectorOf(const Project &node) {
		Projector projector;
		const auto turn = [](double degrees) {
			const double radians = std::remainder(degrees, 360.0) * std::numbers::pi / 180.0;
			return std::array<double, 2>{std::cos(radians), std::sin(radians)};
		};
		const auto [cx, sx] = turn(node.RotateX);
		const auto [cy, sy] = turn(node.RotateY);
		const auto [cz, sz] = turn(node.RotateZ);
		// The columns of Rz * Ry * Rx are the projector's axes in object space.
		projector.Rows[0] = {cz * cy, sz * cy, -sy};
		projector.Rows[1] = {cz * sy * sx - sz * cx, sz * sy * sx + cz * cx, cy * sx};
		projector.Rows[2] = {cz * sy * cx + sz * sx, sz * sy * cx - cz * sx, cy * cx};
		projector.Reach = std::tan(node.FieldOfView * std::numbers::pi / 360.0);
		return projector;
	}

	std::vector<std::array<double, 3>> CurveKnots(const Curves &node) {
		const size_t count = node.Points.size();
		std::vector<std::array<double, 3>> knots(count);
		std::vector<double> secants(count, 0.0);
		for (size_t index = 0; index + 1 < count; ++index)
			secants[index] = (node.Points[index + 1][1] - node.Points[index][1]) /
							 (node.Points[index + 1][0] - node.Points[index][0]);
		for (size_t index = 0; index < count; ++index) {
			double slope = index == 0 ? secants[0] : secants[index - 1];
			if (index > 0 && index + 1 < count)
				slope =
					secants[index - 1] * secants[index] <= 0 ? 0 : (secants[index - 1] + secants[index]) / 2;
			knots[index] = {node.Points[index][0], node.Points[index][1], slope};
		}
		for (size_t index = 0; index + 1 < count; ++index) {
			if (secants[index] == 0) {
				knots[index][2] = knots[index + 1][2] = 0;
				continue;
			}
			const double a = knots[index][2] / secants[index], b = knots[index + 1][2] / secants[index];
			const double square = a * a + b * b;
			if (square <= 9) continue;
			const double scale = 3 / std::sqrt(square);
			knots[index][2] = scale * a * secants[index];
			knots[index + 1][2] = scale * b * secants[index];
		}
		return knots;
	}
}
