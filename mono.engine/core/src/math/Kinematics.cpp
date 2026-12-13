// See `engine/core/math/Kinematics.hpp`.

#include <engine/core/math/Kinematics.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace engine::core::math::kinematics {

	namespace {
		constexpr float EPSILON = 1e-6f;

		glm::vec3 G(const Vector3 &v) {
			return {v.X, v.Y, v.Z};
		}

		Vector3 V(const glm::vec3 &v) {
			return {v.x, v.y, v.z};
		}

		float Length(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		Vector3 Normalised(const Vector3 &v, const Vector3 &fallback) {
			const float length = Length(v);
			return length > EPSILON ? v / length : fallback;
		}

		// Any unit vector perpendicular to `axis`.
		Vector3 Perpendicular(const Vector3 &axis) {
			const Vector3 other = std::abs(axis.X) < 0.9f ? Vector3(1, 0, 0) : Vector3(0, 1, 0);
			return Normalised(axis.Cross(other), Vector3(0, 0, 1));
		}

		// The least rotation turning unit `from` onto unit `to`.
		glm::quat Between(const Vector3 &from, const Vector3 &to) {
			const glm::vec3 a = glm::normalize(G(from)), b = glm::normalize(G(to));
			const float d = glm::dot(a, b);
			if (d > 1.0f - 1e-7f) return glm::quat(1, 0, 0, 0);
			if (d < -1.0f + 1e-7f) return glm::angleAxis(glm::pi<float>(), G(Perpendicular(from)));
			return glm::normalize(glm::quat(1.0f + d, glm::cross(a, b)));
		}

		// `direction` limited to within `maxAngle` of `reference` (both unit).
		Vector3 LimitCone(const Vector3 &reference, const Vector3 &direction, float maxAngle) {
			const float angle = reference.Angle(direction);
			if (angle <= maxAngle) return direction;
			const glm::vec3 axis = glm::cross(G(reference), G(direction));
			const glm::vec3 turnAxis =
				glm::length(axis) > EPSILON ? glm::normalize(axis) : G(Perpendicular(reference));
			return V(glm::angleAxis(maxAngle, turnAxis) * G(reference));
		}

		float Limit(const ChainOptions &options, size_t joint) {
			return joint < options.MaxBend.size() ? options.MaxBend[joint] : -1.0f;
		}

		// Swings interior joints about the line through their neighbours, onto
		// the side `pole` lies on.
		void ApplyPole(std::vector<Vector3> &joints, const Vector3 &pole) {
			for (size_t i = 1; i + 1 < joints.size(); ++i) {
				const Vector3 a = joints[i - 1], b = joints[i + 1];
				const Vector3 axis = Normalised(b - a, Vector3());
				if (Length(axis) < 0.5f) continue;
				auto project = [&](const Vector3 &p) {
					const Vector3 offset = p - a;
					return offset - axis * offset.Dot(axis);
				};
				const Vector3 current = project(joints[i]), wanted = project(pole);
				if (Length(current) < EPSILON || Length(wanted) < EPSILON) continue;
				const float angle = current.Angle(wanted);
				const float sign = axis.Dot(current.Cross(wanted)) < 0.0f ? -1.0f : 1.0f;
				joints[i] = a + V(glm::angleAxis(angle * sign, G(axis)) * G(joints[i] - a));
			}
		}
	}

	std::vector<CFrame> Forward(const CFrame &base, std::span<const CFrame> locals) {
		std::vector<CFrame> worlds;
		worlds.reserve(locals.size());
		CFrame parent = base;
		for (const CFrame &local : locals) {
			parent = parent * local;
			worlds.push_back(parent);
		}
		return worlds;
	}

	std::vector<CFrame> ToLocal(const CFrame &base, std::span<const CFrame> worlds) {
		std::vector<CFrame> locals;
		locals.reserve(worlds.size());
		CFrame parent = base;
		for (const CFrame &world : worlds) {
			locals.push_back(parent.Inverse() * world);
			parent = world;
		}
		return locals;
	}

	TwoBoneResult TwoBone(
		const Vector3 &root,
		const Vector3 &mid,
		const Vector3 &tip,
		const Vector3 &target,
		const std::optional<Vector3> &pole
	) {
		const float a = Length(mid - root), b = Length(tip - mid);
		const Vector3 toTarget = target - root;
		const float wanted = Length(toTarget);
		const Vector3 direction = Normalised(toTarget, Normalised(tip - root, Vector3(0, -1, 0)));
		TwoBoneResult result;
		// A zero-length bone leaves nothing to bend: the chain is one straight
		// bone of the other's length, aimed at the target.
		if (a <= EPSILON || b <= EPSILON) {
			result.Mid = root + direction * a;
			result.Tip = root + direction * (a + b);
			result.Reached = std::abs(wanted - (a + b)) <= 1e-4f * std::max(1.0f, a + b);
			if (result.Reached) result.Tip = target;
			return result;
		}
		const float d = std::clamp(wanted, std::abs(a - b) + EPSILON, a + b - EPSILON);

		// The bend side: the pole (or the current knee) off the root-target line.
		const Vector3 hint = pole ? *pole - root : mid - root;
		Vector3 bend = hint - direction * hint.Dot(direction);
		bend = Normalised(bend, Perpendicular(direction));

		const float cosine = std::clamp((a * a + d * d - b * b) / (2.0f * a * d), -1.0f, 1.0f);
		const float sine = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
		result.Mid = root + direction * (a * cosine) + bend * (a * sine);
		result.Tip = root + direction * d;
		result.Reached = std::abs(wanted - d) <= 1e-4f * std::max(1.0f, a + b);
		if (result.Reached) result.Tip = target;
		return result;
	}

	FabrikResult Fabrik(std::span<const Vector3> input, const Vector3 &target, const ChainOptions &options) {
		FabrikResult result;
		result.Joints.assign(input.begin(), input.end());
		std::vector<Vector3> &p = result.Joints;
		const size_t n = p.size();
		if (n < 2) return result;
		std::vector<float> lengths(n - 1);
		float total = 0.0f;
		for (size_t i = 0; i + 1 < n; ++i) {
			lengths[i] = Length(p[i + 1] - p[i]);
			total += lengths[i];
		}
		const Vector3 root = p[0];

		for (int iteration = 0; iteration < std::max(1, options.Iterations); ++iteration) {
			result.Iterations = iteration + 1;
			// Backward: tip on the target, each joint pulled after it.
			p[n - 1] = Length(target - root) > total
						   ? root + Normalised(target - root, Vector3(0, 1, 0)) * total
						   : target;
			for (size_t i = n - 1; i-- > 0;)
				p[i] = p[i + 1] + Normalised(p[i] - p[i + 1], Vector3(0, -1, 0)) * lengths[i];
			// Forward: root back in place, each joint pushed after it, inside
			// its bend limit.
			p[0] = root;
			for (size_t i = 0; i + 1 < n; ++i) {
				Vector3 direction = Normalised(p[i + 1] - p[i], Vector3(0, 1, 0));
				const float limit = Limit(options, i);
				if (i > 0 && limit >= 0.0f)
					direction = LimitCone(Normalised(p[i] - p[i - 1], direction), direction, limit);
				p[i + 1] = p[i] + direction * lengths[i];
			}
			result.Error = Length(p[n - 1] - target);
			if (result.Error <= options.Tolerance) break;
		}
		if (options.Pole) {
			ApplyPole(p, *options.Pole);
			result.Error = Length(p[n - 1] - target);
		}
		return result;
	}

	CcdResult Ccd(
		const CFrame &base, std::span<const CFrame> locals, const Vector3 &target, const ChainOptions &options
	) {
		CcdResult result;
		result.Locals.assign(locals.begin(), locals.end());
		const size_t n = result.Locals.size();
		if (n < 2) return result;
		std::vector<glm::quat> start(n);
		for (size_t i = 0; i < n; ++i)
			start[i] = result.Locals[i].Rotation();

		for (int iteration = 0; iteration < std::max(1, options.Iterations); ++iteration) {
			result.Iterations = iteration + 1;
			for (size_t i = n - 1; i-- > 0;) {
				const std::vector<CFrame> worlds = Forward(base, result.Locals);
				const Vector3 joint = worlds[i].Position, effector = worlds[n - 1].Position;
				const Vector3 from = effector - joint, to = target - joint;
				if (Length(from) < EPSILON || Length(to) < EPSILON) continue;
				// The world turn, moved into the bone's parent space.
				const glm::quat parent = i == 0 ? base.Rotation() : worlds[i - 1].Rotation();
				const glm::quat turn = Between(from, to);
				glm::quat local = glm::normalize(glm::inverse(parent) * turn * worlds[i].Rotation());
				const float limit = Limit(options, i);
				if (limit >= 0.0f) {
					const glm::quat offset = glm::normalize(local * glm::inverse(start[i]));
					const float angle = 2.0f * std::acos(std::clamp(std::abs(offset.w), 0.0f, 1.0f));
					if (angle > limit) local = glm::normalize(glm::slerp(start[i], local, limit / angle));
				}
				result.Locals[i] = CFrame(result.Locals[i].Position, local);
			}
			result.Error = Length(Forward(base, result.Locals).back().Position - target);
			if (result.Error <= options.Tolerance) break;
		}
		return result;
	}

	std::vector<CFrame> Aim(std::span<const CFrame> worlds, std::span<const Vector3> positions) {
		const size_t n = std::min(worlds.size(), positions.size());
		std::vector<CFrame> out(worlds.begin(), worlds.begin() + n);
		glm::quat turn(1, 0, 0, 0);
		for (size_t i = 0; i < n; ++i) {
			if (i + 1 < n) {
				const Vector3 before = worlds[i + 1].Position - worlds[i].Position;
				const Vector3 after = positions[i + 1] - positions[i];
				turn = Length(before) > EPSILON && Length(after) > EPSILON ? Between(before, after)
																		   : glm::quat(1, 0, 0, 0);
			}
			out[i] = CFrame(positions[i], glm::normalize(turn * worlds[i].Rotation()));
		}
		return out;
	}
}
