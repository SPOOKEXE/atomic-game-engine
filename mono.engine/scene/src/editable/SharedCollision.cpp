#include "editable/SharedCollision.hpp"

#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Metrics.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		struct Table {
			std::mutex Guard;
			std::unordered_multimap<uint64_t, SharedCollision> Held;
			// Calls of `TidySharedCollision` since it last looked at every shape.
			uint32_t Untidy = 0;
			// How many shapes there may be before it looks at once.
			size_t Limit = 64;
		};

		Table &Shared() {
			static Table table;
			return table;
		}

		// A key that equal meshes have in common. It looks at a few records only, as the
		// bytes are compared before two worlds share a shape.
		uint64_t KeyOf(std::span<const core::Vector3> points, std::span<const uint32_t> indices) {
			constexpr size_t LOOKS = 64;
			uint64_t key = 0xcbf29ce484222325ull;
			const auto add = [&key](uint64_t value) {
				key = (key ^ value) * 0x100000001b3ull;
				key ^= key >> 29;
			};
			add(points.size());
			add(indices.size());
			for (size_t at = 0; at < points.size(); at += points.size() / LOOKS + 1) {
				add(std::bit_cast<uint32_t>(points[at].X));
				add(std::bit_cast<uint32_t>(points[at].Y));
				add(std::bit_cast<uint32_t>(points[at].Z));
			}
			for (size_t at = 0; at < indices.size(); at += indices.size() / LOOKS + 1)
				add(indices[at]);
			return key;
		}

		// Whether a shape is of these very bytes. A mesh with a triangle that was left out
		// of its shape never is, and is built for every world.
		bool IsOf(
			const collision::TriangleMesh &shape,
			std::span<const core::Vector3> points,
			std::span<const uint32_t> indices
		) {
			static_assert(sizeof(core::Vector3) == 3 * sizeof(float));
			return shape.Vertices.size() == points.size() && shape.Indices.size() == indices.size() &&
				   std::memcmp(shape.Vertices.data(), points.data(), points.size_bytes()) == 0 &&
				   std::memcmp(shape.Indices.data(), indices.data(), indices.size_bytes()) == 0;
		}
	}

	SharedCollision
	ShareCollision(std::span<const core::Vector3> points, std::span<const uint32_t> indices, bool wantsHull) {
		Table &table = Shared();
		const uint64_t key = KeyOf(points, indices);
		SharedCollision shape;
		{
			std::vector<SharedCollision> alike;
			{
				const std::lock_guard lock(table.Guard);
				const auto [first, last] = table.Held.equal_range(key);
				for (auto at = first; at != last; ++at)
					alike.push_back(at->second);
			}
			// Outside the lock: a large mesh is megabytes to compare.
			const auto found = std::ranges::find_if(alike, [&](const SharedCollision &held) {
				return IsOf(*held.Mesh, points, indices);
			});
			if (found != alike.end()) shape = std::move(*found);
		}
		if (shape.Mesh != nullptr && (!wantsHull || shape.Hull != nullptr)) {
			core::Metrics::Count("content.collision.shared", 1);
			if (!wantsHull) shape.Hull = nullptr;
			return shape;
		}

		// Two worlds that miss together both build it, to the same bytes.
		if (shape.Mesh == nullptr)
			shape.Mesh =
				std::make_shared<collision::TriangleMesh>(collision::BuildTriangleMesh(points, indices));
		if (wantsHull)
			shape.Hull = std::make_shared<collision::ConvexHull>(collision::BuildConvexHull(points));
		if (!IsOf(*shape.Mesh, points, indices)) return shape;

		const std::lock_guard lock(table.Guard);
		const auto [first, last] = table.Held.equal_range(key);
		for (auto at = first; at != last; ++at) {
			if (at->second.Mesh != shape.Mesh && !IsOf(*at->second.Mesh, points, indices)) continue;
			shape.Mesh = at->second.Mesh;
			if (at->second.Hull == nullptr) at->second.Hull = shape.Hull;
			if (wantsHull) shape.Hull = at->second.Hull;
			return shape;
		}
		table.Held.emplace(key, shape);
		return shape;
	}

	void TidySharedCollision() {
		constexpr uint32_t CALLS = 64;
		Table &table = Shared();
		// Freed after the lock.
		std::vector<SharedCollision> gone;
		const std::lock_guard lock(table.Guard);
		if (++table.Untidy < CALLS && table.Held.size() < table.Limit) return;
		table.Untidy = 0;
		// Nobody can take a shape while this holds the lock, so one that only the table
		// has stays that way.
		std::erase_if(table.Held, [&gone](auto &entry) {
			SharedCollision &held = entry.second;
			if (held.Hull != nullptr && held.Hull.use_count() == 1)
				gone.push_back({nullptr, std::move(held.Hull)});
			if (held.Mesh.use_count() != 1) return false;
			gone.push_back(std::move(held));
			return true;
		});
		table.Limit = std::max<size_t>(64, 2 * table.Held.size());
	}
}
