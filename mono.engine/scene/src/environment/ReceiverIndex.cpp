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

		// Parts of a tree that are made at once. A power of two.
		constexpr size_t SHARED_STRETCHES = 64;

		// How many nodes a tree over so many receivers has, itself counted.
		uint32_t NodesOf(uint32_t count) {
			// Halving gives at most two counts on a level, `low` and one more.
			uint64_t nodes = 0, low = count, lows = 1, highs = 0;
			while (lows + highs > 0) {
				nodes += lows + highs;
				if (low > LEAF_RECEIVERS) {
					const uint64_t evens = low % 2 == 0 ? 2 * lows + highs : lows;
					const uint64_t odds = low % 2 == 0 ? highs : lows + 2 * highs;
					low /= 2, lows = evens, highs = odds;
				} else {
					// Only the larger count can still be split.
					if (low + 1 > LEAF_RECEIVERS) nodes += 2 * highs;
					break;
				}
			}
			return static_cast<uint32_t>(nodes);
		}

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
		Nodes.clear();
		Shown.clear();
		NodeShown.clear();
		PlaceOf.clear();
		Loose = 0;
		Receivers.resize(receivers.size());
		parallel::Jobs::For(receivers.size(), RECEIVER_JOB_BOXES, [&](size_t begin, size_t end) {
			const core::AABB *const boxes = receivers.data();
			Extent *const extents = Receivers.data();
			for (size_t at = begin; at < end; at++) {
				const core::AABB &box = boxes[at];
				const core::Vector3 middle = box.Centre();
				extents[at] = {
					{box.Minimum.X, box.Minimum.Y, box.Minimum.Z},
					{box.Maximum.X, box.Maximum.Y, box.Maximum.Z},
					{middle.X, middle.Y, middle.Z},
					{middle.X, middle.Y, middle.Z},
					static_cast<uint32_t>(at),
				};
			}
		});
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
		if (Loose == count) return;

		// A node's place says nothing of what is in it, so both halves of a split can be
		// made at once. The first few splits are level by level, for enough of them to
		// share out, and what is left under each is one job.
		Nodes.resize(NodesOf(count - Loose));
		std::array<std::array<Stretch, SHARED_STRETCHES>, 2> levels;
		levels[0][0] = {Loose, count - Loose, 0};
		size_t held = 1, level = 0;
		for (; held > 0 && held < SHARED_STRETCHES && levels[level][0].Count > RECEIVER_JOB_BOXES;
			 level ^= 1) {
			auto &now = levels[level], &next = levels[level ^ 1];
			parallel::Jobs::For(
				held,
				1,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++)
						(void)Split(now[at], next[at * 2], next[at * 2 + 1]);
				},
				1
			);
			held *= 2;
		}
		parallel::Jobs::For(
			held,
			1,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++)
					SplitAll(levels[level][at]);
			},
			1
		);
	}

	void ReceiverIndex::Show(std::span<const uint32_t> receivers) {
		if (PlaceOf.size() != Receivers.size()) {
			PlaceOf.resize(Receivers.size());
			for (uint32_t at = 0; at < Receivers.size(); at++)
				PlaceOf[Receivers[at].Row] = at;
			LeafOf.assign(Receivers.size(), 0);
			Over.assign(Nodes.size(), 0);
			for (uint32_t at = 0; at < Nodes.size(); at++) {
				const Node &node = Nodes[at];
				if (node.Count > 0)
					std::fill_n(LeafOf.begin() + node.First, node.Count, at);
				else
					Over[at + 1] = Over[node.Second] = at;
			}
		}
		Shown.assign(Receivers.size(), 0);
		NodeShown.assign(Nodes.size(), 0);
		for (const uint32_t row : receivers) {
			const uint32_t at = PlaceOf[row];
			Shown[at] = 1;
			if (at >= Loose) NodeShown[LeafOf[at]] = 1;
		}
		// What is over a node comes before it.
		for (size_t at = NodeShown.size(); at-- > 1;)
			NodeShown[Over[at]] |= NodeShown[at];
	}

	bool ReceiverIndex::Split(const Stretch &stretch, Stretch &near, Stretch &far) {
		Extent *const begin = Receivers.data() + stretch.First;
		Extent *const end = begin + stretch.Count;
		Node &node = Nodes[stretch.Node];
		node = {.Box = *begin};
		for (const Extent *box = begin + 1; box != end; ++box)
			for (size_t axis = 0; axis < 3; axis++) {
				node.Box.Low[axis] = std::min(node.Box.Low[axis], box->Low[axis]);
				node.Box.High[axis] = std::max(node.Box.High[axis], box->High[axis]);
				node.Box.MiddleLow[axis] = std::min(node.Box.MiddleLow[axis], box->MiddleLow[axis]);
				node.Box.MiddleHigh[axis] = std::max(node.Box.MiddleHigh[axis], box->MiddleHigh[axis]);
			}
		if (stretch.Count <= LEAF_RECEIVERS) {
			node.First = stretch.First;
			node.Count = stretch.Count;
			return false;
		}
		size_t longest = 0;
		for (size_t axis = 1; axis < 3; axis++)
			if (node.Box.MiddleHigh[axis] - node.Box.MiddleLow[axis] >
				node.Box.MiddleHigh[longest] - node.Box.MiddleLow[longest])
				longest = axis;
		const uint32_t half = stretch.Count / 2;
		std::nth_element(begin, begin + half, end, [longest](const Extent &one, const Extent &other) {
			return one.MiddleLow[longest] < other.MiddleLow[longest];
		});
		near = {stretch.First, half, stretch.Node + 1};
		far = {stretch.First + half, stretch.Count - half, near.Node + NodesOf(half)};
		node.Second = far.Node;
		return true;
	}

	void ReceiverIndex::SplitAll(const Stretch &stretch) {
		Stretch near, far;
		if (!Split(stretch, near, far)) return;
		SplitAll(near);
		SplitAll(far);
	}

	ReceiverDistance ReceiverIndex::Nearest(const core::Vector3 &where) const {
		const float place[3]{where.X, where.Y, where.Z};
		ReceiverDistance found;
		const bool some = !Shown.empty();
		const auto look = [&](uint32_t first, uint32_t count) {
			for (uint32_t at = first; at < first + count; at++) {
				if (some && Shown[at] == 0) continue;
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
			if (some && NodeShown[node] == 0) return;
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
			const size_t before = held;
			push(next.Node + 1);
			push(node.Second);
			if (held == before + 2 && waiting[held - 2].Centre < waiting[held - 1].Centre)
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
