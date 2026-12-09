// See `DeformColliders.hpp`.

#include "DeformColliders.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/DeformCollider.hpp>

namespace engine::deform::detail {

	bool SameFrame(const CFrame &a, const CFrame &b) {
		return a.Position == b.Position && a.QuaternionX == b.QuaternionX && a.QuaternionY == b.QuaternionY &&
			   a.QuaternionZ == b.QuaternionZ && a.QuaternionW == b.QuaternionW;
	}

	void AppendDeformColliders(
		const ecs::Store &store,
		ecs::Entity owner,
		core::Name group,
		std::map<uint64_t, CFrame> &last,
		std::vector<Collider> &out
	) {
		std::map<uint64_t, CFrame> seen;
		for (const scene::DeformColliderPlacement &placed : scene::DeformCollidersOf(store, owner, group)) {
			const scene::DeformCollider &row = placed.Row;
			Collider shape;
			shape.Frame = placed.Frame;
			switch (row.Shape) {
			case scene::DeformColliderShape::Sphere:
				shape.Shape = ColliderShape::Sphere;
				shape.Size = Vector3(row.Radius, 0, 0);
				break;
			case scene::DeformColliderShape::Capsule:
				shape.Shape = ColliderShape::Capsule;
				shape.Size = Vector3(row.Radius, row.Length * 0.5f, 0);
				break;
			case scene::DeformColliderShape::Box:
				shape.Shape = ColliderShape::Box;
				shape.Size = row.Size * 0.5f;
				break;
			case scene::DeformColliderShape::Plane:
				shape.Shape = ColliderShape::Plane;
				break;
			}
			const auto was = last.find(placed.Entity.Id);
			if (was != last.end() && !SameFrame(was->second, placed.Frame)) shape.From = was->second;
			seen[placed.Entity.Id] = placed.Frame;
			out.push_back(shape);
		}
		last = std::move(seen);
	}
}
