#include "raytrace/RayPoses.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

namespace engine::render {
	std::vector<JointReach> ReachOfJoints(std::span<const assets::MeshVertex> vertices) {
		struct Box {
			glm::vec3 Least{std::numeric_limits<float>::infinity()};
			glm::vec3 Most{-std::numeric_limits<float>::infinity()};
		};
		std::vector<Box> boxes;
		std::vector<JointReach> reaches;
		const auto each = [vertices](auto &&visit) {
			for (const assets::MeshVertex &vertex : vertices)
				for (size_t influence = 0; influence < 4; ++influence)
					if (vertex.Weights[influence] > 0)
						visit(
							size_t(vertex.Joints[influence]),
							glm::vec3(vertex.Position[0], vertex.Position[1], vertex.Position[2])
						);
		};
		each([&boxes](size_t joint, const glm::vec3 &at) {
			if (joint >= boxes.size()) boxes.resize(joint + 1);
			boxes[joint].Least = glm::min(boxes[joint].Least, at);
			boxes[joint].Most = glm::max(boxes[joint].Most, at);
		});
		reaches.resize(boxes.size());
		for (size_t joint = 0; joint < boxes.size(); ++joint)
			if (boxes[joint].Least.x <= boxes[joint].Most.x)
				reaches[joint].Centre = (boxes[joint].Least + boxes[joint].Most) * 0.5f;
		each([&reaches](size_t joint, const glm::vec3 &at) {
			reaches[joint].Radius = std::max(reaches[joint].Radius, glm::distance(reaches[joint].Centre, at));
		});
		return reaches;
	}

	float PoseShift(
		std::span<const JointReach> reaches,
		std::span<const core::CFrame> before,
		std::span<const core::CFrame> now
	) {
		if (before.size() != now.size()) return std::numeric_limits<float>::infinity();
		float most = 0.0f;
		// A corner is a mean of where its joints put it, so it goes no further than the one of
		// them that moves it most.
		for (size_t joint = 0; joint < std::min(reaches.size(), now.size()); ++joint) {
			const JointReach &reach = reaches[joint];
			if (reach.Radius < 0.0f) continue;
			const glm::quat from = before[joint].Rotation();
			glm::quat to = now[joint].Rotation();
			// Both signs are the same turn.
			if (glm::dot(from, to) < 0.0f) to = -to;
			const auto place = [](const core::CFrame &frame) {
				return glm::vec3(frame.Position.X, frame.Position.Y, frame.Position.Z);
			};
			const float centre = glm::length(
				(to * reach.Centre + place(now[joint])) - (from * reach.Centre + place(before[joint]))
			);
			// Twice the chord between two unit quaternions is a little more than the chord a
			// point one away from the axis goes along, and keeps small turns exact.
			const float turn = 2.0f * glm::length(to - from);
			const float shift = centre + turn * reach.Radius;
			// A pose with no number in it is not still.
			if (!(shift <= most)) most = std::isnan(shift) ? std::numeric_limits<float>::infinity() : shift;
		}
		return most;
	}

	std::span<const uint32_t> PoseTurns::Take(std::span<PoseWait> bodies, uint64_t update, uint64_t budget) {
		Moving.clear();
		Queue.clear();
		Taken.clear();
		for (uint32_t index = 0; index < bodies.size(); ++index) {
			PoseWait &body = bodies[index];
			const bool moves = body.Pixels > pose_error::STILL;
			const bool due =
				body.Pixels > pose_error::SEEN || (moves && update - body.Posed >= pose_error::UPDATES);
			if (moves) Moving.push_back(index);
			body.Due = !due ? 0 : body.Due == 0 ? update : body.Due;
		}
		const auto cost = [&](uint32_t index) { return std::max<uint64_t>(bodies[index].Triangles, 1); };
		const uint64_t aged = budget / 4, seen = budget - aged, front = budget / 2;
		uint64_t spent = 0;
		// Those that look equally near take turns.
		std::ranges::sort(Moving, {}, [&](uint32_t index) {
			return std::tuple(-bodies[index].Nearness, bodies[index].Posed, index);
		});
		uint64_t held = 0;
		for (const uint32_t index : Moving) {
			// Room is held for one that is not due yet, or a farther one would lose its place
			// from one update to the next.
			const bool near = held == 0 || (held < front && cost(index) <= front - held);
			held = near ? held + cost(index) : std::max(held, front);
			if (bodies[index].Due == 0) continue;
			if (near) {
				spent += cost(index);
				Taken.push_back(index);
			} else {
				Queue.push_back(index);
			}
		}
		std::ranges::sort(Queue, {}, [&](uint32_t index) {
			return std::tuple(-bodies[index].Pixels, bodies[index].Posed, index);
		});
		std::erase_if(Queue, [&](uint32_t index) {
			if (spent > 0 && (spent >= seen || cost(index) > seen - spent)) return false;
			spent += cost(index);
			Taken.push_back(index);
			return true;
		});

		if (Queue.empty()) {
			Saved = 0;
		} else {
			std::ranges::sort(Queue, {}, [&](uint32_t index) { return std::pair(bodies[index].Due, index); });
			Saved += std::max<uint64_t>(aged, 1);
			size_t next = 0;
			for (; next < Queue.size() && cost(Queue[next]) <= Saved; ++next) {
				Saved -= cost(Queue[next]);
				Taken.push_back(Queue[next]);
			}
			Queue.erase(Queue.begin(), Queue.begin() + ptrdiff_t(next));
			if (Queue.empty()) Saved = 0;
		}
		Left = uint32_t(Queue.size());
		return Taken;
	}
}
