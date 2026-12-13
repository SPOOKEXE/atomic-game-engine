#include <engine/replication/Priority.hpp>

#include <algorithm>
#include <cmath>

namespace engine::replication {

	float DistancePriority::operator()(ClientId client, ecs::Entity entity) const {
		if (!Viewpoint || !Position) {
			return 0.0f;
		}

		core::Vector3 eye;
		core::Vector3 at;
		if (!Viewpoint(client, eye)) {
			return 0.0f;
		}
		if (!Position(entity, at)) {
			return std::isfinite(Placeless) ? std::clamp(Placeless, 0.0f, 1.0f) : 0.0f;
		}

		const float dx = at.X - eye.X;
		const float dy = at.Y - eye.Y;
		const float dz = at.Z - eye.Z;
		const float squared = dx * dx + dy * dy + dz * dz;

		if (!std::isfinite(squared) || !std::isfinite(FalloffMetres) || FalloffMetres <= 0.0f) {
			return 0.0f;
		}

		const float distance = std::sqrt(squared);
		return std::clamp(1.0f - distance / FalloffMetres, 0.0f, 1.0f);
	}

	float DistancePriority::Refine(ClientId client, ecs::Entity entity, float score) const {
		// The floor is what stops a raycast being spent on a row that is already
		// at the back, and it is checked before the hook rather than inside it
		// so that a host paying for the query pays only where the answer could
		// change an order.
		if (!Blocked || !(score > OcclusionFloor)) {
			return score;
		}
		if (!Blocked(client, entity)) {
			return score;
		}

		const float kept = std::isfinite(HiddenFraction) ? std::clamp(HiddenFraction, 0.0f, 1.0f) : 0.0f;
		return score * kept;
	}
}
