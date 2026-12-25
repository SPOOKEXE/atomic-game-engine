#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <deque>
#include <utility>

namespace engine::scene {

	namespace {
		// Replaces the row under `name`, or appends one.
		//
		// Written once as a template because the two tables differ only in what
		// they hold, and two copies of a replace-or-append are two places for a
		// duplicate row to creep in.
		template <class Row, class Shape>
		void Place(std::deque<Row> &rows, core::Name name, Shape shape, uint64_t edition) {
			for (Row &row : rows) {
				if (row.Name == name) {
					row.Shape = std::move(shape);
					row.Edition = edition;
					return;
				}
			}
			rows.push_back(Row{name, std::move(shape), edition});
		}

		template <class Row> const auto *Look(const std::deque<Row> &rows, core::Name name) {
			// **An invalid name matches nothing**, which is `SurfaceTable::Find`'s
			// first line and the same trap: a collider that never named a shape
			// would otherwise resolve to whatever was registered first without
			// one.
			if (!name.IsValid()) {
				return decltype(&rows.front().Shape){nullptr};
			}

			for (const Row &row : rows) {
				if (row.Name == name) {
					return &row.Shape;
				}
			}
			return decltype(&rows.front().Shape){nullptr};
		}

		template <class Row> void Drop(std::deque<Row> &rows, core::Name name) {
			for (size_t at = 0; at < rows.size(); at++) {
				if (rows[at].Name == name) {
					// Swapped with the last rather than erased in place. The
					// tables are searched linearly and nothing depends on their
					// order, so moving one row beats moving the tail - and a
					// streamer forgetting a chunk a tick is the case this
					// exists for.
					if (at + 1 != rows.size()) rows[at] = std::move(rows.back());
					rows.pop_back();
					return;
				}
			}
		}
	}

	void CollisionShapes::SetHull(core::Name name, collision::ConvexHull shape) {
		Place(Hulls, name, std::move(shape), Note(name));
	}

	void CollisionShapes::SetMesh(core::Name name, collision::TriangleMesh shape) {
		Place(Meshes, name, std::move(shape), Note(name));
		Drop(Compounds, name);
	}

	void CollisionShapes::SetCompound(core::Name name, collision::CompoundHull shape) {
		Place(Compounds, name, std::move(shape), Note(name));
	}

	const collision::ConvexHull *CollisionShapes::FindHull(core::Name name) const {
		if (Hulls.empty()) {
			return nullptr;
		}
		return Look(Hulls, name);
	}

	const collision::TriangleMesh *CollisionShapes::FindMesh(core::Name name) const {
		if (Meshes.empty()) {
			return nullptr;
		}
		return Look(Meshes, name);
	}

	const collision::CompoundHull *CollisionShapes::FindCompound(core::Name name) const {
		if (Compounds.empty()) {
			return nullptr;
		}
		return Look(Compounds, name);
	}

	void CollisionShapes::Forget(core::Name name) {
		if (!name.IsValid()) {
			return;
		}

		Drop(Hulls, name);
		Drop(Meshes, name);
		Drop(Compounds, name);
		(void)Note(name);
	}

	uint64_t CollisionShapes::NextEdition() {
		// One count for the process, so a table put in the place of another is told
		// apart from it.
		static std::atomic<uint64_t> last{0};
		return last.fetch_add(1, std::memory_order_relaxed) + 1;
	}

	uint64_t CollisionShapes::Note(core::Name name) {
		constexpr size_t MOST = 4096;
		if (Changes.size() >= MOST) {
			ChangesFrom = Changes[MOST / 2 - 1].Edition;
			Changes.erase(Changes.begin(), Changes.begin() + MOST / 2);
		}
		Changes.push_back(Change{name, NextEdition()});
		return Changes.back().Edition;
	}

	bool CollisionShapes::ChangedSince(uint64_t seen, std::vector<core::Name> &names) const {
		if (seen == Edition()) return true;
		auto from = Changes.begin();
		if (seen != ChangesFrom) {
			from = std::ranges::lower_bound(Changes, seen, {}, &Change::Edition);
			if (from == Changes.end() || from->Edition != seen) return false;
			++from;
		}
		for (; from != Changes.end(); ++from)
			names.push_back(from->Name);
		return true;
	}

	void BakeCollisionShapes(
		CollisionShapes &into,
		core::Name name,
		std::span<const core::Vector3> points,
		std::span<const uint32_t> indices
	) {
		if (!name.IsValid() || points.empty()) {
			return;
		}

		into.SetHull(name, collision::BuildConvexHull(points));
		into.SetMesh(name, collision::BuildTriangleMesh(points, indices));
	}

	const CollisionShapes *CollisionShapesOf(const ecs::Store &store) {
		return store.Resource<CollisionShapes>();
	}
}
