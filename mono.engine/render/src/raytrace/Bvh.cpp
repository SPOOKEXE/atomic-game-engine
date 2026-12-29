
#include "raytrace/Bvh.hpp"

#include <engine/core/math/Four.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <utility>

namespace engine::render {
	namespace {
		using core::Four;

		constexpr int BINS = 12;

		// A box grown four floats at a time. The fourth lane means nothing.
		struct Bounds {
			Four Low = Four::Of(std::numeric_limits<float>::infinity());
			Four High = Four::Of(-std::numeric_limits<float>::infinity());

			void Grow(Four low, Four high) {
				Low = Four::Lower(low, Low);
				High = Four::Higher(high, High);
			}
		};

		// `BvhBox::Area` of three boxes at once, in the first three lanes.
		Four Areas(const Bounds &a, const Bounds &b, const Bounds &c) {
			const Four zero = Four::Of(0.0f);
			Four x = Four::Higher(zero, a.High - a.Low), y = Four::Higher(zero, b.High - b.Low),
				 z = Four::Higher(zero, c.High - c.Low), none = zero;
			Four::Transpose(x, y, z, none);
			return Four::Of(2.0f) * (x * y + y * z + z * x);
		}

		// The bins of one node's items along all three axes, and what each holds.
		struct Bins {
			std::array<std::array<Bounds, 3>, BINS> Boxes;
			std::array<std::array<uint32_t, 4>, BINS> Counts{};
		};

		Four Floats(const std::array<uint32_t, 4> &counts) {
			return Four::From(float(counts[0]), float(counts[1]), float(counts[2]), 0.0f);
		}

		// The cheapest place to split along each axis: its cost, and the first bin on the
		// right. Infinite where all items share a bin.
		struct Cuts {
			float Cost[4], Split[4];
		};
		Cuts CheapestCuts(const Bins &bins) {
			const Four zero = Four::Of(0.0f), never = Four::Of(std::numeric_limits<float>::infinity());
			// Boxes left of each split, then right of each in a backwards sweep.
			std::array<Four, BINS> leftCost;
			std::array<Bounds, 3> side;
			std::array<uint32_t, 4> count{};
			const auto add = [&](int bin) {
				for (int axis = 0; axis < 3; ++axis) {
					side[axis].Grow(bins.Boxes[bin][axis].Low, bins.Boxes[bin][axis].High);
					count[axis] += bins.Counts[bin][axis];
				}
			};
			for (int split = 1; split < BINS; ++split) {
				add(split - 1);
				const Four counts = Floats(count);
				leftCost[split] =
					Four::WhereOver(counts, zero, Areas(side[0], side[1], side[2]) * counts, never);
			}
			side = {};
			count = {};
			Four best = never, bestSplit = zero;
			for (int split = BINS - 1; split > 0; --split) {
				add(split);
				const Four counts = Floats(count);
				const Four right =
					Four::WhereOver(counts, zero, Areas(side[0], side[1], side[2]) * counts, never);
				const Four cost = leftCost[split] + right;
				bestSplit = Four::WhereOver(best, cost, Four::Of(float(split)), bestSplit);
				best = Four::WhereOver(best, cost, cost, best);
			}
			Cuts cuts;
			best.Store(cuts.Cost);
			bestSplit.Store(cuts.Split);
			return cuts;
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
		// As many as `BvhNode::Count` can say.
		LeafSize = std::clamp(leafSize, 1u, 0xFFFFu);
		Order.clear();
		Items.clear();
		Items.reserve(boxes.size());
		for (uint32_t index = 0; index < boxes.size(); ++index) {
			const BvhBox &box = boxes[index];
			if (box.Empty()) continue;
			const glm::vec3 &low = box.Minimum, &high = box.Maximum;
			const glm::vec3 centre = low * 0.5f + high * 0.5f;
			Items.push_back({
				{low.x, low.y, low.z, std::bit_cast<float>(index)},
				{high.x, high.y, high.z, 0.0f},
				{centre.x, centre.y, centre.z, 0.0f},
			});
		}
		Nodes.clear();
		Nodes.reserve(Items.size() * 2 / LeafSize + 1);
		Nodes.push_back({});
		Tasks.clear();
		if (!Items.empty()) Tasks.push_back({0, 0, uint32_t(Items.size()), 0});
	}

