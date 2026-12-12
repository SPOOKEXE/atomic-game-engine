// See `PartColliders.hpp`.

#include "PartColliders.hpp"

#include "DeformColliders.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>

#include <algorithm>
#include <cmath>

namespace engine::deform::detail {

	namespace {
		// How far from the particles a part's frame is remembered: as far as a
		// collider may move in a step and still be swept (Settings::SweepLimit).
		constexpr float PART_SWEEP_REACH = 20.0f;
	}

	void CollectPartColliders(
		ecs::Store &store,
		std::span<const Vector3> positions,
		float margin,
		ecs::Entity skip,
		std::map<uint64_t, CFrame> &last,
		std::vector<Collider> &out,
		float dt
	) {
		out.clear();
		std::map<uint64_t, CFrame> seen;
		if (positions.empty()) {
			last.clear();
			return;
		}
		Vector3 low = positions[0], high = low;
		for (const Vector3 &p : positions) {
			low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
			high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
		}
		low = low - Vector3(margin, margin, margin);
		high = high + Vector3(margin, margin, margin);
		store.Query<const scene::Transform, const scene::Collider, const scene::Bounds>().Each(
			[&](ecs::Entity entity,
				const scene::Transform &transform,
				const scene::Collider &collider,
				const scene::Bounds &bounds) {
				if (collider.Trigger || entity == skip) return;
				const Vector3 &c = transform.Frame.Position;
				const float r = std::sqrt(bounds.HalfExtent.MagnitudeSquared());
				const auto was = last.find(entity.Id);
				const bool wasNear = was != last.end();
				// Tested over the box of where it was and where it is.
				Vector3 lo = c, hi = c;
				if (wasNear) {
					const Vector3 &p = was->second.Position;
					lo = Vector3(std::min(lo.X, p.X), std::min(lo.Y, p.Y), std::min(lo.Z, p.Z));
					hi = Vector3(std::max(hi.X, p.X), std::max(hi.Y, p.Y), std::max(hi.Z, p.Z));
				}
				const float memory = r + PART_SWEEP_REACH;
				if (!(c.X + memory < low.X || c.X - memory > high.X || c.Y + memory < low.Y ||
					  c.Y - memory > high.Y || c.Z + memory < low.Z || c.Z - memory > high.Z))
					seen[entity.Id] = transform.Frame;
				if (hi.X + r < low.X || lo.X - r > high.X || hi.Y + r < low.Y || lo.Y - r > high.Y ||
					hi.Z + r < low.Z || lo.Z - r > high.Z)
					return;
				Collider shape;
				shape.Frame = transform.Frame;
				if (wasNear && !SameFrame(was->second, transform.Frame) &&
					!Jumped(store, entity, was->second, transform.Frame, dt))
					shape.From = was->second;
				switch (collider.Shape) {
				case scene::ShapeKind::Sphere:
					shape.Shape = ColliderShape::Sphere;
					shape.Size = Vector3(collider.Extent.X, 0, 0);
					break;
				case scene::ShapeKind::Cylinder:
					// A capsule as wide as the cylinder, its caps inside the ends.
					shape.Shape = ColliderShape::Capsule;
					shape.Size =
						Vector3(collider.Extent.X, std::max(0.0f, collider.Extent.Y - collider.Extent.X), 0);
					break;
				default:
					shape.Shape = ColliderShape::Box;
					shape.Size = collider.Extent;
					break;
				}
				out.push_back(shape);
			}
		);
		last = std::move(seen);
	}

	bool Jumped(const ecs::Store &store, ecs::Entity part, const CFrame &from, const CFrame &to, float dt) {
		const scene::RigidBody *body = store.Get<scene::RigidBody>(part);
		if (body == nullptr || body->Kind != scene::BodyKind::Dynamic || !store.Has<scene::Simulated>(part))
			return false;
		const float carried = std::sqrt(physics::LinearVelocity(store, part).MagnitudeSquared()) * dt;
		const Vector3 moved = to.Position - from.Position;
		return std::sqrt(moved.MagnitudeSquared()) > std::max(0.5f, carried * 3.0f);
	}
}
