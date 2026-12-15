#pragma once

// The colliders and device bodies of one moment as a physics world, so the
// engine's own queries can be asked what the device was.

#include "bodies/BodyShapes.hpp"

#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>

#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::render::test {
	struct BodyTwin {
		ecs::Store Store{"body-twin"};
		// Who stands for which body, by slot, and for which obstacle's source.
		std::map<uint64_t, uint32_t> Bodies;
		std::map<uint64_t, ecs::Entity> Colliders;

		BodyTwin(
			const GpuBodyFieldView &view,
			std::span<const GpuBodyPose> poses,
			std::span<const GpuBodyObstacle> obstacles
		) {
			physics::PreparePhysicsWorld(Store, 2.0f);
			scene::CollisionShapes shapes;
			std::vector<std::pair<ecs::Entity, scene::Collider>> placed;
			const auto place = [&](const core::CFrame &frame, const scene::Collider &collider) {
				const ecs::Entity made = Store.Create();
				Store.Set(made, scene::Transform{frame});
				Store.Set(made, collider);
				return made;
			};
			for (const GpuBodyObstacle &row : obstacles) {
				scene::Collider collider;
				collider.Shape = row.Shape;
				collider.Extent = row.Extent;
				if (row.Geometry != nullptr) {
					collider.Geometry = core::Name("twin.obstacle." + std::to_string(row.Source.Id));
					if (row.Shape == scene::ShapeKind::Hull)
						shapes.SetHull(collider.Geometry, collision::BuildConvexHull(row.Geometry->Points));
					else
						shapes.SetMesh(
							collider.Geometry,
							collision::BuildTriangleMesh(row.Geometry->Points, row.Geometry->Indices)
						);
				}
				Colliders[place(row.Frame, collider).Id] = row.Source;
			}
			std::map<std::pair<uint8_t, float>, core::Name> hulls;
			for (const GpuBodyPose &pose : poses) {
				const scene::GpuBodyShape &shape = view.Field.Shapes[pose.Shape];
				const BodyShapeRow row = BodyShapeRowOf(shape);
				scene::Collider collider;
				if (shape.Kind == scene::GpuBodyShapeKind::Sphere ||
					shape.Kind == scene::GpuBodyShapeKind::Capsule) {
					collider.Shape = shape.Kind == scene::GpuBodyShapeKind::Sphere
										 ? scene::ShapeKind::Sphere
										 : scene::ShapeKind::Capsule;
					collider.Extent = {
						row.Size.x * pose.Scale, row.Size.y * pose.Scale, row.Size.x * pose.Scale
					};
				} else {
					// In the body's own axes, which are its principal ones.
					core::Name &name = hulls[{pose.Shape, pose.Scale}];
					std::vector<core::Vector3> points;
					for (uint32_t at = 0; at < row.PointCount; ++at)
						points.push_back(
							core::Vector3{row.Points[at].x, row.Points[at].y, row.Points[at].z} * pose.Scale
						);
					for (const core::Vector3 &point : points)
						collider.Extent = collider.Extent.Max(point.Abs());
					if (!name.IsValid()) {
						name = core::Name("twin.body." + std::to_string(hulls.size()));
						shapes.SetHull(name, collision::BuildConvexHull(points));
					}
					collider.Shape = scene::ShapeKind::Hull;
					collider.Geometry = name;
				}
				Bodies[place(view.Frame * pose.Frame, collider).Id] = pose.Slot;
			}
			Store.SetResource(std::move(shapes));
			physics::SyncBroadphase(Store);
		}
	};
}
