// See `ClothIslands.hpp`.

#include "ClothIslands.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace engine::deform::detail {

	namespace {
		size_t Find(std::vector<size_t> &parent, size_t group) {
			while (parent[group] != group) {
				parent[group] = parent[parent[group]];
				group = parent[group];
			}
			return group;
		}

		// The lower root is kept, so an island's root is its lowest group.
		void Join(std::vector<size_t> &parent, size_t a, size_t b) {
			a = Find(parent, a);
			b = Find(parent, b);
			if (a != b) parent[std::max(a, b)] = std::min(a, b);
		}

		// Joins the groups of each run of equal keys in sorted `pairs`.
		template <class Key>
		void JoinRuns(std::vector<std::pair<Key, size_t>> &pairs, std::vector<size_t> &parent) {
			std::sort(pairs.begin(), pairs.end());
			for (size_t at = 1; at < pairs.size(); ++at)
				if (pairs[at].first == pairs[at - 1].first)
					Join(parent, pairs[at - 1].second, pairs[at].second);
		}
	}

	void BuildIslands(std::span<const IslandTies> groups, Islands &islands) {
		const size_t count = groups.size();
		std::vector<size_t> &parent = islands.Parent;
		parent.resize(count);
		std::iota(parent.begin(), parent.end(), size_t{0});
		std::vector<std::pair<uint64_t, size_t>> &bodies = islands.BodyPairs;
		std::vector<std::pair<uint32_t, size_t>> &colliders = islands.ColliderPairs;
		bodies.clear();
		colliders.clear();
		for (size_t group = 0; group < count; ++group) {
			const IslandTies &ties = groups[group];
			for (const uint64_t body : ties.Bodies)
				bodies.emplace_back(body, group);
			if (ties.Colliders != 0) colliders.emplace_back(ties.Colliders, group);
			for (const size_t followed : ties.Follows)
				if (followed < count) Join(parent, group, followed);
		}
		JoinRuns(bodies, parent);
		JoinRuns(colliders, parent);

		// A root comes before the rest of its island, so its number is known
		// by the time they are reached.
		std::vector<size_t> &islandOf = islands.IslandOf;
		islandOf.resize(count);
		islands.Follows.clear();
		for (size_t group = 0; group < count; ++group) {
			const size_t root = Find(parent, group);
			if (root == group) {
				islandOf[group] = islands.Follows.size();
				islands.Follows.push_back(false);
			} else
				islandOf[group] = islandOf[root];
			if (!groups[group].Follows.empty()) islands.Follows[islandOf[group]] = true;
		}
		const size_t made = islands.Follows.size();

		// Counted, then placed: groups in ascending order, and bodies in the
		// order the sort left them, each run of one body once.
		auto firstOfRun = [&](size_t at) { return at == 0 || bodies[at].first != bodies[at - 1].first; };
		islands.GroupStarts.assign(made + 1, 0);
		for (size_t group = 0; group < count; ++group)
			++islands.GroupStarts[islandOf[group] + 1];
		islands.BodyStarts.assign(made + 1, 0);
		for (size_t at = 0; at < bodies.size(); ++at)
			if (firstOfRun(at)) ++islands.BodyStarts[islandOf[bodies[at].second] + 1];
		for (size_t i = 0; i < made; ++i) {
			islands.GroupStarts[i + 1] += islands.GroupStarts[i];
			islands.BodyStarts[i + 1] += islands.BodyStarts[i];
		}
		std::vector<size_t> &next = islands.Next;
		next.assign(islands.GroupStarts.begin(), islands.GroupStarts.end() - 1);
		islands.Groups.resize(count);
		for (size_t group = 0; group < count; ++group)
			islands.Groups[next[islandOf[group]]++] = group;
		next.assign(islands.BodyStarts.begin(), islands.BodyStarts.end() - 1);
		islands.Bodies.resize(islands.BodyStarts[made]);
		for (size_t at = 0; at < bodies.size(); ++at)
			if (firstOfRun(at)) islands.Bodies[next[islandOf[bodies[at].second]]++] = bodies[at].first;
	}
}
