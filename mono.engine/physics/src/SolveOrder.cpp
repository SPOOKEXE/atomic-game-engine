#include "SolveOrder.hpp"

#include <algorithm>
#include <bit>
#include <numeric>

namespace engine::physics {

	namespace order {
		// Colours a body's neighbours can rule out in one word. A body past them
		// gets a wave of its own.
		constexpr uint32_t SHARED_COLOURS = 64;

		uint32_t Find(std::vector<uint32_t> &parent, uint32_t body) {
			while (parent[body] != body) {
				parent[body] = parent[parent[body]];
				body = parent[body];
			}
			return body;
		}

		// Turns counts at `[1 ..]` into starting offsets.
		void Accumulate(std::vector<uint32_t> &counts) {
			for (size_t at = 1; at < counts.size(); at++)
				counts[at] += counts[at - 1];
		}

		// Writes constraint indices into `out`, grouped by island and otherwise in
		// their given order, and the range of each island through `range`.
		template <class Range>
		void GroupByIsland(
			std::span<const BlockEdge> edges,
			BlockOrder &order,
			size_t islands,
			std::vector<uint32_t> &out,
			Range &&range
		) {
			const auto islandOf = [&](const BlockEdge &edge) {
				const uint32_t first = order.Island[edge.A];
				return first != BlockOrder::NONE ? first : order.Island[edge.B];
			};
			order.Count.assign(islands + 1, 0);
			for (const BlockEdge &edge : edges)
				order.Count[islandOf(edge) + 1]++;
			Accumulate(order.Count);
			for (uint32_t at = 0; at < islands; at++)
				range(at, order.Count[at], order.Count[at + 1] - order.Count[at]);
			out.resize(edges.size());
			for (uint32_t at = 0; at < edges.size(); at++)
				out[order.Count[islandOf(edges[at])]++] = at;
		}
	}

	void OrderBlocks(
		std::span<const uint8_t> movable,
		std::span<const BlockEdge> contacts,
		std::span<const BlockEdge> joints,
		BlockOrder &out,
		RigidBlocks &blocks
	) {
		const uint32_t bodies = static_cast<uint32_t>(movable.size());
		blocks.Islands.clear();
		blocks.Waves.clear();

		// Who touches whom. Only links between two movable bodies matter: one
		// floor couples nothing.
		out.Parent.resize(bodies);
		std::iota(out.Parent.begin(), out.Parent.end(), 0u);
		out.Degree.assign(static_cast<size_t>(bodies) + 1, 0);
		out.Island.assign(bodies, BlockOrder::NONE);
		// Marked while any constraint names the body.
		constexpr uint32_t NAMED = 0;
		const auto join = [&](const BlockEdge &edge) {
			const bool first = movable[edge.A] != 0, second = movable[edge.B] != 0;
			if (first) out.Island[edge.A] = NAMED;
			if (second) out.Island[edge.B] = NAMED;
			if (!first || !second) return;
			out.Degree[edge.A + 1]++;
			out.Degree[edge.B + 1]++;
			const uint32_t a = order::Find(out.Parent, edge.A), b = order::Find(out.Parent, edge.B);
			if (a != b) out.Parent[std::max(a, b)] = std::min(a, b);
		};
		for (const BlockEdge &edge : contacts)
			join(edge);
		for (const BlockEdge &edge : joints)
			join(edge);
		order::Accumulate(out.Degree);
		out.Neighbours.resize(out.Degree[bodies]);
		out.Scratch.assign(out.Degree.begin(), out.Degree.end() - 1);
		const auto link = [&](const BlockEdge &edge) {
			if (movable[edge.A] == 0 || movable[edge.B] == 0) return;
			out.Neighbours[out.Scratch[edge.A]++] = edge.B;
			out.Neighbours[out.Scratch[edge.B]++] = edge.A;
		};
		for (const BlockEdge &edge : contacts)
			link(edge);
		for (const BlockEdge &edge : joints)
			link(edge);

		// The lowest colour no earlier neighbour took.
		out.Colour.assign(bodies, 0);
		uint32_t colours = order::SHARED_COLOURS;
		for (uint32_t body = 0; body < bodies; body++) {
			if (out.Island[body] == BlockOrder::NONE) continue;
			uint64_t taken = 0;
			for (uint32_t at = out.Degree[body]; at < out.Degree[body + 1]; at++) {
				const uint32_t other = out.Neighbours[at];
				if (other < body && out.Colour[other] < order::SHARED_COLOURS)
					taken |= uint64_t{1} << out.Colour[other];
			}
			const uint32_t lowest = static_cast<uint32_t>(std::countr_one(taken));
			out.Colour[body] = lowest < order::SHARED_COLOURS ? lowest : colours++;
		}

		// Islands numbered by their lowest body, which is the root the union
		// always kept.
		uint32_t islands = 0;
		uint32_t named = 0;
		for (uint32_t body = 0; body < bodies; body++) {
			if (out.Island[body] == BlockOrder::NONE) continue;
			named++;
			const uint32_t root = order::Find(out.Parent, body);
			out.Island[body] = root == body ? islands++ : out.Island[root];
		}
		out.MovableSlots = named;

		// Bodies by island, then colour, then index: two stable counting passes.
		out.Count.assign(static_cast<size_t>(colours) + 1, 0);
		for (uint32_t body = 0; body < bodies; body++)
			if (out.Island[body] != BlockOrder::NONE) out.Count[out.Colour[body] + 1]++;
		order::Accumulate(out.Count);
		out.Scratch.resize(named);
		for (uint32_t body = 0; body < bodies; body++)
			if (out.Island[body] != BlockOrder::NONE) out.Scratch[out.Count[out.Colour[body]]++] = body;
		out.Count.assign(static_cast<size_t>(islands) + 1, 0);
		for (const uint32_t body : out.Scratch)
			out.Count[out.Island[body] + 1]++;
		order::Accumulate(out.Count);
		blocks.Islands.resize(islands);
		for (uint32_t island = 0; island < islands; island++) {
			blocks.Islands[island] = BlockIsland{};
			blocks.Islands[island].FirstBody = out.Count[island];
			blocks.Islands[island].BodyCount = out.Count[island + 1] - out.Count[island];
		}
		out.Body.resize(bodies);
		out.Slot.resize(bodies);
		for (const uint32_t body : out.Scratch)
			out.Body[out.Count[out.Island[body]]++] = body;
		uint32_t next = named;
		for (uint32_t body = 0; body < bodies; body++)
			if (out.Island[body] == BlockOrder::NONE) out.Body[next++] = body;
		for (uint32_t slot = 0; slot < bodies; slot++)
			out.Slot[out.Body[slot]] = slot;

		for (BlockIsland &island : blocks.Islands) {
			island.FirstWave = static_cast<uint32_t>(blocks.Waves.size());
			const uint32_t end = island.FirstBody + island.BodyCount;
			for (uint32_t slot = island.FirstBody; slot < end;) {
				BlockWave wave{slot, 0};
				const uint32_t colour = out.Colour[out.Body[slot]];
				while (slot < end && out.Colour[out.Body[slot]] == colour)
					slot++;
				wave.Count = slot - wave.First;
				blocks.Waves.push_back(wave);
			}
			island.WaveCount = static_cast<uint32_t>(blocks.Waves.size()) - island.FirstWave;
		}

		order::GroupByIsland(
			contacts, out, islands, out.Contacts, [&](uint32_t island, uint32_t first, uint32_t count) {
				blocks.Islands[island].FirstContact = first;
				blocks.Islands[island].ContactCount = count;
			}
		);
		order::GroupByIsland(
			joints, out, islands, out.Joints, [&](uint32_t island, uint32_t first, uint32_t count) {
				blocks.Islands[island].FirstJoint = first;
				blocks.Islands[island].JointCount = count;
			}
		);
	}

