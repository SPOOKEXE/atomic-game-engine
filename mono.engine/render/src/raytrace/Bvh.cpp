#include <engine/render/raytrace/Bvh.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numeric>
#include <utility>

namespace engine::render {
	namespace {
		constexpr int BINS = 12;

		int BinOf(float centre, float low, float high) {
			return std::min(BINS - 1, int((centre - low) / (high - low) * float(BINS)));
		}

		// Levels halving needs before every leaf of `count` items fits.
		uint32_t HalvingLevels(uint32_t count, uint32_t leafSize) {
			return static_cast<uint32_t>(std::bit_width((count - 1) / leafSize));
		}
	}

	void BvhBox::Grow(const glm::vec3 &point) {
		Minimum = glm::min(Minimum, point);
		Maximum = glm::max(Maximum, point);
	}
	void BvhBox::Grow(const BvhBox &other) {
		Minimum = glm::min(Minimum, other.Minimum);
		Maximum = glm::max(Maximum, other.Maximum);
	}
	bool BvhBox::Empty() const {
		return !(Minimum.x <= Maximum.x && Minimum.y <= Maximum.y && Minimum.z <= Maximum.z);
	}
	float BvhBox::Area() const {
		const glm::vec3 size = glm::max(Maximum - Minimum, glm::vec3(0.0f));
		return 2.0f * (size.x * size.y + size.y * size.z + size.z * size.x);
	}

	void BvhBuilder::Begin(std::vector<BvhBox> boxes, uint32_t leafSize) {
		Boxes = std::move(boxes);
		LeafSize = std::max(leafSize, 1u);
		Order.clear();
		Order.reserve(Boxes.size());
		Centres.resize(Boxes.size());
		for (uint32_t index = 0; index < Boxes.size(); ++index) {
			if (Boxes[index].Empty()) continue;
			Centres[index] = Boxes[index].Minimum * 0.5f + Boxes[index].Maximum * 0.5f;
			Order.push_back(index);
		}
		Nodes.clear();
		Nodes.reserve(Order.size() * 2 / LeafSize + 1);
		Nodes.push_back({});
		Tasks.clear();
		if (!Order.empty()) Tasks.push_back({0, 0, uint32_t(Order.size()), 0});
	}

	bool BvhBuilder::Step(uint64_t &work) {
		while (!Tasks.empty()) {
			if (work == 0) return false;
			const Task task = Tasks.back();
			Tasks.pop_back();
			work -= std::min<uint64_t>(work, task.Count);
			Split(task);
		}
		Boxes = {};
		Centres = {};
		return true;
	}

