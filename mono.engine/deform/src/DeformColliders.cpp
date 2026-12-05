// See `DeformColliders.hpp`.

#include "DeformColliders.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/DeformCollider.hpp>

#include <algorithm>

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
		if (!group.IsValid()) {
			last.clear();
			return;
		}
		const ecs::Entity model = scene::DeformModelOf(store, owner);
		std::map<uint64_t, CFrame> seen;
		std::vector<std::pair<ecs::Entity, scene::DeformCollider>> found;
		const_cast<ecs::Store &>(store).Query<const scene::DeformCollider>().Each(
			[&](ecs::Entity e, const scene::DeformCollider &row) {
				if (row.Enabled && row.Group == group) found.push_back({e, row});
			}
		);
		std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
			return a.first.Id < b.first.Id;
		});
		for (const auto &[entity, row] : found) {
			if (scene::DeformModelOf(store, entity) != model) continue;
			const std::optional<CFrame> frame = scene::DeformColliderFrame(store, entity);
			if (!frame) continue;
			Collider shape;
			shape.Frame = *frame;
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
			const auto was = last.find(entity.Id);
			if (was != last.end() && !SameFrame(was->second, *frame)) shape.From = was->second;
			seen[entity.Id] = *frame;
			out.push_back(shape);
		}
		last = std::move(seen);
	}
}
