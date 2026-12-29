#pragma once

// The tree builder and the skinning of `raytrace/` as plain loops, one float at a time.
// The engine's own take four lanes at once and must give the same bytes. A test holds
// them to that, and the benchmark says what the lanes are worth.

#include "raytrace/Bvh.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/core/types/CFrame.hpp>

#include <glm/common.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::render::test {
	struct SerialTree {
		std::vector<BvhNode> Nodes;
		std::vector<uint32_t> Order;
	};

	inline SerialTree SerialBuild(std::span<const BvhBox> boxes, uint32_t leafSize) {
		constexpr int BINS = 12;
		struct Task {
			uint32_t Node, First, Count, Depth;
		};
		SerialTree tree;
		std::vector<glm::vec3> centres(boxes.size());
		for (uint32_t index = 0; index < boxes.size(); ++index) {
			if (boxes[index].Empty()) continue;
			centres[index] = boxes[index].Minimum * 0.5f + boxes[index].Maximum * 0.5f;
			tree.Order.push_back(index);
		}
		tree.Nodes.push_back({});
		std::vector<Task> tasks;
		if (!tree.Order.empty()) tasks.push_back({0, 0, uint32_t(tree.Order.size()), 0});
		while (!tasks.empty()) {
			const Task task = tasks.back();
			tasks.pop_back();
			const auto first = tree.Order.begin() + task.First, last = first + task.Count;
			BvhBox bounds, centroid;
			for (auto item = first; item != last; ++item) {
				bounds.Grow(boxes[*item]);
				centroid.Grow(centres[*item]);
			}
			tree.Nodes[task.Node] = {bounds.Minimum, task.First, bounds.Maximum, uint16_t(task.Count)};
			if (task.Count <= leafSize) continue;

			const glm::vec3 low = centroid.Minimum, spread = centroid.Maximum - low;
			const auto binOf = [&](uint32_t item, int axis) {
				return std::min(
					BINS - 1, int((centres[item][axis] - low[axis]) / spread[axis] * float(BINS))
				);
			};
			int bestAxis = -1, bestSplit = 0;
			if (task.Depth + uint32_t(std::bit_width((task.Count - 1) / leafSize)) < BVH_MAX_DEPTH) {
				float bestCost = std::numeric_limits<float>::infinity();
				for (int axis = 0; axis < 3; ++axis) {
					if (!(spread[axis] > 1e-12f) || !std::isfinite(spread[axis])) continue;
					std::array<BvhBox, BINS> bins;
					std::array<uint32_t, BINS> counts{};
					for (auto item = first; item != last; ++item) {
						const int bin = binOf(*item, axis);
						bins[bin].Grow(boxes[*item]);
						++counts[bin];
					}
					std::array<float, BINS> leftCost{};
					BvhBox side;
					uint32_t count = 0;
					for (int split = 1; split < BINS; ++split) {
						if (counts[split - 1] > 0) side.Grow(bins[split - 1]);
						count += counts[split - 1];
						leftCost[split] = count > 0 ? side.Area() * float(count) : -1.0f;
					}
					side = {};
					count = 0;
					for (int split = BINS - 1; split > 0; --split) {
						if (counts[split] > 0) side.Grow(bins[split]);
						count += counts[split];
						if (count == 0 || leftCost[split] < 0.0f) continue;
						const float cost = leftCost[split] + side.Area() * float(count);
						if (cost < bestCost) bestCost = cost, bestAxis = axis, bestSplit = split;
					}
				}
			}
			uint32_t leftCount = task.Count / 2;
			if (bestAxis >= 0) {
				const auto middle = std::partition(first, last, [&](uint32_t item) {
					return binOf(item, bestAxis) < bestSplit;
				});
				leftCount = uint32_t(middle - first);
			} else {
				const int axis = spread.x >= spread.y && spread.x >= spread.z ? 0
								 : spread.y >= spread.z						  ? 1
																			  : 2;
				std::nth_element(first, first + leftCount, last, [&](uint32_t a, uint32_t b) {
					return centres[a][axis] != centres[b][axis] ? centres[a][axis] < centres[b][axis] : a < b;
				});
			}
			const uint32_t child = uint32_t(tree.Nodes.size());
			tree.Nodes.insert(tree.Nodes.end(), 2, {});
			tree.Nodes[task.Node].First = child;
			tree.Nodes[task.Node].Count = 0;
			tasks.push_back({child, task.First, leftCount, task.Depth + 1});
			tasks.push_back({child + 1, task.First + leftCount, task.Count - leftCount, task.Depth + 1});
		}
		return tree;
	}

	inline void SerialSkin(
		std::span<const assets::MeshVertex> vertices,
		std::span<const core::CFrame> joints,
		std::vector<glm::vec3> &positions,
		std::vector<glm::vec3> &normals
	) {
		positions.resize(vertices.size());
		normals.resize(vertices.size());
		for (size_t index = 0; index < vertices.size(); ++index) {
			const assets::MeshVertex &vertex = vertices[index];
			const glm::vec3 position(vertex.Position[0], vertex.Position[1], vertex.Position[2]),
				normal(vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]);
			glm::vec3 skinned(0.0f), turned(0.0f);
			float total = 0.0f;
			for (size_t influence = 0; influence < 4; ++influence) {
				const float weight = float(vertex.Weights[influence]) / 65535.0f;
				if (weight <= 0.0f || vertex.Joints[influence] >= joints.size()) continue;
				const core::CFrame &joint = joints[vertex.Joints[influence]];
				const glm::quat rotation = joint.Rotation();
				const glm::vec3 moved(joint.Position.X, joint.Position.Y, joint.Position.Z);
				skinned += (rotation * position + moved) * weight;
				turned += rotation * normal * weight;
				total += weight;
			}
			positions[index] = total > 0.0f ? skinned / total : position;
			normals[index] = total > 0.0f ? turned / total : normal;
		}
	}
}