	void BvhBuilder::Split(const Task &task) {
		const auto first = Order.begin() + task.First, last = first + task.Count;
		BvhBox bounds, centroid;
		for (auto item = first; item != last; ++item) {
			bounds.Grow(Boxes[*item]);
			centroid.Grow(Centres[*item]);
		}
		Nodes[task.Node].Minimum = bounds.Minimum;
		Nodes[task.Node].Maximum = bounds.Maximum;
		if (task.Count <= LeafSize) {
			Nodes[task.Node].First = task.First;
			Nodes[task.Node].Count = task.Count;
			return;
		}

		const glm::vec3 spread = centroid.Maximum - centroid.Minimum;
		int bestAxis = -1, bestSplit = 0;
		if (task.Depth + HalvingLevels(task.Count, LeafSize) < BVH_MAX_DEPTH) {
			float bestCost = std::numeric_limits<float>::infinity();
			for (int axis = 0; axis < 3; ++axis) {
				if (!(spread[axis] > 1e-12f) || !std::isfinite(spread[axis])) continue;
				std::array<BvhBox, BINS> bins;
				std::array<uint32_t, BINS> counts{};
				for (auto item = first; item != last; ++item) {
					const int bin =
						BinOf(Centres[*item][axis], centroid.Minimum[axis], centroid.Maximum[axis]);
					bins[bin].Grow(Boxes[*item]);
					++counts[bin];
				}
				// Boxes left of each split, then right of each in a backwards sweep.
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
			const float low = centroid.Minimum[bestAxis], high = centroid.Maximum[bestAxis];
			const auto middle = std::partition(first, last, [&](uint32_t item) {
				return BinOf(Centres[item][bestAxis], low, high) < bestSplit;
			});
			leftCount = uint32_t(middle - first);
		} else {
			// Halve along the widest axis; the index breaks ties, so coincident
			// items still split one way.
			const int axis = spread.x >= spread.y && spread.x >= spread.z ? 0 : spread.y >= spread.z ? 1 : 2;
			std::nth_element(first, first + leftCount, last, [&](uint32_t a, uint32_t b) {
				return Centres[a][axis] != Centres[b][axis] ? Centres[a][axis] < Centres[b][axis] : a < b;
			});
		}

		const uint32_t child = uint32_t(Nodes.size());
		Nodes.push_back({});
		Nodes.push_back({});
		Nodes[task.Node].First = child;
		Nodes[task.Node].Count = 0;
		Tasks.push_back({child, task.First, leftCount, task.Depth + 1});
		Tasks.push_back({child + 1, task.First + leftCount, task.Count - leftCount, task.Depth + 1});
	}

	float BvhCost(std::span<const BvhNode> nodes) {
		if (nodes.empty()) return 0.0f;
		const float root = BvhBox{nodes[0].Minimum, nodes[0].Maximum}.Area();
		if (!(root > 0.0f)) return 0.0f;
		double sum = 0.0;
		for (const BvhNode &node : nodes)
			sum += double(BvhBox{node.Minimum, node.Maximum}.Area()) * std::max(node.Count, 1u);
		return float(sum / root);
	}

	glm::vec3 InverseDirection(const glm::vec3 &direction) {
		const auto safe = [](float value) {
			return std::abs(value) < 1e-20f ? (value < 0.0f ? -1e20f : 1e20f) : 1.0f / value;
		};
		return {safe(direction.x), safe(direction.y), safe(direction.z)};
	}

	bool RayBox(
		const Ray &ray,
		const glm::vec3 &inverse,
		const glm::vec3 &minimum,
		const glm::vec3 &maximum,
		float &entry
	) {
		const glm::vec3 t0 = (minimum - ray.Origin) * inverse, t1 = (maximum - ray.Origin) * inverse;
		const glm::vec3 near = glm::min(t0, t1), far = glm::max(t0, t1);
		entry = std::max(std::max(near.x, near.y), std::max(near.z, ray.Minimum));
		const float exit = std::min(std::min(far.x, far.y), std::min(far.z, ray.Maximum));
		// Two ulps either side, the bound for three rounded operations.
		return entry - std::abs(entry) * 2.5e-7f <= exit + std::abs(exit) * 2.5e-7f;
	}

	RayShear ShearOf(const glm::vec3 &direction) {
		const glm::vec3 size = glm::abs(direction);
		RayShear shear;
		shear.Z = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
		shear.X = (shear.Z + 1) % 3;
		shear.Y = (shear.Z + 2) % 3;
		// Keeps the winding, so both sides of an edge see opposite signs.
		if (direction[shear.Z] < 0.0f) std::swap(shear.X, shear.Y);
		shear.Shear = {
			direction[shear.X] / direction[shear.Z],
			direction[shear.Y] / direction[shear.Z],
			1.0f / direction[shear.Z],
		};
		return shear;
	}

	bool RayTriangle(
		const Ray &ray,
		const RayShear &shear,
		const glm::vec3 &a,
		const glm::vec3 &b,
		const glm::vec3 &c,
		float &t,
		float &u,
		float &v
	) {
		const glm::vec3 pa = a - ray.Origin, pb = b - ray.Origin, pc = c - ray.Origin;
		const float ax = pa[shear.X] - shear.Shear.x * pa[shear.Z],
					ay = pa[shear.Y] - shear.Shear.y * pa[shear.Z];
		const float bx = pb[shear.X] - shear.Shear.x * pb[shear.Z],
					by = pb[shear.Y] - shear.Shear.y * pb[shear.Z];
		const float cx = pc[shear.X] - shear.Shear.x * pc[shear.Z],
					cy = pc[shear.Y] - shear.Shear.y * pc[shear.Z];
		const float weightA = cx * by - cy * bx, weightB = ax * cy - ay * cx, weightC = bx * ay - by * ax;
		const bool anyNegative = weightA < 0.0f || weightB < 0.0f || weightC < 0.0f;
		const bool anyPositive = weightA > 0.0f || weightB > 0.0f || weightC > 0.0f;
		if (anyNegative && anyPositive) return false;
		const float total = weightA + weightB + weightC;
		if (total == 0.0f) return false;
		const float scaled = weightA * (shear.Shear.z * pa[shear.Z]) +
							 weightB * (shear.Shear.z * pb[shear.Z]) +
							 weightC * (shear.Shear.z * pc[shear.Z]);
		t = scaled / total;
		u = weightB / total;
		v = weightC / total;
		return t >= ray.Minimum && t <= ray.Maximum;
	}
}
