// See `engine/scene/deform/InertiaShaping.hpp`.

#include <engine/scene/deform/InertiaShaping.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {

	namespace {
		constexpr float RADIANS_PER_DEGREE = 3.14159265358979f / 180.0f;
	}

	InertiaMotion
	ShapeInertia(const DeformInertia &inertia, const core::CFrame &last, const core::CFrame &now, float dt) {
		InertiaMotion motion;
		motion.Delta = now * last.Inverse();
		motion.From = last.Position;
		motion.To = now.Position;
		motion.CentrifugalScale = std::max(0.0f, inertia.CentrifugalScale);
		if (!(dt > 0.0f)) return motion;

		const core::Vector3 moved = now.Position - last.Position;
		const float distance = moved.Magnitude();
		glm::quat turn = glm::normalize(now.Rotation() * glm::inverse(last.Rotation()));
		if (turn.w < 0.0f) turn = -turn;
		const float angle = 2.0f * std::acos(std::clamp(turn.w, -1.0f, 1.0f));
		const float half = std::sin(angle * 0.5f);
		if (half > 1e-7f) motion.Axis = core::Vector3(turn.x, turn.y, turn.z) / half;

		if ((inertia.TeleportDistance > 0.0f && distance > inertia.TeleportDistance) ||
			(inertia.TeleportRotation > 0.0f && angle > inertia.TeleportRotation * RADIANS_PER_DEGREE)) {
			motion.Teleported = true;
			return motion;
		}

		const float share = 1.0f - std::clamp(inertia.WorldInertia, 0.0f, 1.0f);
		core::Vector3 excess;
		const float reach = inertia.WorldSpeedLimit * dt;
		if (inertia.WorldSpeedLimit > 0.0f && distance > reach) excess = moved * (1.0f - reach / distance);
		motion.CarriedTranslation = excess + (moved - excess) * share;

		float excessAngle = 0.0f;
		const float turnable = inertia.WorldRotationLimit * RADIANS_PER_DEGREE * dt;
		if (inertia.WorldRotationLimit > 0.0f && angle > turnable) excessAngle = angle - turnable;
		motion.CarriedAngle = excessAngle + (angle - excessAngle) * share;
		motion.CarriedSpin = motion.CarriedAngle / dt;
		return motion;
	}

	bool Carries(const InertiaMotion &motion) {
		return motion.CarriedAngle != 0.0f || motion.CarriedTranslation.MagnitudeSquared() > 0.0f;
	}

	core::Vector3 CarryPoint(const InertiaMotion &motion, const core::Vector3 &point, float from, float to) {
		if (!(to > from)) return point;
		const float share = to - from;
		core::Vector3 out = point;
		if (motion.CarriedAngle != 0.0f) {
			const core::Vector3 pivot = motion.From.Lerp(motion.To, from);
			const core::CFrame turn = core::CFrame::FromAxisAngle(motion.Axis, motion.CarriedAngle * share);
			out = pivot + turn.VectorToWorldSpace(point - pivot);
		}
		return out + motion.CarriedTranslation * share;
	}

	core::Vector3 CentrifugalAt(const InertiaMotion &motion, const core::Vector3 &point, float at) {
		if (!(motion.CentrifugalScale > 0.0f) || motion.CarriedSpin == 0.0f) return core::Vector3();
		const core::Vector3 offset = point - motion.From.Lerp(motion.To, at);
		const core::Vector3 outward = offset - motion.Axis * offset.Dot(motion.Axis);
		return outward * (motion.CentrifugalScale * motion.CarriedSpin * motion.CarriedSpin);
	}

	void LimitParticleSpeed(const core::Vector3 &position, core::Vector3 &previous, float limit, float h) {
		if (!(limit > 0.0f)) return;
		const core::Vector3 moved = position - previous;
		const float length = moved.Magnitude();
		const float most = limit * h;
		if (length > most) previous = position - moved * (most / length);
	}
}
