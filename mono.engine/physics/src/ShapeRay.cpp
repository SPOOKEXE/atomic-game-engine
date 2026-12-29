#include "ShapeRay.hpp"

#include "CompoundContact.hpp"
#include "ShapeSupport.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Enums.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace engine::physics {

	namespace {
		using core::math::raycast::PARALLEL_EPSILON;

		// A one-dimensional interval along the ray.
		struct Interval {
			float Entry = -std::numeric_limits<float>::infinity();
			float Exit = std::numeric_limits<float>::infinity();
			bool Empty = false;
		};

		ShapeHit CylinderRay(const ShapeInstance &shape, const core::Ray &ray, float maxDistance) {
			const float radius = shape.Extent.X;
			const float halfHeight = shape.Extent.Y;
			const core::Vector3 origin = ToLocalPoint(shape.Frame, ray.Origin);
			const core::Vector3 direction = ToLocalVector(shape.Frame, ray.Direction);

			// A cylinder is a slab crossed with an infinite tube, so the test
			// is the two intervals overlapped. Doing it as two intervals rather
			// than as a barrel test plus two cap tests is what makes the
			// entering feature fall out of the arithmetic instead of needing a
			// second round of comparisons to recover.
			Interval slab;
			bool capEntry = false;
			if (std::abs(direction.Y) < PARALLEL_EPSILON) {
				slab.Empty = std::abs(origin.Y) > halfHeight;
			} else {
				const float inverse = 1.0f / direction.Y;
				const float first = (-halfHeight - origin.Y) * inverse;
				const float second = (halfHeight - origin.Y) * inverse;
				slab.Entry = first < second ? first : second;
				slab.Exit = first < second ? second : first;
			}

			Interval tube;
			const float quadratic = direction.X * direction.X + direction.Z * direction.Z;
			const float linear = 2.0f * (origin.X * direction.X + origin.Z * direction.Z);
			const float constant = origin.X * origin.X + origin.Z * origin.Z - radius * radius;
			if (quadratic < PARALLEL_EPSILON) {
				tube.Empty = constant > 0.0f;
			} else {
				const float discriminant = linear * linear - 4.0f * quadratic * constant;
				if (discriminant < 0.0f) {
					tube.Empty = true;
				} else {
					const float root = std::sqrt(discriminant);
					tube.Entry = (-linear - root) / (2.0f * quadratic);
					tube.Exit = (-linear + root) / (2.0f * quadratic);
				}
			}

			if (slab.Empty || tube.Empty) {
				return ShapeHit{};
			}

			float entry = slab.Entry;
			capEntry = true;
			if (tube.Entry > entry) {
				entry = tube.Entry;
				capEntry = false;
			}
			const float exit = slab.Exit < tube.Exit ? slab.Exit : tube.Exit;

			if (entry > exit || exit < 0.0f || entry > maxDistance) {
				return ShapeHit{};
			}

			core::Vector3 local;
			if (capEntry) {
				local = core::Vector3{0.0f, direction.Y > 0.0f ? -1.0f : 1.0f, 0.0f};
			} else {
				const core::Vector3 at = origin + direction * entry;
				const float across = std::sqrt(at.X * at.X + at.Z * at.Z);
				local =
					across > 0.0f ? core::Vector3{at.X / across, 0.0f, at.Z / across} : core::Vector3::XAxis;
			}

			return ShapeHit{true, entry > 0.0f ? entry : 0.0f, shape.Frame.VectorToWorldSpace(local)};
		}

		ShapeHit CapsuleRay(const ShapeInstance &shape, const core::Ray &ray, float maxDistance) {
			const float radius = shape.Extent.X;
			const float halfSegment = shape.Extent.Y;
			const core::Vector3 origin = ToLocalPoint(shape.Frame, ray.Origin);
			const core::Vector3 direction = ToLocalVector(shape.Frame, ray.Direction);
			const float closestY = std::clamp(origin.Y, -halfSegment, halfSegment);
			const core::Vector3 closest{0.0f, closestY, 0.0f};
			const core::Vector3 fromSegment = origin - closest;

			if (fromSegment.MagnitudeSquared() <= radius * radius) {
				const core::Vector3 localNormal =
					fromSegment.MagnitudeSquared() > 0.0f ? fromSegment.Unit() : -direction;
				return ShapeHit{true, 0.0f, shape.Frame.VectorToWorldSpace(localNormal)};
			}

			ShapeHit nearest;
			nearest.Distance = maxDistance;

			// The straight barrel has no caps. Its roots are accepted only while
			// the hit lies between the two hemisphere centres.
			const float quadratic = direction.X * direction.X + direction.Z * direction.Z;
			if (quadratic >= PARALLEL_EPSILON) {
				const float linear = 2.0f * (origin.X * direction.X + origin.Z * direction.Z);
				const float constant = origin.X * origin.X + origin.Z * origin.Z - radius * radius;
				const float discriminant = linear * linear - 4.0f * quadratic * constant;
				if (discriminant >= 0.0f) {
					const float root = std::sqrt(discriminant);
					const float roots[2] = {
						(-linear - root) / (2.0f * quadratic),
						(-linear + root) / (2.0f * quadratic),
					};
					for (const float distance : roots) {
						const float y = origin.Y + direction.Y * distance;
						if (distance < 0.0f || distance > nearest.Distance || std::abs(y) > halfSegment) {
							continue;
						}
						const core::Vector3 point = origin + direction * distance;
						nearest = ShapeHit{
							true,
							distance,
							shape.Frame.VectorToWorldSpace(core::Vector3{point.X, 0.0f, point.Z}.Unit()),
						};
					}
				}
			}

			// Each sphere contributes only its outward hemisphere. The other half
			// lies inside the barrel and is not part of the capsule surface.
			for (int side = -1; side <= 1; side += 2) {
				const core::Vector3 centre{0.0f, halfSegment * static_cast<float>(side), 0.0f};
				const core::Vector3 offset = origin - centre;
				const float along = offset.Dot(direction);
				const float gap = offset.MagnitudeSquared() - radius * radius;
				const float discriminant = along * along - gap;
				if (discriminant < 0.0f) {
					continue;
				}

				const float distance = -along - std::sqrt(discriminant);
				if (distance < 0.0f || distance > nearest.Distance) {
					continue;
				}
				const core::Vector3 point = origin + direction * distance;
				if ((side > 0 && point.Y < halfSegment) || (side < 0 && point.Y > -halfSegment)) {
					continue;
				}
				nearest = ShapeHit{
					true,
					distance,
					shape.Frame.VectorToWorldSpace((point - centre).Unit()),
				};
			}

			return nearest.Touched ? nearest : ShapeHit{};
		}
	}

	namespace {
		// A ray against a convex hull, in the hull's own space.
		//
		// **Clipped against every face plane, which is the whole test.** A convex
		// polyhedron is the intersection of its half-spaces, so the segment
		// inside it is the interval that survives clipping against all of them -
		// the slab method of `core::math::raycast::Box`, with the hull's own
		// planes instead of three axis pairs. Exact, and linear in the face count
		// rather than in the point count.
		//
		// **A hull with no faces is answered by its bound.** Flat, straight and
		// single-point hulls are ordinary output from
		// `collision::BuildConvexHull` - see its header - and none of them
		// encloses a volume for a ray to enter. The bound is the conservative
		// answer, which is the direction a raycast may be wrong in: an extra hit
		// on a shape the caller can see, rather than a missing one.
		ShapeHit HullRay(const ShapeInstance &shape, const core::Ray &ray, float maxDistance) {
			const core::Vector3 origin = ToLocalPoint(shape.Frame, ray.Origin);
			const core::Vector3 direction = ToLocalVector(shape.Frame, ray.Direction);

			if (!shape.Hull->Solid()) {
				const core::math::OrientedBox bound{
					shape.Frame,
					core::Vector3{
						std::max(
							std::abs(shape.Hull->Bounds.Minimum.X), std::abs(shape.Hull->Bounds.Maximum.X)
						),
						std::max(
							std::abs(shape.Hull->Bounds.Minimum.Y), std::abs(shape.Hull->Bounds.Maximum.Y)
						),
						std::max(
							std::abs(shape.Hull->Bounds.Minimum.Z), std::abs(shape.Hull->Bounds.Maximum.Z)
						),
					},
				};
				return core::math::raycast::Box(ray, bound, maxDistance);
			}

			float entry = 0.0f;
			float exit = maxDistance;
			core::Vector3 entered;
			bool inside = true;

			for (const collision::HullFace &face : shape.Hull->Faces) {
				const float towards = face.Normal.Dot(direction);
				const float above = face.Normal.Dot(origin) - face.Offset;

				if (std::abs(towards) < 1e-8f) {
					// Parallel to this plane. Outside it means outside the hull
					// for the whole ray; inside it constrains nothing.
					if (above > 0.0f) {
						return ShapeHit{};
					}
					continue;
				}

				const float crossing = -above / towards;
				if (towards < 0.0f) {
					// Entering through this face.
					if (crossing > entry) {
						entry = crossing;
						entered = face.Normal;
						inside = false;
					}
				} else if (crossing < exit) {
					exit = crossing;
				}

				if (entry > exit) {
					return ShapeHit{};
				}
			}

			if (entry > maxDistance) {
				return ShapeHit{};
			}

			// An origin inside reports zero and the direction it came from, which
			// is this file's stated convention for every shape.
			if (inside) {
				return ShapeHit{true, 0.0f, ray.Direction * -1.0f};
			}
			return ShapeHit{true, entry, shape.Frame.VectorToWorldSpace(entered)};
		}

		// Bounded candidates from the mesh's existing hierarchy. Original ids restore
		// the scan's equal-distance winner independently of hierarchy traversal order.
		struct MeshRayCandidates {
			// A ray along fine ground crosses a few hundred bounds. Left as it is until
			// written, because most rays need a handful.
			std::array<uint32_t, 512> Triangles;
			size_t Count = 0;
			bool Complete = false;
		};

		// Which bounds a ray passes through, give or take the rounding.
		//
		// The box round a slanted ray holds most of a terrain chunk, and the ray itself
		// passes a strip of it. A ray of odd numbers is let through everywhere, so it is
		// answered as the scan answers it.
		class RayStrip {
		  public:
			RayStrip(const collision::TriangleMesh &mesh, const core::Ray &ray, float maxDistance)
				: Path(ray), Inverse(ray.Direction), Reach(maxDistance) {
				constexpr float LARGEST = 1e6f;
				const float far = std::max(
					{std::abs(ray.Origin.X),
					 std::abs(ray.Origin.Y),
					 std::abs(ray.Origin.Z),
					 mesh.Bounds.Minimum.Magnitude(),
					 mesh.Bounds.Maximum.Magnitude()}
				);
				const float size = ray.Direction.MagnitudeSquared();
				// Written so that a NaN fails them.
				Plain = far < LARGEST && size > 0.5f && size < 2.0f && std::isfinite(maxDistance);
				const float room = 1e-3f + far * 1e-6f;
				Room = core::Vector3{room, room, room};
			}

			bool Crosses(const core::AABB &bounds) const {
				if (!Plain) return true;
				return core::math::raycast::BoxWindow(
						   Path, Inverse, core::AABB{bounds.Minimum - Room, bounds.Maximum + Room}, Reach
				)
					.Touched;
			}

		  private:
			core::Ray Path;
			core::math::raycast::Reciprocal Inverse;
			float Reach = 0.0f;
			core::Vector3 Room;
			bool Plain = false;
		};

		MeshRayCandidates MeshCandidates(
			const collision::TriangleMesh &mesh, const core::AABB &segment, const RayStrip &strip
		) {
			MeshRayCandidates candidates;
			if (mesh.Hierarchy.empty() || mesh.HierarchyTriangles.empty()) return candidates;
			std::array<uint32_t, 64> pending;
			size_t pendingCount = 1;
			size_t visited = 0;
			pending[0] = 0;
			while (pendingCount != 0) {
				if (visited++ == mesh.Hierarchy.size()) return candidates;
				const uint32_t index = pending[--pendingCount];
				if (index >= mesh.Hierarchy.size()) return candidates;
				const auto &node = mesh.Hierarchy[index];
				if (!node.Bounds.Overlaps(segment) || !strip.Crosses(node.Bounds)) continue;
				if (node.Leaf()) {
					if (node.First > mesh.HierarchyTriangles.size() ||
						node.Count > mesh.HierarchyTriangles.size() - node.First)
						return candidates;
					for (size_t at = node.First; at < size_t(node.First) + node.Count; ++at) {
						const uint32_t triangle = mesh.HierarchyTriangles[at];
						if (triangle >= mesh.TriangleCount()) return candidates;
						const core::AABB &bounds = mesh.TriangleBounds[triangle];
						if (!bounds.Overlaps(segment) || !strip.Crosses(bounds)) continue;
						if (candidates.Count == candidates.Triangles.size()) return candidates;
						candidates.Triangles[candidates.Count++] = triangle;
					}
				} else {
					if (pendingCount + 2 > pending.size()) return candidates;
					pending[pendingCount++] = node.Right;
					pending[pendingCount++] = node.Left;
				}
			}
			std::sort(candidates.Triangles.begin(), candidates.Triangles.begin() + candidates.Count);
			candidates.Complete = true;
			return candidates;
		}

		// A ray against a triangle soup.
		//
		// The hierarchy prunes with the same inclusive segment bounds as the scan, and
		// with the ray itself.
		// Missing indexes or exceeded local capacity retain the complete scan.
		//
		// **The normal is turned to face the ray**, because a soup has no inside:
		// a triangle's winding says which way it was authored, and a caller
		// raycasting terrain wants the surface it hit rather than a normal
		// pointing away from it because the level was modelled the other way up.
		ShapeHit MeshRay(const ShapeInstance &shape, const core::Ray &ray, float maxDistance) {
			const core::Ray local{
				ToLocalPoint(shape.Frame, ray.Origin), ToLocalVector(shape.Frame, ray.Direction)
			};
			const core::Vector3 finish = local.PointAt(maxDistance);

			const core::AABB segment =
				core::AABB{local.Origin, local.Origin}.Union(core::AABB{finish, finish});
			const auto intersect = [&](std::optional<std::span<const uint32_t>> triangles) {
				ShapeHit nearest;
				nearest.Distance = maxDistance;

				for (size_t at = 0; at < (triangles ? triangles->size() : shape.Mesh->TriangleCount());
					 ++at) {
					const size_t triangle = triangles ? (*triangles)[at] : at;
					if (!shape.Mesh->TriangleBounds[triangle].Overlaps(segment)) {
						continue;
					}

					// A determinant this small is a ray along the surface, which
					// has no entry point.
					const core::math::Triangle corners = shape.Mesh->TriangleAt(triangle);
					const auto hit = core::math::raycast::TriangleLine(local, corners, 1e-9f, true);
					if (!hit || hit->Distance < 0.0f || hit->Distance >= nearest.Distance) {
						continue;
					}

					core::Vector3 normal = core::math::triangles::Normal(corners);
					if (normal.Dot(local.Direction) > 0.0f) {
						normal = normal * -1.0f;
					}

					nearest.Touched = true;
					nearest.Distance = hit->Distance;
					nearest.Normal = shape.Frame.VectorToWorldSpace(normal);
				}

				if (!nearest.Touched) {
					return ShapeHit{};
				}
				return nearest;
			};
			// The eight-triangle bench cohort favors scanning over hierarchy setup.
			constexpr size_t MESH_RAY_SCAN_TRIANGLES = 8;
			if (shape.Mesh->TriangleCount() <= MESH_RAY_SCAN_TRIANGLES) return intersect(std::nullopt);
			const auto candidates = MeshCandidates(*shape.Mesh, segment, {*shape.Mesh, local, maxDistance});
			if (!candidates.Complete) return intersect(std::nullopt);
			return intersect(std::span<const uint32_t>{candidates.Triangles.data(), candidates.Count});
		}
	}

	ShapeHit IntersectRayShape(const ShapeInstance &shape, const core::Ray &ray, float maxDistance) {
		switch (shape.Shape) {
		case scene::ShapeKind::Compound: {
			// The nearest hull. The lower index wins a tie.
			const core::AABB reach = ShapeReach(shape);
			const float far = (reach.Centre() - ray.Origin).Magnitude() + reach.Size().Magnitude();
			const core::Vector3 end = ray.Origin + ray.Direction * std::min(maxDistance, far);
			std::array<uint32_t, collision::MAXIMUM_COMPOUND_HULLS> pieces;
			const size_t count =
				PiecesNear(shape, core::AABB{ray.Origin, ray.Origin}.Union(core::AABB{end, end}), pieces);
			ShapeHit nearest;
			for (size_t at = 0; at < count; at++) {
				const ShapeHit hit = HullRay(PieceOf(shape, pieces[at]), ray, maxDistance);
				if (hit.Touched && (!nearest.Touched || hit.Distance < nearest.Distance)) nearest = hit;
			}
			return nearest;
		}
		case scene::ShapeKind::Box:
			return core::math::raycast::Box(ray, {shape.Frame, shape.Extent}, maxDistance);
		case scene::ShapeKind::Sphere:
			return core::math::raycast::Sphere(ray, {shape.Frame.Position, shape.Extent.X}, maxDistance);
		case scene::ShapeKind::Cylinder:
			return CylinderRay(shape, ray, maxDistance);
		case scene::ShapeKind::Capsule:
			return CapsuleRay(shape, ray, maxDistance);

		case scene::ShapeKind::Hull:
			return HullRay(shape, ray, maxDistance);

		case scene::ShapeKind::Mesh:
			return MeshRay(shape, ray, maxDistance);
		}

		// A shape kind off a wire that this build does not know: no hit, for
		// the same reason `ProjectionRadius` gives it no reach.
		return ShapeHit{};
	}
}
