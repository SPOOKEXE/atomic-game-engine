#include "raytrace/WideNodes.hpp"

#include <algorithm>
#include <bit>
#include <limits>

namespace engine::render {
	namespace {
		constexpr float STEPS = 255.0f;

		// Two to the power of `power`, which is at least -126 and at most 127.
		float PowerOfTwo(int power) {
			return std::bit_cast<float>(uint32_t(power + 127) << 23);
		}

		// The least power of two that gets from `low` to `high` in 255 steps.
		int WidePower(float low, float high) {
			const float size = high - low;
			if (!(size > 0.0f)) return 0;
			// The power above, which is one too many for a size that is a power itself.
			int power = int(std::bit_cast<uint32_t>(size / STEPS) >> 23) - 126;
			power = std::clamp(power, -126, 126);
			if (power > -126 && PowerOfTwo(power - 1) * STEPS >= size) --power;
			while (power < 126 && low + PowerOfTwo(power) * STEPS < high)
				++power;
			return power;
		}

		// The last step at or below `side`, and the first at or above it, as they come out
		// when a device adds them up. `each` is one over the scale.
		uint32_t StepBelow(float origin, float scale, float each, float side) {
			uint32_t step = uint32_t(int(std::clamp((side - origin) * each, 0.0f, STEPS)));
			while (step > 0 && origin + scale * float(step) > side)
				--step;
			return step;
		}
		uint32_t StepAbove(float origin, float scale, float each, float side) {
			const float exact = std::clamp((side - origin) * each, 0.0f, STEPS);
			uint32_t step = uint32_t(int(exact));
			step += float(step) < exact ? 1 : 0;
			while (step < uint32_t(STEPS) && origin + scale * float(step) < side)
				++step;
			return step;
		}
	}

	BvhBox WideNode::Box(uint32_t child) const {
		const glm::vec3 scale(ScaleX, ScaleY, ScaleZ);
		BvhBox box;
		for (int axis = 0; axis < 3; ++axis) {
			box.Minimum[axis] = Origin[axis] + scale[axis] * float(Low[axis] >> child * 8 & 255u);
			box.Maximum[axis] = Origin[axis] + scale[axis] * float(High[axis] >> child * 8 & 255u);
		}
		return box;
	}

	void FitWide(WideNode &wide, std::span<const BvhNode> nodes, const WideSources &sources) {
		BvhBox bounds;
		uint32_t count = 0;
		for (; count < WIDE_CHILDREN && sources[count] != NO_WIDE_CHILD; ++count)
			bounds.Grow(BvhBox{nodes[sources[count]].Minimum, nodes[sources[count]].Maximum});
		if (count == 0) return;
		// Powers of two, so that one over the scale is exact as well.
		glm::vec3 scale, each;
		for (int axis = 0; axis < 3; ++axis) {
			const int power = WidePower(bounds.Minimum[axis], bounds.Maximum[axis]);
			scale[axis] = PowerOfTwo(power);
			each[axis] = PowerOfTwo(-power);
		}
		wide.Origin = bounds.Minimum;
		wide.ScaleX = scale.x, wide.ScaleY = scale.y, wide.ScaleZ = scale.z;
		wide.Low = wide.High = {};
		for (uint32_t child = 0; child < count; ++child) {
			const BvhNode &node = nodes[sources[child]];
			for (int axis = 0; axis < 3; ++axis) {
				const float origin = wide.Origin[axis];
				wide.Low[axis] |= StepBelow(origin, scale[axis], each[axis], node.Minimum[axis]) << child * 8;
				wide.High[axis] |= StepAbove(origin, scale[axis], each[axis], node.Maximum[axis])
								   << child * 8;
			}
		}
	}

	void WideBuilder::Begin(std::span<const BvhNode> nodes) {
		Nodes.clear();
		Nodes.reserve(WideRoom(uint32_t(nodes.size())));
		Sources.clear();
		Sources.reserve(WideRoom(uint32_t(nodes.size())));
		Queue.clear();
		Heights.assign(nodes.size(), 0);
		// A child follows its parent.
		for (size_t index = nodes.size(); index-- > 0;) {
			const BvhNode &node = nodes[index];
			if (node.Count == 0 && node.First > index)
				Heights[index] = uint8_t(1 + std::max(Heights[node.First], Heights[node.First + 1]));
		}
		if (!nodes.empty()) Queue.push_back({0, BVH_MAX_DEPTH});
	}

	bool WideBuilder::Step(std::span<const BvhNode> nodes, uint64_t &work) {
		while (Nodes.size() < Queue.size()) {
			if (work == 0) return false;
			const Open open = Queue[Nodes.size()];
			std::array<uint32_t, WIDE_CHILDREN> held{};
			uint32_t count = 0;
			const BvhNode &from = nodes[open.Node];
			// A tree that is one leaf has a node over it, and an empty one a node of nothing.
			if (from.Count > 0) {
				held[count++] = open.Node;
			} else if (from.First > open.Node) {
				held[count++] = from.First;
				held[count++] = from.First + 1;
			}
			// The largest gives way to its two children, as a ray is likeliest to need those.
			while (count >= 2 && count < WIDE_CHILDREN) {
				uint32_t opens = WIDE_CHILDREN;
				float most = -1.0f;
				for (uint32_t child = 0; child < count; ++child) {
					const BvhNode &node = nodes[held[child]];
					const float area = BvhBox{node.Minimum, node.Maximum}.Area();
					if (node.Count == 0 && area > most) most = area, opens = child;
				}
				if (opens == WIDE_CHILDREN) break;
				// With one more put off here, each must still have the levels it needs below.
				bool fits = true;
				for (uint32_t child = 0; child < count; ++child)
					fits = fits && count + Heights[held[child]] - (child == opens ? 1 : 0) <= open.Room;
				if (!fits) break;
				const uint32_t first = nodes[held[opens]].First;
				held[opens] = first;
				held[count++] = first + 1;
			}
			work -= std::min<uint64_t>(work, count + 1);

			WideNode wide;
			WideSources sources{NO_WIDE_CHILD, NO_WIDE_CHILD, NO_WIDE_CHILD, NO_WIDE_CHILD};
			for (uint32_t child = 0; child < count; ++child) {
				const BvhNode &node = nodes[held[child]];
				sources[child] = held[child];
				if (node.Count > 0) {
					wide.Words[child] = node.First | node.Count << WIDE_COUNT_SHIFT;
				} else {
					wide.Words[child] = uint32_t(Queue.size());
					Queue.push_back({held[child], open.Room - (count - 1)});
				}
			}
			FitWide(wide, nodes, sources);
			Sources.push_back(sources);
			Nodes.push_back(wide);
		}
		return true;
	}

	void WideBuilder::Build(std::span<const BvhNode> nodes) {
		Begin(nodes);
		for (uint64_t work = std::numeric_limits<uint64_t>::max(); !Step(nodes, work);)
			work = std::numeric_limits<uint64_t>::max();
	}
}
