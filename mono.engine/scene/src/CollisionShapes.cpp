#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <deque>
#include <utility>

namespace engine::scene {

	namespace {
		uint64_t ElementsOf(const collision::ConvexHull &hull) {
			return hull.Points.size() + hull.Faces.size() + hull.Loops.size();
		}

		uint64_t ElementsOf(const collision::TriangleMesh &mesh) {
			return mesh.Vertices.size() + mesh.Indices.size() + mesh.TriangleBounds.size() +
				   mesh.Hierarchy.size() + mesh.HierarchyTriangles.size();
		}

		uint64_t ElementsOf(const collision::CompoundHull &compound) {
			uint64_t total = 0;
			for (const collision::ConvexHull &hull : compound.Hulls)
				total += ElementsOf(hull);
			return total;
		}
	}

	template <class Row, class Shape>
	void CollisionShapes::Put(std::deque<Row> &rows, uint32_t Places::*kind, core::Name name, Shape shape) {
		const uint64_t edition = Note(name);
		Elements += ElementsOf(shape);
		uint32_t &place = Index[name].*kind;
		if (place == Places::NOWHERE) {
			place = static_cast<uint32_t>(rows.size());
			rows.push_back(Row{name, std::move(shape), edition});
			Elements++;
			return;
		}
		Row &row = rows[place];
		Elements -= ElementsOf(row.Shape);
		row.Shape = std::move(shape);
		row.Edition = edition;
	}

	template <class Row>
	const Row *
	CollisionShapes::Look(const std::deque<Row> &rows, uint32_t Places::*kind, core::Name name) const {
		// An invalid name matches nothing, or a collider that never named a shape
		// would get whatever was registered without a name.
		if (!name.IsValid() || rows.empty()) return nullptr;
		const auto found = Index.find(name);
		if (found == Index.end() || found->second.*kind == Places::NOWHERE) return nullptr;
		return &rows[found->second.*kind];
	}

	template <class Row>
	void CollisionShapes::Drop(std::deque<Row> &rows, uint32_t Places::*kind, core::Name name) {
		const auto found = Index.find(name);
		if (found == Index.end() || found->second.*kind == Places::NOWHERE) return;
		const uint32_t place = std::exchange(found->second.*kind, Places::NOWHERE);
		Elements -= ElementsOf(rows[place].Shape) + 1;
		// The last row takes the gap: nothing depends on the order, and moving one row
		// beats moving the tail.
		if (place + 1 != rows.size()) {
			rows[place] = std::move(rows.back());
			Index[rows[place].Name].*kind = place;
		}
		rows.pop_back();
	}

	void CollisionShapes::SetHull(core::Name name, collision::ConvexHull shape) {
		Put(Hulls, &Places::Hull, name, std::move(shape));
	}

	void CollisionShapes::SetMesh(core::Name name, collision::TriangleMesh shape) {
		Put(Meshes, &Places::Mesh, name, std::move(shape));
		Drop(Compounds, &Places::Compound, name);
	}

	void CollisionShapes::SetCompound(core::Name name, collision::CompoundHull shape) {
		Put(Compounds, &Places::Compound, name, std::move(shape));
	}

	const CollisionShapes::HullRow *CollisionShapes::HullRowOf(core::Name name) const {
		return Look(Hulls, &Places::Hull, name);
	}

	const CollisionShapes::MeshRow *CollisionShapes::MeshRowOf(core::Name name) const {
		return Look(Meshes, &Places::Mesh, name);
	}

	const CollisionShapes::CompoundRow *CollisionShapes::CompoundRowOf(core::Name name) const {
		return Look(Compounds, &Places::Compound, name);
	}

	const collision::ConvexHull *CollisionShapes::FindHull(core::Name name) const {
		const HullRow *row = HullRowOf(name);
		return row != nullptr ? &row->Shape : nullptr;
	}

	const collision::TriangleMesh *CollisionShapes::FindMesh(core::Name name) const {
		const MeshRow *row = MeshRowOf(name);
		return row != nullptr ? &row->Shape : nullptr;
	}

	const collision::CompoundHull *CollisionShapes::FindCompound(core::Name name) const {
		const CompoundRow *row = CompoundRowOf(name);
		return row != nullptr ? &row->Shape : nullptr;
	}

	void CollisionShapes::Forget(core::Name name) {
		if (!name.IsValid()) {
			return;
		}

		Drop(Hulls, &Places::Hull, name);
		Drop(Meshes, &Places::Mesh, name);
		Drop(Compounds, &Places::Compound, name);
		Index.erase(name);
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
