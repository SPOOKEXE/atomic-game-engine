// Cover affordances as NPC perception and behaviour see them. Beside
// `UpdateCadenceService.cpp` because it reads that service's perception row
// and answers one of its methods.

#include <engine/ecs/Store.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/UpdateCadenceService.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace engine::script {
	namespace {
		// How far off the part the shielding test starts, so the segment begins
		// outside the box on the actor's side rather than on its surface.
		constexpr float COVER_STANDOFF_STUDS = 0.5f;

		// Longest radius `Cover` accepts, so one call cannot walk a whole world
		// with a sort over every Cover part in it.
		constexpr double MAXIMUM_COVER_RADIUS_STUDS = 512.0;

		// Whether the segment `from` to `to` passes through `part`'s collider,
		// read as its box. A slab test in the part's own space.
		bool SegmentCrosses(const ecs::Store &store, ecs::Entity part, core::Vector3 from, core::Vector3 to) {
			const auto *transform = store.Get<scene::Transform>(part);
			const auto *collider = store.Get<scene::Collider>(part);
			if (transform == nullptr || collider == nullptr) return false;
			core::Vector3 extent = collider->Extent;
			if (collider->Shape == scene::ShapeKind::Sphere)
				extent = {extent.X, extent.X, extent.X};
			else if (collider->Shape == scene::ShapeKind::Cylinder)
				extent = {extent.X, extent.Y, extent.X};
			const core::Vector3 start = transform->Frame.PointToObjectSpace(from);
			const core::Vector3 delta = transform->Frame.PointToObjectSpace(to) - start;
			float enter = 0.0f;
			float leave = 1.0f;
			const float origins[3] = {start.X, start.Y, start.Z};
			const float steps[3] = {delta.X, delta.Y, delta.Z};
			const float halves[3] = {extent.X, extent.Y, extent.Z};
			for (int axis = 0; axis < 3; ++axis) {
				if (std::abs(steps[axis]) < 1e-6f) {
					if (std::abs(origins[axis]) > halves[axis]) return false;
					continue;
				}
				float near = (-halves[axis] - origins[axis]) / steps[axis];
				float far = (halves[axis] - origins[axis]) / steps[axis];
				if (near > far) std::swap(near, far);
				enter = std::max(enter, near);
				leave = std::min(leave, far);
				if (enter > leave) return false;
			}
			return true;
		}
	}

	std::vector<NpcCoverPoint> FindNpcCover(ecs::Store &store, ecs::Entity actor, float radiusStuds) {
		std::vector<NpcCoverPoint> cover;
		const ecs::Entity body = scene::CharacterBody(store, actor);
		if (body == ecs::NULL_ENTITY) return cover;
		const core::Vector3 position = store.Get<scene::Transform>(body)->Frame.Position;
		const auto *perception = store.Get<NpcPerception>(actor);
		for (const scene::AffordancePoint &point :
			 scene::AffordancesNear(store, scene::AuthoredAffordanceKind::Cover, position, radiusStuds)) {
			if (point.Part == body) continue;
			bool shields = false;
			if (perception != nullptr) {
				const core::Vector3 centre = store.Get<scene::Transform>(point.Part)->Frame.Position;
				core::Vector3 away = point.Position - centre;
				const float length = away.Magnitude();
				away = length > 1e-4f ? away / length : core::Vector3{};
				shields = SegmentCrosses(
					store,
					point.Part,
					point.Position + away * COVER_STANDOFF_STUDS,
					perception->TargetPosition
				);
			}
			cover.push_back({point.Part, point.Id, point.Position, point.DistanceStuds, shields});
		}
		// `AffordancesNear` already ordered by distance then id; a stable sort
		// keeps that order inside each half.
		std::stable_sort(
			cover.begin(), cover.end(), [](const NpcCoverPoint &left, const NpcCoverPoint &right) {
				return left.Shields && !right.Shields;
			}
		);
		return cover;
	}

	void NpcCoverServiceMethod(ScriptCall &call) {
		const ecs::Entity actor = call.AsInstance(0);
		const double radius = call.AsNumber(1);
		if (!std::isfinite(radius) || radius < 0.0 || radius > MAXIMUM_COVER_RADIUS_STUDS)
			call.Raise("cover radius must be a number from 0 to 512");
		ScriptValue result(ValueTag::Array);
		for (const NpcCoverPoint &point : FindNpcCover(call.World(), actor, static_cast<float>(radius))) {
			ScriptValue id(ValueTag::String);
			id.Text = std::string(point.Id.Text());
			ScriptValue where(ValueTag::Vector3);
			where.Vector = point.Position;
			ScriptValue distance(ValueTag::Number);
			distance.Number = point.DistanceStuds;
			ScriptValue shields(point.Shields ? ValueTag::True : ValueTag::False);
			shields.Boolean = point.Shields;
			ScriptValue entry(ValueTag::Map);
			entry.Entries = {{"id", id}, {"position", where}, {"distance", distance}, {"shields", shields}};
			result.Items.push_back(std::move(entry));
		}
		call.ReturnValue(result);
	}
}
