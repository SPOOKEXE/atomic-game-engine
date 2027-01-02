// Where a part's drawn triangles are, for painting and scattering on them.
//
// The drawn mesh and not the collider: a wedge collides as a box, and paint
// belongs where it can be seen. A mesh is placed as the renderer places it, its
// own box fitted to the part's size.

#include "SurfaceMaskGrid.hpp"

#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/MeshFit.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace engine::scene {
	namespace detail {
		namespace {
			// The cube a part without a mesh is drawn as, one metre a side. Also
			// what stands for a built-in shape in a world nobody gave shapes.
			const collision::TriangleMesh &UnitCube() {
				static const collision::TriangleMesh CUBE = [] {
					std::array<core::Vector3, 8> corners;
					for (size_t corner = 0; corner < corners.size(); corner++)
						corners[corner] = {
							(corner & 1) != 0 ? 0.5f : -0.5f,
							(corner & 2) != 0 ? 0.5f : -0.5f,
							(corner & 4) != 0 ? 0.5f : -0.5f
						};
					constexpr std::array<uint32_t, 36> INDICES{
						0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5, 0, 1, 5, 0, 5, 4,
						2, 6, 7, 2, 7, 3, 0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6,
					};
					return collision::BuildTriangleMesh(corners, INDICES);
				}();
				return CUBE;
			}

			core::AABB BoxAround(const core::math::Triangle &triangle) {
				core::AABB box{triangle.A, triangle.A};
				box = box.Union({triangle.B, triangle.B});
				return box.Union({triangle.C, triangle.C});
			}
		}

		size_t PlacedSurface::TriangleCount() const {
			return Shape != nullptr ? Shape->TriangleCount() : Mesh->Indices.size() / 3;
		}

		core::math::Triangle PlacedSurface::TriangleAt(size_t triangle) const {
			core::math::Triangle corners;
			if (Shape != nullptr) {
				corners = Shape->TriangleAt(triangle);
			} else {
				const std::vector<core::Vector3> &positions = Mesh->Positions;
				const auto corner = [&](size_t at) {
					const uint32_t index = Mesh->Indices[triangle * 3 + at];
					return index < positions.size() ? positions[index] : core::Vector3{};
				};
				corners = {corner(0), corner(1), corner(2)};
			}
			corners.A = (corners.A - Centre) * Stretch;
			corners.B = (corners.B - Centre) * Stretch;
			corners.C = (corners.C - Centre) * Stretch;
			return corners;
		}

		core::AABB PlacedSurface::WorldBounds() const {
			return core::OrientedBoxBounds(Frame, Size * 0.5f);
		}

		void PlacedSurface::TrianglesIn(const core::AABB &local, std::vector<uint32_t> &out) const {
			out.clear();
			if (Shape != nullptr) {
				const core::AABB box{local.Minimum / Stretch + Centre, local.Maximum / Stretch + Centre};
				collision::CollectOverlaps(*Shape, box, out);
				return;
			}
			for (size_t triangle = 0; triangle < TriangleCount(); triangle++)
				if (BoxAround(TriangleAt(triangle)).Overlaps(local))
					out.push_back(static_cast<uint32_t>(triangle));
		}

		void PlacedSurface::IndexTriangles() {
			if (Shape != nullptr) return;
			Built = std::make_shared<const collision::TriangleMesh>(
				collision::BuildTriangleMesh(Mesh->Positions, Mesh->Indices)
			);
			Shape = Built.get();
		}

		std::optional<PlacedSurface> PlaceSurface(const ecs::Store &store, ecs::Entity surface) {
			const Transform *transform = store.Get<Transform>(surface);
			const Bounds *bounds = store.Get<Bounds>(surface);
			const Visual *visual = store.Get<Visual>(surface);
			if (transform == nullptr || bounds == nullptr || visual == nullptr) return std::nullopt;

			PlacedSurface placed;
			placed.Surface = surface;
			placed.Holder = MaskHolderOf(store, surface);
			placed.Frame = transform->Frame;
			placed.Size = {
				std::max(bounds->HalfExtent.X * 2.0f, THINNEST_SIDE),
				std::max(bounds->HalfExtent.Y * 2.0f, THINNEST_SIDE),
				std::max(bounds->HalfExtent.Z * 2.0f, THINNEST_SIDE)
			};

			core::AABB box;
			uint64_t instance = 0;
			if (visual->Mesh.IsValid()) {
				// A mesh a script made is measured from its own arrays, because its
				// baked shape leaves out the vertices no triangle uses.
				const EditableMesh *mesh = nullptr;
				if (EditableMeshInstanceOf(visual->Mesh, instance) && store.Alive(ecs::Entity{instance}))
					mesh = store.Get<EditableMesh>(ecs::Entity{instance});
				if (mesh != nullptr) {
					if (mesh->Positions.empty() || mesh->Indices.size() < 3) return std::nullopt;
					box = DrawnBoxOf(*mesh, store.Get<EditableMeshFit>(ecs::Entity{instance}));
				}
				const CollisionShapes *shapes = CollisionShapesOf(store);
				placed.Shape = shapes != nullptr ? shapes->FindMesh(visual->Mesh) : nullptr;
				// A mesh too large for one collider is baked empty, and one edited
				// this tick is baked at the next step.
				const EditableMeshCollision *ledger = store.Resource<EditableMeshCollision>();
				const bool current = mesh == nullptr || [&] {
					if (ledger == nullptr) return false;
					const auto row = std::ranges::lower_bound(
						ledger->Rows, instance, {}, &EditableMeshCollision::Baked::Instance
					);
					return row != ledger->Rows.end() && row->Instance == instance &&
						   row->Revision == mesh->Revision;
				}();
				if (placed.Shape != nullptr && (placed.Shape->Indices.empty() || !current))
					placed.Shape = nullptr;
				if (placed.Shape != nullptr && mesh == nullptr) box = placed.Shape->Bounds;
				if (placed.Shape == nullptr) placed.Mesh = mesh;
			}
			if (placed.Shape == nullptr && placed.Mesh == nullptr) {
				placed.Shape = &UnitCube();
				box = placed.Shape->Bounds;
			}

			const MeshFit fit = FitMesh(box, placed.Size);
			placed.Centre = fit.Centre;
			placed.Stretch = fit.Stretch;
			return placed;
		}

		void SurfacesOf(const ecs::Store &store, ecs::Entity holder, std::vector<ecs::Entity> &out) {
			out.clear();
			if (store.Get<Terrain>(holder) == nullptr) {
				out.push_back(holder);
				return;
			}
			// The walk hands out const rows only.
			const_cast<ecs::Store &>(store).Each<const TerrainChunk>(
				[&](ecs::Entity chunk, const TerrainChunk &) { out.push_back(chunk); }
			);
			std::ranges::sort(out, {}, &ecs::Entity::Id);
		}

		MaskSpace SpaceOf(const ecs::Store &store, const PlacedSurface &surface, const SurfaceMasks &masks) {
			MaskSpace space;
			space.Cell = masks.CellSize;
			if (surface.Holder != surface.Surface) {
				const world::WorldPoint zero = world::WorldPointOf(store, core::Vector3{});
				space.World = true;
				space.Frame = surface.Frame;
				space.Origin = {zero.X, zero.Y, zero.Z};
				return space;
			}
			space.Scale = PaintedSizeFor(masks.PaintedSize) / surface.Size;
			return space;
		}

		core::AABB LocalBox(const core::CFrame &frame, const core::AABB &world) {
			const core::CFrame turned = frame.Inverse();
			return core::OrientedBoxBounds(
				core::CFrame(turned.PointToWorldSpace(world.Centre()), turned.Rotation()), world.Size() * 0.5f
			);
		}

		SurfaceLook LookOf(
			const ecs::Store &store,
			ecs::Entity surface,
			const SurfaceMasks &masks,
			const SurfaceMaskLayer &layer
		) {
			SurfaceLook look;
			if (const auto *transform = store.Get<Transform>(surface)) {
				const core::CFrame &frame = transform->Frame;
				look.Position = frame.Position;
				look.Turn = {frame.QuaternionX, frame.QuaternionY, frame.QuaternionZ, frame.QuaternionW};
			}
			if (const auto *bounds = store.Get<Bounds>(surface)) look.HalfExtent = bounds->HalfExtent;
			if (const auto *visual = store.Get<Visual>(surface)) look.Mesh = visual->Mesh;
			uint64_t instance = 0;
			const EditableMesh *own = nullptr;
			if (look.Mesh.IsValid() && EditableMeshInstanceOf(look.Mesh, instance) &&
				store.Alive(ecs::Entity{instance}))
				own = store.Get<EditableMesh>(ecs::Entity{instance});
			if (own != nullptr) {
				look.Edition = own->Revision;
				if (const auto *fit = store.Get<EditableMeshFit>(ecs::Entity{instance}))
					look.Fit = {fit->Minimum, fit->Maximum};
			} else if (const CollisionShapes *shapes = CollisionShapesOf(store);
					   shapes != nullptr && look.Mesh.IsValid()) {
				if (const CollisionShapes::MeshRow *row = shapes->MeshRowOf(look.Mesh))
					look.Edition = row->Edition;
			}
			look.Paint = layer.Revision;
			look.Cell = masks.CellSize;
			look.PaintedSize = masks.PaintedSize;
			return look;
		}

		bool InWorkspace(const ecs::Store &store, ecs::Entity instance) {
			const ecs::Entity workspace = WorkspaceOf(store);
			if (workspace == ecs::NULL_ENTITY) return true;
			for (ecs::Entity at = store.ParentOf(instance); at != ecs::NULL_ENTITY; at = store.ParentOf(at))
				if (at == workspace) return true;
			return false;
		}
	}

	bool CanWearMasks(const ecs::Store &store, ecs::Entity instance) {
		if (!store.Alive(instance)) return false;
		if (store.Get<Terrain>(instance) != nullptr) return true;
		return store.Get<TerrainChunk>(instance) == nullptr && store.Get<Transform>(instance) != nullptr &&
			   store.Get<Bounds>(instance) != nullptr && store.Get<Visual>(instance) != nullptr;
	}

	ecs::Entity MaskHolderOf(const ecs::Store &store, ecs::Entity surface) {
		if (store.Get<TerrainChunk>(surface) == nullptr) return surface;
		const ecs::Entity terrain = store.ParentOf(surface);
		return terrain != ecs::NULL_ENTITY && store.Get<Terrain>(terrain) != nullptr ? terrain : surface;
	}

	namespace {
		// A ray turned to run along one axis, for the test of Woop, Benthin and Wald.
		//
		// `core::math::raycast::TriangleLine` rounds each triangle on its own, so a
		// ray at the edge two of them share can miss both, and a brush in the
		// middle of a floor then points at nothing. Here a corner is turned the
		// same way for both and the shared edge gives opposite numbers, so one of
		// them is always met.
		struct TurnedRay {
			detail::GridPoint Origin{};
			size_t X = 0, Y = 1, Along = 2;
			double ShearX = 0.0, ShearY = 0.0, Scale = 1.0;

			explicit TurnedRay(const core::Ray &ray) : Origin{ray.Origin.X, ray.Origin.Y, ray.Origin.Z} {
				const detail::GridPoint way{ray.Direction.X, ray.Direction.Y, ray.Direction.Z};
				Along = std::abs(way[0]) > std::abs(way[1]) ? 0 : 1;
				if (std::abs(way[2]) > std::abs(way[Along])) Along = 2;
				X = (Along + 1) % 3;
				Y = (Along + 2) % 3;
				// Keeps the winding, so the outward side stays the positive one.
				if (way[Along] < 0.0) std::swap(X, Y);
				ShearX = way[X] / way[Along];
				ShearY = way[Y] / way[Along];
				Scale = 1.0 / way[Along];
			}

			// How far along the ray it goes in through a triangle's outward side.
			std::optional<double> Enter(const core::math::Triangle &triangle) const {
				struct Turned {
					double X, Y, Along;
				};
				const auto turn = [&](const core::Vector3 &corner) {
					const detail::GridPoint at{
						corner.X - Origin[0], corner.Y - Origin[1], corner.Z - Origin[2]
					};
					return Turned{at[X] - ShearX * at[Along], at[Y] - ShearY * at[Along], Scale * at[Along]};
				};
				const Turned a = turn(triangle.A), b = turn(triangle.B), c = turn(triangle.C);
				const double u = c.X * b.Y - c.Y * b.X;
				const double v = a.X * c.Y - a.Y * c.X;
				const double w = b.X * a.Y - b.Y * a.X;
				const double all = u + v + w;
				if (u < 0.0 || v < 0.0 || w < 0.0 || !(all > 0.0)) return std::nullopt;
				return (u * a.Along + v * b.Along + w * c.Along) / all;
			}
		};

		// The first outward triangle a ray meets on one part, nearer than `reach`.
		std::optional<SurfaceHit>
		MeetSurface(const detail::PlacedSurface &placed, const core::Ray &ray, float reach) {
			const core::Ray local{
				placed.Frame.PointToObjectSpace(ray.Origin), placed.Frame.VectorToObjectSpace(ray.Direction)
			};
			const core::Vector3 half = placed.Size * 0.5f;
			const auto window = core::math::raycast::BoxWindow(local, core::AABB{half * -1.0f, half}, reach);
			if (!window.Touched) return std::nullopt;

			// Triangles near the stretch of the ray inside the part's box. A little
			// more than that, because a flat side lies exactly where the ray enters.
			const core::Vector3 from = local.PointAt(window.Entry),
								to = local.PointAt(std::min(window.Exit, reach));
			std::vector<uint32_t> triangles;
			const float slack = (half.Magnitude() + local.Origin.Magnitude()) * 1e-5f;
			const core::Vector3 round{slack, slack, slack};
			const core::AABB stretch = core::AABB{from, from}.Union({to, to});
			placed.TrianglesIn({stretch.Minimum - round, stretch.Maximum + round}, triangles);
			const TurnedRay turned(local);
			SurfaceHit nearest;
			nearest.Distance = reach;
			bool met = false;
			for (const uint32_t triangle : triangles) {
				const core::math::Triangle corners = placed.TriangleAt(triangle);
				const std::optional<double> entered = turned.Enter(corners);
				if (!entered || *entered < 0.0) continue;
				const auto distance = static_cast<float>(*entered);
				if (distance >= nearest.Distance) continue;
				met = true;
				nearest.Distance = distance;
				nearest.Normal = placed.Frame.VectorToWorldSpace(core::math::triangles::Normal(corners));
			}
			if (!met) return std::nullopt;
			nearest.Surface = placed.Surface;
			nearest.Position = ray.PointAt(nearest.Distance);
			return nearest;
		}
	}

	std::optional<SurfaceHit>
	RaycastSurface(const ecs::Store &store, const core::Ray &ray, float maximumDistance, ecs::Entity only) {
		if (only != ecs::NULL_ENTITY && store.Get<Terrain>(only) == nullptr) {
			const std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, only);
			return placed ? MeetSurface(*placed, ray, maximumDistance) : std::nullopt;
		}
		std::optional<SurfaceHit> nearest;
		float reach = maximumDistance;
		// The walk hands out const rows only.
		const_cast<ecs::Store &>(store).Each<const Transform, const Bounds, const Visual>(
			[&](ecs::Entity part, const Transform &transform, const Bounds &bounds, const Visual &visual) {
				if (!visual.Visible) return;
				if (only != ecs::NULL_ENTITY && MaskHolderOf(store, part) != only) return;
				const core::math::OrientedBox box{transform.Frame, bounds.HalfExtent};
				if (!core::math::raycast::Box(ray, box, reach).Touched) return;
				if (!detail::InWorkspace(store, part)) return;
				const std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, part);
				if (!placed) return;
				if (const std::optional<SurfaceHit> hit = MeetSurface(*placed, ray, reach)) {
					nearest = hit;
					reach = hit->Distance;
				}
			}
		);
		return nearest;
	}

	std::vector<detail::PlacedSurface> detail::PlaceSurfaces(const ecs::Store &store, ecs::Entity holder) {
		std::vector<ecs::Entity> parts;
		SurfacesOf(store, holder, parts);
		std::vector<PlacedSurface> placed;
		for (const ecs::Entity part : parts)
			if (std::optional<PlacedSurface> surface = PlaceSurface(store, part))
				placed.push_back(std::move(*surface));
		return placed;
	}

	std::optional<SurfaceHit>
	detail::ClosestOf(std::span<const PlacedSurface> surfaces, const core::Vector3 &position) {
		std::optional<SurfaceHit> nearest;
		std::vector<uint32_t> triangles;
		for (const PlacedSurface &placed : surfaces) {
			const core::Vector3 half = placed.Size * 0.5f;
			const core::AABB box{half * -1.0f, half};
			const core::Vector3 local = placed.Frame.PointToObjectSpace(position);
			const float outside = (box.ClosestPoint(local) - local).Magnitude();
			// Nothing is near a place, a part or a size that is no number, and the
			// search below would look for it without end.
			if (!std::isfinite(outside + placed.Size.Magnitude())) continue;
			if (nearest && outside >= nearest->Distance) continue;

			// Twice the reach until something is met, so a small question of a large
			// mesh looks at a few of its triangles.
			const float farthest = outside + placed.Size.Magnitude();
			for (float reach = std::max(outside * 1.01f, farthest / 256.0f);; reach *= 2.0f) {
				const core::Vector3 around{reach, reach, reach};
				placed.TrianglesIn({local - around, local + around}, triangles);
				bool settled = reach >= farthest;
				for (const uint32_t triangle : triangles) {
					const core::math::Triangle corners = placed.TriangleAt(triangle);
					const core::Vector3 closest = core::math::triangles::ClosestPoint(local, corners);
					const float distance = (closest - local).Magnitude();
					settled = settled || distance <= reach;
					if (nearest && distance >= nearest->Distance) continue;
					nearest = SurfaceHit{
						placed.Surface,
						placed.Frame.PointToWorldSpace(closest),
						placed.Frame.VectorToWorldSpace(core::math::triangles::Normal(corners)),
						distance
					};
				}
				if (settled) break;
			}
		}
		return nearest;
	}

	std::optional<SurfaceHit>
	ClosestSurface(const ecs::Store &store, ecs::Entity surface, const core::Vector3 &position) {
		return detail::ClosestOf(detail::PlaceSurfaces(store, surface), position);
	}
}
