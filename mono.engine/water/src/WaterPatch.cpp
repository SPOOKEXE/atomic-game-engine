#include "WaterPatch.hpp"

#include <algorithm>

namespace engine::water {
	bool WaterPatch::At(
		float x, float z, float &height, core::Vector3 &velocity, const Point *&nearest, float &wet
	) const {
		wet = 1.0f;
		const auto heightOf = [&](const Point &point) {
			const core::Vector3 &normal = point.Water.Normal;
			return point.Water.Height -
				   (normal.X * (x - point.X) + normal.Z * (z - point.Z)) / std::max(normal.Y, 0.2f);
		};
		if (Side == 1) {
			const Point &point = Points.front();
			if (!point.Wet) return false;
			height = heightOf(point);
			velocity = point.Water.Velocity;
			nearest = &point;
			return true;
		}
		const float u = std::clamp((x - LowX) / Step, 0.0f, float(Side - 1));
		const float v = std::clamp((z - LowZ) / Step, 0.0f, float(Side - 1));
		const int column = std::min(static_cast<int>(u), Side - 2);
		const int row = std::min(static_cast<int>(v), Side - 2);
		float total = 0.0f, best = -1.0f;
		height = 0.0f;
		velocity = {};
		for (int i = 0; i < 2; i++)
			for (int j = 0; j < 2; j++) {
				const Point &point = Points[(column + i) * Side + row + j];
				if (!point.Wet) continue;
				const float shareU = i == 0 ? 1.0f - (u - float(column)) : u - float(column);
				const float shareV = j == 0 ? 1.0f - (v - float(row)) : v - float(row);
				const float share = shareU * shareV + 1.0e-6f;
				height += heightOf(point) * share;
				velocity = velocity + point.Water.Velocity * share;
				total += share;
				if (share > best) {
					best = share;
					nearest = &point;
				}
			}
		if (!(total > 0.0f)) return false;
		height /= total;
		velocity = velocity / total;
		wet = std::min(total, 1.0f);
		return true;
	}
}
