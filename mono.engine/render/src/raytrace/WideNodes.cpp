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
		if (sources[0] == NO_WIDE_CHILD) return;
		// The sides of all four along one axis, then the next. One that is not there has the
		// first's, so that every loop has a fixed length and becomes vectors, and drops out of
		// the bytes at the end.
		float low[3][WIDE_CHILDREN], high[3][WIDE_CHILDREN];
		uint32_t there = 0;
		for (uint32_t child = 0; child < WIDE_CHILDREN; ++child) {
			const bool held = sources[child] != NO_WIDE_CHILD;
			const BvhNode &node = nodes[held ? sources[child] : sources[0]];
			there |= held ? 255u << child * 8 : 0u;
			for (int axis = 0; axis < 3; ++axis) {
				low[axis][child] = node.Minimum[axis];
				high[axis][child] = node.Maximum[axis];
			}
		}
		glm::vec3 scales;
		for (int axis = 0; axis < 3; ++axis) {
			const float *lows = low[axis], *highs = high[axis];
			const float origin = std::min(std::min(lows[0], lows[1]), std::min(lows[2], lows[3]));
			const float top = std::max(std::max(highs[0], highs[1]), std::max(highs[2], highs[3]));
			// Powers of two, so that one over the scale is exact as well.
			const int power = WidePower(origin, top);
			const float scale = PowerOfTwo(power), each = PowerOfTwo(-power);
			// The last step at or below a low side and the first at or above a high one, as
			// they come out when a device adds them up. Only the subtraction rounds, so a step
			// is at most one off.
			std::array<int32_t, WIDE_CHILDREN> below, above;
			for (uint32_t child = 0; child < WIDE_CHILDREN; ++child) {
				const int32_t step = int32_t(std::min((lows[child] - origin) * each, STEPS));
				below[child] = step - int32_t(origin + scale * float(step) > lows[child]);
			}
			for (uint32_t child = 0; child < WIDE_CHILDREN; ++child) {
				const float exact = std::min((highs[child] - origin) * each, STEPS);
				int32_t step = int32_t(exact);
				step += int32_t(float(step) < exact);
				step += int32_t(origin + scale * float(step) < highs[child]);
				above[child] = std::min(step, int32_t(STEPS));
			}
			uint32_t lowest = 0, highest = 0;
			for (uint32_t child = 0; child < WIDE_CHILDREN; ++child) {
				lowest |= uint32_t(below[child]) << child * 8;
				highest |= uint32_t(above[child]) << child * 8;
			}
			wide.Origin[axis] = origin;
			scales[axis] = scale;
			wide.Low[axis] = lowest & there;
			wide.High[axis] = highest & there;
		}
		wide.ScaleX = scales.x, wide.ScaleY = scales.y, wide.ScaleZ = scales.z;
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
					wide.Words[child] = node.First | uint32_t(node.Count) << WIDE_COUNT_SHIFT;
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
