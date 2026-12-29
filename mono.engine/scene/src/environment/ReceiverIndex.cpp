#include <engine/parallel/Jobs.hpp>
#include <engine/scene/environment/ReceiverIndex.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <utility>

namespace engine::scene {
	namespace {
		// Receivers in a leaf.
		constexpr uint32_t LEAF_RECEIVERS = 6;
		// Questions that pay for one level of a tree. Making a level looks at every box a few
		// times on this thread, and a plain question looks at every box once on some worker.
		constexpr size_t TREE_LEVEL_QUESTIONS = 8;
		// Boxes one job looks at, and about how many of a tree one question looks at.
		constexpr size_t RECEIVER_JOB_BOXES = 4096;
		constexpr size_t TREE_QUESTION_BOXES = 64;

		// Written out over plain floats: this is the whole cost of a selection, and in an
		// unoptimised build the calls of a vector type were most of it.
		//
		// Every step rounds the same way for a larger difference, so what this gives for a
		// box is never more than what it gives for a box or a point inside. That is what
		// lets a branch be left out without changing an answer.
		float SquaredTo(const float *low, const float *high, const float *place) {
			const float x =
				place[0] - (place[0] < low[0] ? low[0] : (place[0] > high[0] ? high[0] : place[0]));
			const float y =
				place[1] - (place[1] < low[1] ? low[1] : (place[1] > high[1] ? high[1] : place[1]));
			const float z =
				place[2] - (place[2] < low[2] ? low[2] : (place[2] > high[2] ? high[2] : place[2]));
			return x * x + y * y + z * z;
		}
	}

	void ReceiverIndex::Build(std::span<const core::AABB> receivers, size_t questions) {
		Receivers.clear();
		Nodes.clear();
		Loose = 0;
		Receivers.reserve(receivers.size());
		for (const core::AABB &box : receivers) {
			const core::Vector3 middle = box.Centre();
			Receivers.push_back({
				{box.Minimum.X, box.Minimum.Y, box.Minimum.Z},
				{box.Maximum.X, box.Maximum.Y, box.Maximum.Z},
				{middle.X, middle.Y, middle.Z},
				{middle.X, middle.Y, middle.Z},
			});
		}
		const auto count = static_cast<uint32_t>(Receivers.size());
		if (questions < TREE_LEVEL_QUESTIONS * std::bit_width(count / LEAF_RECEIVERS) ||
			count <= LEAF_RECEIVERS) {
			Loose = count;
			return;
		}
		// A box inside out or without a number has no place in a tree.
		const auto proper = std::partition(Receivers.begin(), Receivers.end(), [](const Extent &box) {
			for (size_t axis = 0; axis < 3; axis++)
				if (!(box.Low[axis] <= box.High[axis]) || !std::isfinite(box.High[axis] - box.Low[axis]) ||
					!std::isfinite(box.MiddleLow[axis]))
					return true;
			return false;
		});
		Loose = static_cast<uint32_t>(proper - Receivers.begin());
		if (Loose < count) (void)Split(Loose, count - Loose);
	}

	uint32_t ReceiverIndex::Split(uint32_t first, uint32_t count) {
		const auto begin = Receivers.begin() + first;
		const auto end = begin + count;
		Node node;
		node.Box = *begin;
		for (auto box = begin + 1; box != end; ++box)
			for (size_t axis = 0; axis < 3; axis++) {
				node.Box.Low[axis] = std::min(node.Box.Low[axis], box->Low[axis]);
				node.Box.High[axis] = std::max(node.Box.High[axis], box->High[axis]);
				node.Box.MiddleLow[axis] = std::min(node.Box.MiddleLow[axis], box->MiddleLow[axis]);
				node.Box.MiddleHigh[axis] = std::max(node.Box.MiddleHigh[axis], box->MiddleHigh[axis]);
			}
		const auto at = static_cast<uint32_t>(Nodes.size());
		if (count <= LEAF_RECEIVERS) {
			node.First = first;
			node.Count = count;
			Nodes.push_back(node);
			return at;
		}
		size_t longest = 0;
		for (size_t axis = 1; axis < 3; axis++)
			if (node.Box.MiddleHigh[axis] - node.Box.MiddleLow[axis] >
				node.Box.MiddleHigh[longest] - node.Box.MiddleLow[longest])
				longest = axis;
		const uint32_t half = count / 2;
		std::nth_element(begin, begin + half, end, [longest](const Extent &one, const Extent &other) {
			return one.MiddleLow[longest] < other.MiddleLow[longest];
		});
		Nodes.push_back(node);
		(void)Split(first, half);
		const uint32_t second = Split(first + half, count - half);
		Nodes[at].Second = second;
		return at;
	}

	ReceiverDistance ReceiverIndex::Nearest(const core::Vector3 &where) const {
		const float place[3]{where.X, where.Y, where.Z};
		ReceiverDistance found;
		const auto look = [&](uint32_t first, uint32_t count) {
			for (uint32_t at = first; at < first + count; at++) {
				const Extent &box = Receivers[at];
				const float nearest = SquaredTo(box.Low, box.High, place);
				if (nearest < found.NearestSquared) found.NearestSquared = nearest;
				const float x = place[0] - box.MiddleLow[0], y = place[1] - box.MiddleLow[1],
							z = place[2] - box.MiddleLow[2];
				const float centre = x * x + y * y + z * z;
				if (centre < found.CentreSquared) found.CentreSquared = centre;
			}
		};
		look(0, Loose);
		if (Nodes.empty()) return found;

		// Each split halves the count, so 32 levels hold every count there is.
		struct Waiting {
			uint32_t Node;
			float Nearest, Centre;
		};
		std::array<Waiting, 33> waiting;
		size_t held = 0;
		const auto push = [&](uint32_t node) {
			const Extent &box = Nodes[node].Box;
			waiting[held++] = {
				node, SquaredTo(box.Low, box.High, place), SquaredTo(box.MiddleLow, box.MiddleHigh, place)
			};
		};
		push(0);
		while (held > 0) {
			const Waiting next = waiting[--held];
			if (next.Nearest >= found.NearestSquared && next.Centre >= found.CentreSquared) continue;
			const Node &node = Nodes[next.Node];
			if (node.Count > 0) {
				look(node.First, node.Count);
				continue;
			}
			// The nearer child goes last and so is walked first.
			push(next.Node + 1);
			push(node.Second);
			if (waiting[held - 2].Centre < waiting[held - 1].Centre)
				std::swap(waiting[held - 2], waiting[held - 1]);
		}
		return found;
	}

	void
	ReceiverIndex::Nearest(std::span<const core::Vector3> places, std::vector<ReceiverDistance> &out) const {
		out.resize(places.size());
		const size_t boxes =
			Nodes.empty() ? Receivers.size() : std::min(Receivers.size(), TREE_QUESTION_BOXES);
		const size_t grain = std::max<size_t>(1, RECEIVER_JOB_BOXES / std::max<size_t>(boxes, 1));
		parallel::Jobs::For(
			places.size(),
			grain,
			[&](size_t first, size_t last) {
				for (size_t at = first; at < last; at++)
					out[at] = Nearest(places[at]);
			},
			grain * 2
		);
	}
}