	bool BvhBuilder::Step(uint64_t &work) {
		while (!Tasks.empty()) {
			if (work == 0) return false;
			const Task task = Tasks.back();
			Tasks.pop_back();
			work -= std::min<uint64_t>(work, task.Count);
			Split(task);
		}
		Order.reserve(Items.size());
		for (const Item &item : Items)
			Order.push_back(std::bit_cast<uint32_t>(item.Low[3]));
		Items = {};
		return true;
	}

	void BvhBuilder::Split(const Task &task) {
		const auto first = Items.begin() + task.First, last = first + task.Count;
		// In the order of the items, which decides the sign of a zero.
		Bounds bounds, centroid;
		for (auto item = first; item != last; ++item) {
			bounds.Grow(Four::Load(item->Low), Four::Load(item->High));
			const Four centre = Four::Load(item->Centre);
			centroid.Grow(centre, centre);
		}
		float low[4], high[4];
		bounds.Low.Store(low);
		bounds.High.Store(high);
		Nodes[task.Node].Minimum = {low[0], low[1], low[2]};
		Nodes[task.Node].Maximum = {high[0], high[1], high[2]};
		if (task.Count <= LeafSize) {
			Nodes[task.Node].First = task.First;
			Nodes[task.Node].Count = task.Count;
			return;
		}

		const Four across = centroid.High - centroid.Low;
		float spread[4];
		across.Store(spread);
		int bestAxis = -1;
		uint32_t bestSplit = 0;
		if (task.Depth + HalvingLevels(task.Count, LeafSize) < BVH_MAX_DEPTH) {
			// All three axes in one pass. One that is too flat to split gets bins too,
			// which nothing reads.
			Bins bins;
			const Four zero = Four::Of(0.0f), most = Four::Of(float(BINS - 1)), scale = Four::Of(float(BINS));
			for (auto item = first; item != last; ++item) {
				const Four itemLow = Four::Load(item->Low), itemHigh = Four::Load(item->High);
				const Four along = (Four::Load(item->Centre) - centroid.Low) / across * scale;
				float at[4];
				Four::Lower(Four::Higher(along, zero), most).Store(at);
				uint32_t packed = 0;
				for (int axis = 0; axis < 3; ++axis) {
					const uint32_t bin = uint32_t(int(at[axis]));
					bins.Boxes[bin][axis].Grow(itemLow, itemHigh);
					++bins.Counts[bin][axis];
					packed |= bin << axis * 8;
				}
				item->High[3] = std::bit_cast<float>(packed);
			}
			const Cuts cuts = CheapestCuts(bins);
			float bestCost = std::numeric_limits<float>::infinity();
			for (int axis = 0; axis < 3; ++axis) {
				if (!(spread[axis] > 1e-12f) || !std::isfinite(spread[axis])) continue;
				if (!(cuts.Cost[axis] < bestCost)) continue;
				bestCost = cuts.Cost[axis];
				bestAxis = axis;
				bestSplit = uint32_t(cuts.Split[axis]);
			}
		}

		uint32_t leftCount = task.Count / 2;
		if (bestAxis >= 0) {
			const auto middle = std::partition(first, last, [&](const Item &item) {
				return (std::bit_cast<uint32_t>(item.High[3]) >> bestAxis * 8 & 255u) < bestSplit;
			});
			leftCount = uint32_t(middle - first);
		} else {
			// Halve along the widest axis; the index breaks ties, so coincident
			// items still split one way.
			const int axis = spread[0] >= spread[1] && spread[0] >= spread[2] ? 0
							 : spread[1] >= spread[2]						  ? 1
																			  : 2;
			std::nth_element(first, first + leftCount, last, [&](const Item &a, const Item &b) {
				return a.Centre[axis] != b.Centre[axis]
						   ? a.Centre[axis] < b.Centre[axis]
						   : std::bit_cast<uint32_t>(a.Low[3]) < std::bit_cast<uint32_t>(b.Low[3]);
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