	void LinkBlocks(
		std::span<const BlockEdge> contacts,
		std::span<const BlockEdge> joints,
		const BlockOrder &order,
		RigidBlocks &blocks
	) {
		const uint32_t movable = order.MovableSlots;
		// Calls `visit(at, slot, second)` for each movable end, in solving order.
		const auto each = [&](std::span<const BlockEdge> edges,
							  const std::vector<uint32_t> &list,
							  auto &&visit) {
			for (uint32_t at = 0; at < list.size(); at++) {
				const uint32_t first = order.Slot[edges[list[at]].A], second = order.Slot[edges[list[at]].B];
				if (first < movable) visit(at, first, uint32_t{0});
				if (second < movable) visit(at, second, BlockTouch::SECOND);
			}
		};
		blocks.TouchStart.assign(static_cast<size_t>(movable) + 1, 0);
		const auto count = [&](uint32_t, uint32_t slot, uint32_t) { blocks.TouchStart[slot + 1]++; };
		each(contacts, order.Contacts, count);
		each(joints, order.Joints, count);
		for (uint32_t slot = 0; slot < movable; slot++)
			blocks.TouchStart[slot + 1] += blocks.TouchStart[slot];
		blocks.Touching.resize(blocks.TouchStart[movable]);
		static thread_local std::vector<uint32_t> owned;
		std::vector<uint32_t> &cursor = owned;
		cursor.assign(blocks.TouchStart.begin(), blocks.TouchStart.end() - 1);
		const auto fill = [&](uint32_t kind) {
			return [&blocks, &cursor, kind](uint32_t at, uint32_t slot, uint32_t second) {
				blocks.Touching[cursor[slot]++] = BlockTouch{(at << 2) | kind | second};
			};
		};
		each(contacts, order.Contacts, fill(0));
		each(joints, order.Joints, fill(BlockTouch::JOINT));
	}
}
