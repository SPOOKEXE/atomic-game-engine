#include <engine/assets/MeshOptimize.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace engine::assets {

	namespace {
		// A stretch of triangles that starts with a cold cache, so moving it costs
		// nothing.
		struct TriangleGroup {
			uint32_t First = 0;
			uint32_t Count = 0;
			float Outward = 0.0f;
		};

		// Sander, Nehab and Barczak, "Fast Triangle Reordering for Vertex Locality
		// and Reduced Overdraw" (2007). Fans around one vertex after another,
		// taking next the neighbour that leaves the cache soonest and still fits.
		// Linear in the triangles.
		//
		// `local` holds one run with its vertices renumbered from zero.
		std::vector<TriangleGroup> OrderTriangles(
			const std::vector<uint32_t> &local, uint32_t vertexCount, std::vector<uint32_t> &order
		) {
			const uint32_t triangles = static_cast<uint32_t>(local.size() / 3);
			std::vector<uint32_t> live(vertexCount, 0);
			for (const uint32_t vertex : local)
				live[vertex]++;
			std::vector<uint32_t> starts(vertexCount + 1, 0);
			for (uint32_t vertex = 0; vertex < vertexCount; vertex++)
				starts[vertex + 1] = starts[vertex] + live[vertex];
			std::vector<uint32_t> around(local.size());
			std::vector<uint32_t> filled(starts.begin(), starts.end() - 1);
			for (uint32_t triangle = 0; triangle < triangles; triangle++)
				for (uint32_t corner = 0; corner < 3; corner++)
					around[filled[local[triangle * 3 + corner]]++] = triangle;

			std::vector<uint8_t> done(triangles, 0);
			std::vector<uint32_t> entered(vertexCount, 0);
			std::vector<uint32_t> trail;
			std::vector<uint32_t> ring;
			std::vector<TriangleGroup> groups;
			// Starts past the cache, so nothing counts as held.
			uint32_t clock = VERTEX_CACHE_ENTRIES + 1;
			uint32_t scan = 0;
			order.clear();
			order.reserve(triangles);

			const auto unfinished = [&]() -> int64_t {
				while (!trail.empty()) {
					const uint32_t vertex = trail.back();
					trail.pop_back();
					if (live[vertex] > 0) return vertex;
				}
				for (; scan < vertexCount; scan++)
					if (live[scan] > 0) return scan;
				return -1;
			};

			for (int64_t fan = unfinished(); fan >= 0;) {
				if (groups.empty() || groups.back().Count > 0)
					groups.push_back({static_cast<uint32_t>(order.size()), 0, 0.0f});
				// Fans until none of the last ring still fits the cache.
				while (fan >= 0) {
					ring.clear();
					const uint32_t centre = static_cast<uint32_t>(fan);
					for (uint32_t at = starts[centre]; at < starts[centre + 1]; at++) {
						const uint32_t triangle = around[at];
						if (done[triangle] != 0) continue;
						done[triangle] = 1;
						order.push_back(triangle);
						for (uint32_t corner = 0; corner < 3; corner++) {
							const uint32_t vertex = local[triangle * 3 + corner];
							trail.push_back(vertex);
							ring.push_back(vertex);
							live[vertex]--;
							if (clock - entered[vertex] > VERTEX_CACHE_ENTRIES) entered[vertex] = clock++;
						}
					}
					fan = -1;
					int64_t best = -1;
					for (const uint32_t vertex : ring) {
						if (live[vertex] == 0) continue;
						const uint32_t age = clock - entered[vertex];
						const int64_t rank = age + 2 * live[vertex] <= VERTEX_CACHE_ENTRIES ? age : 0;
						if (rank > best) {
							best = rank;
							fan = vertex;
						}
					}
				}
				groups.back().Count = static_cast<uint32_t>(order.size()) - groups.back().First;
				fan = unfinished();
			}
			return groups;
		}

		// Puts the groups that face away from the middle of the run first: from
		// any side, they are the ones likely to cover the rest.
		void RankGroups(
			const MeshData &mesh,
			std::span<const uint32_t> indices,
			const std::vector<uint32_t> &order,
			std::vector<TriangleGroup> &groups
		) {
			const auto corner = [&](uint32_t triangle, uint32_t at) {
				const float *place = mesh.Vertices[indices[triangle * 3 + at]].Position;
				return core::Vector3(place[0], place[1], place[2]);
			};
			struct Sum {
				core::Vector3 Middle;
				core::Vector3 Facing;
				float Area = 0.0f;
			};
			const auto add = [&](Sum &sum, uint32_t triangle) {
				const core::Vector3 a = corner(triangle, 0), b = corner(triangle, 1), c = corner(triangle, 2);
				// Twice the area, and the normal's direction.
				const core::Vector3 facing = (b - a).Cross(c - a);
				const float area = std::sqrt(facing.MagnitudeSquared());
				sum.Middle = sum.Middle + (a + b + c) * (area / 3.0f);
				sum.Facing = sum.Facing + facing;
				sum.Area += area;
			};
			Sum whole;
			for (const uint32_t triangle : order)
				add(whole, triangle);
			if (!(whole.Area > 0.0f)) return;
			const core::Vector3 middle = whole.Middle / whole.Area;
			for (TriangleGroup &group : groups) {
				Sum sum;
				for (uint32_t at = 0; at < group.Count; at++)
					add(sum, order[group.First + at]);
				const float length = std::sqrt(sum.Facing.MagnitudeSquared());
				if (sum.Area > 0.0f && length > 0.0f)
					group.Outward = (sum.Middle / sum.Area - middle).Dot(sum.Facing / length);
			}
			std::stable_sort(
				groups.begin(), groups.end(), [](const TriangleGroup &a, const TriangleGroup &b) {
					return a.Outward > b.Outward;
				}
			);
		}

		void OrderRun(MeshData &mesh, size_t first, size_t count) {
			const std::span<uint32_t> indices = std::span(mesh.Indices).subspan(first, count);
			// Numbered by first use, so a run costs what it holds and not what the
			// whole mesh does.
			std::vector<uint32_t> sorted(indices.begin(), indices.end());
			std::sort(sorted.begin(), sorted.end());
			sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
			std::vector<uint32_t> local(count);
			for (size_t at = 0; at < count; at++)
				local[at] = static_cast<uint32_t>(
					std::lower_bound(sorted.begin(), sorted.end(), indices[at]) - sorted.begin()
				);
			std::vector<uint32_t> order;
			std::vector<TriangleGroup> groups =
				OrderTriangles(local, static_cast<uint32_t>(sorted.size()), order);
			RankGroups(mesh, indices, order, groups);
			std::vector<uint32_t> made;
			made.reserve(count);
			for (const TriangleGroup &group : groups)
				for (uint32_t at = 0; at < group.Count; at++)
					for (uint32_t corner = 0; corner < 3; corner++)
						made.push_back(indices[order[group.First + at] * 3 + corner]);
			// A mesh that arrived in a better order keeps it.
			if (VertexCacheMissRatio(made, mesh.Vertices.size()) <
				VertexCacheMissRatio(indices, mesh.Vertices.size()))
				std::copy(made.begin(), made.end(), indices.begin());
		}
	}

	float VertexCacheMissRatio(std::span<const uint32_t> indices, size_t vertexCount, uint32_t entries) {
		if (indices.size() < 3) return 0.0f;
		std::vector<uint64_t> entered(vertexCount, 0);
		uint64_t clock = uint64_t{entries} + 1;
		uint64_t misses = 0;
		for (const uint32_t index : indices) {
			if (index >= vertexCount) return 0.0f;
			if (clock - entered[index] > entries) {
				entered[index] = clock++;
				misses++;
			}
		}
		return static_cast<float>(static_cast<double>(misses) / static_cast<double>(indices.size() / 3));
	}

	bool OptimizeMesh(MeshData &mesh) {
		if (!mesh.IsValid()) return false;
		// Each distinct stretch once. Runs may share indices or leave gaps, and
		// reordering a stretch two runs overlap would move triangles between
		// them, so such a mesh keeps its triangle order.
		std::vector<std::pair<size_t, size_t>> runs;
		for (const Submesh &submesh : mesh.Submeshes)
			if (submesh.IndexCount > 0) runs.emplace_back(submesh.FirstIndex, submesh.IndexCount);
		if (runs.empty()) runs.emplace_back(0, mesh.Indices.size());
		std::sort(runs.begin(), runs.end());
		runs.erase(std::unique(runs.begin(), runs.end()), runs.end());
		bool apart = true;
		for (size_t at = 1; at < runs.size(); at++)
			apart = apart && runs[at - 1].first + runs[at - 1].second <= runs[at].first;
		if (apart)
			for (const auto &[first, count] : runs)
				OrderRun(mesh, first, count);

		constexpr uint32_t UNUSED = std::numeric_limits<uint32_t>::max();
		std::vector<uint32_t> moved(mesh.Vertices.size(), UNUSED);
		std::vector<uint32_t> from;
		from.reserve(mesh.Vertices.size());
		for (uint32_t &index : mesh.Indices) {
			if (moved[index] == UNUSED) {
				moved[index] = static_cast<uint32_t>(from.size());
				from.push_back(index);
			}
			index = moved[index];
		}
		std::vector<MeshVertex> vertices;
		vertices.reserve(from.size());
		for (const uint32_t old : from)
			vertices.push_back(mesh.Vertices[old]);
		mesh.Vertices = std::move(vertices);
		for (auto &channel : mesh.Attributes) {
			if (channel.empty()) continue;
			std::vector<std::array<float, 4>> values;
			values.reserve(from.size());
			for (const uint32_t old : from)
				values.push_back(channel[old]);
			channel = std::move(values);
		}
		for (MorphTarget &target : mesh.Morphs) {
			std::erase_if(target.Deltas, [&](const MorphDelta &delta) {
				return moved[delta.Vertex] == UNUSED;
			});
			for (MorphDelta &delta : target.Deltas)
				delta.Vertex = moved[delta.Vertex];
			std::sort(
				target.Deltas.begin(), target.Deltas.end(), [](const MorphDelta &a, const MorphDelta &b) {
					return a.Vertex < b.Vertex;
				}
			);
		}
		mesh.ComputeBounds();
		return true;
	}
}
