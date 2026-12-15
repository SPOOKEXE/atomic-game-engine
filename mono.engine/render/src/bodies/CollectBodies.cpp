#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/SurfaceTable.hpp>
#include <engine/scene/environment/Gravity.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>

namespace engine::render {
	void CollectGpuBodyFields(ecs::Store &store, std::vector<GpuBodyFieldView> &fields) {
		store.Observe<scene::GpuBodyField>();
		// Two stores count their writes alike, and a world can be made again under
		// its old name.
		// Never zero, which the renderer reads as "always new".
		const uint64_t mixed =
			scene::MixSignature(store.Identity(), store.ComponentChangeVersion<scene::GpuBodyField>());
		const uint64_t revision = mixed != 0 ? mixed : 1;
		const scene::Gravity *const held = store.Resource<scene::Gravity>();
		const core::Vector3 gravity = (held != nullptr ? *held : scene::Gravity{}).Acceleration;
		size_t count = 0;
		store.Query<const scene::GpuBodyField, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity instance, const scene::GpuBodyField &field, const scene::Transform &transform) {
				if (!field.Enabled) return;
				if (count >= MAXIMUM_GPU_BODY_FIELDS) {
					static std::atomic<bool> warned{false};
					if (!warned.exchange(true))
						ENGINE_WARN(
							"device bodies: a world has more than {} fields; the rest are not drawn",
							MAXIMUM_GPU_BODY_FIELDS
						);
					return;
				}
				if (count == fields.size()) fields.emplace_back();
				GpuBodyFieldView &view = fields[count++];
				if (view.Source != instance || view.DefinitionRevision != revision) view.Field = field;
				view.Source = instance;
				view.DefinitionRevision = revision;
				view.Frame = transform.Frame;
				view.Gravity = gravity;
			}
		);
		fields.resize(count);
	}

	namespace {
		// The world box round a box placed at `frame`.
		core::AABB PlacedBox(const core::CFrame &frame, const core::AABB &local) {
			const core::Vector3 centre = (local.Minimum + local.Maximum) * 0.5f;
			const core::Vector3 half = (local.Maximum - local.Minimum) * 0.5f;
			const core::Vector3 x = frame.VectorToWorldSpace(core::Vector3::XAxis),
								y = frame.VectorToWorldSpace(core::Vector3::YAxis),
								z = frame.VectorToWorldSpace(core::Vector3::ZAxis);
			const core::Vector3 reach{
				std::abs(x.X) * half.X + std::abs(y.X) * half.Y + std::abs(z.X) * half.Z,
				std::abs(x.Y) * half.X + std::abs(y.Y) * half.Y + std::abs(z.Y) * half.Z,
				std::abs(x.Z) * half.X + std::abs(y.Z) * half.Y + std::abs(z.Z) * half.Z,
			};
			const core::Vector3 at = frame.PointToWorldSpace(centre);
			return core::AABB(at - reach, at + reach);
		}

		bool Meets(const core::AABB &a, const core::AABB &b) {
			return a.Minimum.X <= b.Maximum.X && b.Minimum.X <= a.Maximum.X && a.Minimum.Y <= b.Maximum.Y &&
				   b.Minimum.Y <= a.Maximum.Y && a.Minimum.Z <= b.Maximum.Z && b.Minimum.Z <= a.Maximum.Z;
		}

		bool SameFrame(const core::CFrame &a, const core::CFrame &b) {
			return std::memcmp(&a, &b, sizeof(a)) == 0;
		}

		bool SameObstacle(const GpuBodyObstacle &a, const GpuBodyObstacle &b) {
			return a.Source == b.Source && a.Part == b.Part && a.Shape == b.Shape &&
				   SameFrame(a.Frame, b.Frame) && a.Extent == b.Extent && a.Linear == b.Linear &&
				   a.Angular == b.Angular && a.Friction == b.Friction && a.Restitution == b.Restitution &&
				   a.Layer == b.Layer && a.Geometry == b.Geometry;
		}

		bool Before(const GpuBodyObstacle &a, const GpuBodyObstacle &b) {
			return a.Source.Id != b.Source.Id ? a.Source.Id < b.Source.Id : a.Part < b.Part;
		}

		// A baked shape's corners, copied once and shared while the table holds
		// the same shape. `held` is what the last collection kept, `kept` what
		// this one does.
		template <class Make>
		std::shared_ptr<const GpuBodyGeometry> GeometryOf(
			const std::vector<GpuBodyObstacles::Held> &held,
			std::vector<GpuBodyObstacles::Held> &kept,
			const void *shape,
			size_t size,
			const Make &make
		) {
			const std::array<const std::vector<GpuBodyObstacles::Held> *, 2> lists{&kept, &held};
			for (const auto *list : lists)
				for (const GpuBodyObstacles::Held &entry : *list)
					if (entry.Shape == shape && entry.Size == size) {
						if (list == &held) kept.push_back(entry);
						return entry.Geometry;
					}
			auto made = std::make_shared<GpuBodyGeometry>();
			make(*made);
			kept.push_back({shape, size, made});
			return made;
		}

		// How far and how fast a placed thing turned from `before` to `after`.
		core::Vector3 TurnRate(const core::CFrame &before, const core::CFrame &after, float seconds) {
			glm::quat turn = after.Rotation() * glm::conjugate(before.Rotation());
			if (turn.w < 0.0f) turn = -turn;
			const float angle = 2.0f * std::acos(std::clamp(turn.w, -1.0f, 1.0f));
			const float sine = std::sqrt(std::max(1.0f - turn.w * turn.w, 0.0f));
			if (sine < 1e-6f) return {};
			return core::Vector3{turn.x, turn.y, turn.z} * (angle / sine / seconds);
		}
	}

	void CollectGpuBodyObstacles(
		ecs::Store &store, std::span<const GpuBodyFieldView> fields, GpuBodyObstacles &obstacles
	) {
		// Each field's box, a metre wider, in the world.
		std::vector<core::AABB> regions;
		uint64_t signature = 0;
		for (const GpuBodyFieldView &view : fields) {
			if (!view.Field.CollideWithWorld) continue;
			const core::Vector3 half = view.Field.HalfExtent + core::Vector3{1.0f, 1.0f, 1.0f};
			regions.push_back(PlacedBox(view.Frame, core::AABB(-half, half)));
			signature = scene::MixSignature(signature, view.Source.Id);
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(regions.back().Minimum.X));
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(regions.back().Maximum.Y));
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(regions.back().Minimum.Z));
		}
		if (regions.empty()) {
			if (!obstacles.Rows.empty() || !obstacles.Shapes.empty()) {
				obstacles.Rows.clear();
				obstacles.Shapes.clear();
				++obstacles.Revision;
			}
			obstacles.Regions = 0;
			return;
		}
		const ecs::WorldTime time = store.Time();
		const uint64_t changes = store.ChangeVersion();
		if (time.Tick == obstacles.Tick && changes == obstacles.Changes && signature == obstacles.Regions)
			return;

		const scene::CollisionShapes *const baked = scene::CollisionShapesOf(store);
		const scene::SurfaceTable *const surfaces = store.Resource<scene::SurfaceTable>();
		std::vector<GpuBodyObstacles::Held> kept;
		std::vector<GpuBodyObstacle> rows;
		rows.reserve(obstacles.Rows.size());
		uint32_t refused = 0;
		const auto add = [&](GpuBodyObstacle &&row) {
			if (rows.size() >= MAXIMUM_GPU_BODY_OBSTACLES) {
				++refused;
				return;
			}
			rows.push_back(std::move(row));
		};
		store.Query<const scene::Collider, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity entity, const scene::Collider &collider, const scene::Transform &transform) {
				if (collider.Trigger) return;
				const core::CFrame &frame = transform.Frame;
				const collision::ConvexHull *hull = nullptr;
				const collision::TriangleMesh *mesh = nullptr;
				const collision::CompoundHull *compound = nullptr;
				if (baked != nullptr) {
					if (collider.Shape == scene::ShapeKind::Hull) hull = baked->FindHull(collider.Geometry);
					if (collider.Shape == scene::ShapeKind::Mesh) mesh = baked->FindMesh(collider.Geometry);
					if (collider.Shape == scene::ShapeKind::Compound)
						compound = baked->FindCompound(collider.Geometry);
				}
				core::AABB local;
				if (hull != nullptr && hull->Solid())
					local = hull->Bounds;
				else if (mesh != nullptr && mesh->TriangleCount() > 0)
					local = mesh->Bounds;
				else if (compound != nullptr && compound->Solid())
					local = compound->Bounds;
				else {
					// What nothing has baked collides as its extent, as physics has it.
					hull = nullptr;
					mesh = nullptr;
					compound = nullptr;
					const scene::ShapeKind kind = collider.Shape == scene::ShapeKind::Sphere ||
														  collider.Shape == scene::ShapeKind::Cylinder ||
														  collider.Shape == scene::ShapeKind::Capsule
													  ? collider.Shape
													  : scene::ShapeKind::Box;
					const core::Vector3 half = physics::ShapeHalfExtent(kind, collider.Extent);
					local = core::AABB(-half, half);
				}
				const core::AABB box = PlacedBox(frame, local);
				if (std::none_of(regions.begin(), regions.end(), [&](const core::AABB &region) {
						return Meets(region, box);
					}))
					return;

				GpuBodyObstacle row;
				row.Source = entity;
				row.Frame = frame;
				row.Extent = collider.Extent;
				row.Layer = collider.Layer.Bits;
				scene::SurfaceProperties surface;
				if (const auto *named = store.Get<scene::Surface>(entity);
					named != nullptr && surfaces != nullptr)
					if (const scene::SurfaceProperties *found = surfaces->Find(named->Material))
						surface = *found;
				row.Friction = surface.Friction;
				row.Restitution = surface.Restitution;
				if (const auto *own = store.Get<scene::PhysicsProperties>(entity);
					own != nullptr && own->Custom) {
					row.Friction = own->Friction;
					row.Restitution = own->Elasticity;
				}
				if (const auto *motion = store.Get<scene::Motion>(entity)) {
					row.Linear = motion->Linear;
					row.Angular = motion->Angular;
				}
				if (mesh != nullptr) {
					row.Shape = scene::ShapeKind::Mesh;
					row.Geometry = GeometryOf(
						obstacles.Shapes, kept, mesh, mesh->Indices.size(), [&](GpuBodyGeometry &made) {
							made.Points = mesh->Vertices;
							made.Indices = mesh->Indices;
						}
					);
					add(std::move(row));
				} else if (hull != nullptr) {
					row.Shape = scene::ShapeKind::Hull;
					row.Geometry = GeometryOf(
						obstacles.Shapes, kept, hull, hull->Points.size(), [&](GpuBodyGeometry &made) {
							made.Points = hull->Points;
						}
					);
					add(std::move(row));
				} else if (compound != nullptr) {
					for (size_t part = 0; part < compound->Hulls.size(); ++part) {
						const collision::ConvexHull &piece = compound->Hulls[part];
						GpuBodyObstacle one = row;
						one.Part = uint32_t(part);
						one.Shape = scene::ShapeKind::Hull;
						one.Geometry = GeometryOf(
							obstacles.Shapes, kept, &piece, piece.Points.size(), [&](GpuBodyGeometry &made) {
								made.Points = piece.Points;
							}
						);
						add(std::move(one));
					}
				} else {
					row.Shape = collider.Shape == scene::ShapeKind::Sphere ||
										collider.Shape == scene::ShapeKind::Cylinder ||
										collider.Shape == scene::ShapeKind::Capsule
									? collider.Shape
									: scene::ShapeKind::Box;
					add(std::move(row));
				}
			}
		);
		std::sort(rows.begin(), rows.end(), Before);

		// An anchored part moved by a script moves as fast as it went between
		// the ticks the two collections saw.
		const uint64_t ticks = time.Tick - obstacles.Tick;
		const bool next = obstacles.Tick != ~0ull && time.Tick > obstacles.Tick && ticks <= 8;
		bool changed = rows.size() != obstacles.Rows.size();
		auto before = obstacles.Rows.begin();
		for (GpuBodyObstacle &row : rows) {
			while (before != obstacles.Rows.end() && Before(*before, row))
				++before;
			const bool found = before != obstacles.Rows.end() && !Before(row, *before);
			if (found && !store.Has<scene::Motion>(row.Source)) {
				if (time.Tick == obstacles.Tick) {
					// The same tick seen again: an edit, or nothing.
					row.Linear = SameFrame(row.Frame, before->Frame) ? before->Linear : core::Vector3{};
					row.Angular = SameFrame(row.Frame, before->Frame) ? before->Angular : core::Vector3{};
				} else if (next && !SameFrame(row.Frame, before->Frame)) {
					const float seconds = float(ticks) * time.Delta;
					row.Linear = (row.Frame.Position - before->Frame.Position) / seconds;
					row.Angular = TurnRate(before->Frame, row.Frame, seconds);
				}
			}
			changed = changed || !found || !SameObstacle(row, *before);
		}
		obstacles.Rows = std::move(rows);
		obstacles.Shapes = std::move(kept);
		obstacles.Refused = refused;
		obstacles.Tick = time.Tick;
		obstacles.Changes = changes;
		obstacles.Regions = signature;
		if (changed) ++obstacles.Revision;
	}
}
