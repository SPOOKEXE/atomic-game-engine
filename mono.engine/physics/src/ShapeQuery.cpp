// The queries that carry a shape: overlaps, casts, nearest points, and the
// batches of them all. `Query.cpp` holds the rays and the index walk.

#include "CompoundContact.hpp"
#include "ContactResponseInternal.hpp"
#include "ConvexQuery.hpp"
#include "PipelineInternals.hpp"
#include "QueryInternal.hpp"
#include "ShapeSupport.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::physics {
	namespace {
		// Shape casts and overlaps cost several times what a ray does, so a
		// batch of them is worth splitting sooner.
		constexpr size_t SHAPE_QUERY_GRAIN = 8;

		// The most pieces one sweep over a mesh is cut into. Each piece gathers
		// only the triangles near it, where one box around a long diagonal
		// sweep would gather half the terrain.
		constexpr size_t MAXIMUM_MESH_PIECES = 256;

		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		bool Finite(const core::CFrame &frame) {
			const auto turn = frame.Rotation();
			const float norm = turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w;
			return Finite(frame.Position) && std::isfinite(norm) && std::abs(norm - 1.0f) < 1e-3f;
		}

		// A box in a frame's own space, around the same box in the world's.
		core::AABB ToLocalBounds(const core::CFrame &frame, const core::AABB &world) {
			const core::Vector3 half = world.Size() * 0.5f;
			const core::Vector3 x = ToLocalVector(frame, core::Vector3{half.X, 0.0f, 0.0f});
			const core::Vector3 y = ToLocalVector(frame, core::Vector3{0.0f, half.Y, 0.0f});
			const core::Vector3 z = ToLocalVector(frame, core::Vector3{0.0f, 0.0f, half.Z});
			return core::AABB::FromCentre(
				ToLocalPoint(frame, world.Centre()),
				core::Vector3{
					std::abs(x.X) + std::abs(y.X) + std::abs(z.X),
					std::abs(x.Y) + std::abs(y.Y) + std::abs(z.Y),
					std::abs(x.Z) + std::abs(y.Z) + std::abs(z.Z),
				}
			);
		}

		// Every triangle whose bound meets `box`, ascending, however many.
		std::span<const uint32_t> TrianglesIn(const collision::TriangleMesh &mesh, const core::AABB &box) {
			static thread_local std::vector<uint32_t> found(MAXIMUM_MESH_TRIANGLES);
			for (;;) {
				const size_t count = collision::OverlapTriangles(mesh, box, found);
				if (count < found.size() || count >= mesh.TriangleCount())
					return std::span<const uint32_t>{found}.first(count);
				found.resize(found.size() * 2);
			}
		}

		// The geometry a collider carries, resolved for a shape that is not in
		// the world: a query's own volume.
		ShapeInstance
		QueryVolume(const ecs::Store &store, const scene::Collider &collider, const core::CFrame &frame) {
			const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
			const bool hull = shapes != nullptr && collider.Shape == scene::ShapeKind::Hull;
			const bool mesh = shapes != nullptr && collider.Shape == scene::ShapeKind::Mesh;
			const bool compound = shapes != nullptr && collider.Shape == scene::ShapeKind::Compound;
			return ShapeInstance{
				frame,
				collider.Extent,
				collider.Shape,
				hull ? shapes->FindHull(collider.Geometry) : nullptr,
				mesh ? shapes->FindMesh(collider.Geometry) : nullptr,
				compound ? shapes->FindCompound(collider.Geometry) : nullptr,
			};
		}

		// Whether a query can be asked with this volume at all. A triangle soup
		// has no inside to overlap or to sweep.
		bool Askable(const ShapeInstance &volume) {
			return volume.Shape != scene::ShapeKind::Mesh && Finite(volume.Frame) && Finite(volume.Extent) &&
				   volume.Extent.X >= 0.0f && volume.Extent.Y >= 0.0f && volume.Extent.Z >= 0.0f;
		}

		spatial::QueryResult OverlapVolume(
			const ecs::Store &store,
			const ShapeInstance &volume,
			const PhysicsQueryParams &params,
			std::span<ecs::Entity> found
		) {
			spatial::QueryResult result;
			if (!Askable(volume)) return result;
			static thread_local std::vector<QueriedCollider> colliders;
			GatherQueried(store, ShapeReach(volume), core::Vector3::Zero, params, colliders);
			const size_t room = std::min<size_t>(found.size(), params.MaximumResults);
			for (const QueriedCollider &collider : colliders) {
				if (!ShapesTouch(volume, collider.Shape)) continue;
				if (result.Written == room) {
					result.Overflowed = true;
					break;
				}
				found[result.Written++] = collider.Owner;
			}
			CountQueryHits(store, result.Written);
			return result;
		}

		// Where a sweep first meets one collider, measured in metres along it.
		struct Landing {
			bool Hit = false;
			float Distance = 0.0f;
			core::Vector3 Position;
			core::Vector3 Normal;
			bool StartsInside = false;
			bool Approximate = false;
		};

		// How deep a pair may be and still only touch: a part resting on the
		// floor, or beside a wall.
		constexpr float RESTING = 0.001f;

		float DepthOf(const ContactSolution &contact) {
			float depth = 0.0f;
			for (size_t at = 0; at < contact.PointCount; at++)
				depth = std::max(depth, contact.Penetrations[at]);
			return depth;
		}

		void LandOn(const ShapeInstance &fixed, const ContactSolution &contact, Landing &landing) {
			landing.Hit = true;
			landing.Normal = contact.Normal;
			landing.Position =
				contact.PointCount != 0 ? contact.Positions[0] : SupportPoint(fixed, contact.Normal);
		}

		// What a pair that touches without overlapping does next. Rounding
		// decides which way its normal leans, so the motion is tried: it lands
		// when a short stretch presses the pair together, and slides otherwise.
		Landing PressOn(
			const ShapeInstance &moving,
			const core::Vector3 &direction,
			float distance,
			const ShapeInstance &fixed
		) {
			constexpr float TRIED = 0.1f;
			Landing landing;
			ShapeInstance ahead = moving;
			ahead.Frame.Position = moving.Frame.Position + direction * std::min(distance, TRIED);
			const ContactSolution contact = ContactBetween(fixed, ahead);
			if (contact.Touching && DepthOf(contact) > RESTING) LandOn(fixed, contact, landing);
			return landing;
		}

		// Conservative advancement: no part of the pair can close faster than
		// its nearest points do, so moving by that much never steps past the
		// contact. Once the gap is a couple of millimetres the nearest points
		// say where it closes, which is finer than stopping at the gap
		// `ClosestPoints` can still tell from none.
		Landing AdvanceOnto(
			const ShapeInstance &moving,
			const core::Vector3 &direction,
			float distance,
			const ShapeInstance &fixed
		) {
			constexpr size_t ADVANCES = 64;
			constexpr float CLOSE = 0.002f;
			Landing landing;
			float covered = 0.0f;
			for (size_t advance = 0; advance < ADVANCES; advance++) {
				core::CFrame frame = moving.Frame;
				frame.Position = moving.Frame.Position + direction * covered;
				const ConvexSeparation gap = ClosestPoints(
					ShapeInstance{frame, moving.Extent, moving.Shape, moving.Hull, nullptr}, fixed
				);
				if (gap.Overlapping) {
					// Nearer than the search can measure. Anything earlier than
					// this has been left behind with a known normal.
					if (advance == 0) return PressOn(moving, direction, distance, fixed);
					landing.Hit = true;
					landing.Distance = covered;
					return landing;
				}
				const core::Vector3 toward = (gap.OnSecond - gap.OnFirst).Unit();
				const float closing = direction.Dot(toward);
				if (closing <= CONVEX_EPSILON) return Landing{};
				covered += gap.Distance / closing;
				if (covered > distance) return Landing{};
				landing.Position = gap.OnSecond;
				landing.Normal = -toward;
				if (gap.Distance <= CLOSE) {
					landing.Hit = true;
					landing.Distance = covered;
					return landing;
				}
			}
			landing.Hit = true;
			landing.Distance = covered;
			landing.Approximate = true;
			return landing;
		}

		// Where one convex piece first meets another.
		Landing SweepOntoPiece(
			const ShapeInstance &moving,
			const core::Vector3 &direction,
			float distance,
			const ShapeInstance &fixed
		) {
			if (const ContactSolution contact = ContactBetween(fixed, moving); contact.Touching) {
				if (DepthOf(contact) <= RESTING) return PressOn(moving, direction, distance, fixed);
				Landing landing;
				LandOn(fixed, contact, landing);
				landing.StartsInside = true;
				return landing;
			}
			if (moving.Shape != scene::ShapeKind::Box || fixed.Shape != scene::ShapeKind::Box)
				return AdvanceOnto(moving, direction, distance, fixed);
			const ConvexSweep hit = SweepConvexMotion(
				moving,
				direction * distance,
				core::Vector3::Zero,
				fixed,
				core::Vector3::Zero,
				core::Vector3::Zero,
				1.0f
			);
			if (hit.Hit && hit.Fraction == 0.0f) return PressOn(moving, direction, distance, fixed);
			return Landing{hit.Hit, hit.Fraction * distance, hit.Position, hit.Normal, false, false};
		}

		// The same for shapes of several pieces. The lowest pair of pieces wins
		// a tie.
		Landing SweepOntoConvex(
			const ShapeInstance &moving,
			const core::Vector3 &direction,
			float distance,
			const ShapeInstance &fixed
		) {
			Landing best;
			for (uint32_t first = 0; first < PieceCount(moving); first++) {
				const ShapeInstance piece = PieceOf(moving, first);
				for (uint32_t second = 0; second < PieceCount(fixed); second++) {
					const Landing hit = SweepOntoPiece(
						piece, direction, best.Hit ? best.Distance : distance, PieceOf(fixed, second)
					);
					if (hit.Hit && (!best.Hit || hit.Distance < best.Distance)) best = hit;
				}
			}
			return best;
		}

		// The same against a triangle soup, a stretch of the path at a time.
		// The lowest triangle wins a tie, as it does in the contact sweep.
		Landing SweepOntoMesh(
			const ShapeInstance &moving,
			const core::Vector3 &direction,
			float distance,
			const ShapeInstance &mesh
		) {
			const core::AABB reach = ShapeReach(moving);
			const core::Vector3 size = reach.Size();
			const float stretch = std::max(
				4.0f * std::max({size.X, size.Y, size.Z, 0.25f}),
				distance / static_cast<float>(MAXIMUM_MESH_PIECES)
			);
			const auto pieces = static_cast<size_t>(
				std::clamp(std::ceil(distance / stretch), 1.0f, static_cast<float>(MAXIMUM_MESH_PIECES))
			);
			const float length = distance / static_cast<float>(pieces);
			const core::Vector3 localDirection = ToLocalVector(mesh.Frame, direction);
			const core::math::raycast::Reciprocal reciprocal{localDirection};
			collision::ConvexHull triangle;

			for (size_t piece = 0; piece < pieces; piece++) {
				const float begin = length * static_cast<float>(piece);
				core::CFrame frame = moving.Frame;
				frame.Position = moving.Frame.Position + direction * begin;
				const ShapeInstance here{
					frame, moving.Extent, moving.Shape, moving.Hull, nullptr, moving.Compound
				};
				const core::AABB start = ToLocalBounds(mesh.Frame, ShapeReach(here));
				const core::Vector3 travel = localDirection * length;
				const core::AABB swept =
					start.Union(core::AABB{start.Minimum + travel, start.Maximum + travel});
				const core::Vector3 half = start.Size() * 0.5f;

				Landing best;
				for (const uint32_t index : TrianglesIn(*mesh.Mesh, swept)) {
					// The index's own bound first: most triangles near a
					// diagonal stretch are beside it rather than on it.
					const core::AABB &bound = mesh.Mesh->TriangleBounds[index];
					const auto window = core::math::raycast::BoxWindow(
						{start.Centre(), localDirection},
						reciprocal,
						core::AABB{
							bound.Minimum - half - core::Vector3{SWEEP_SKIN, SWEEP_SKIN, SWEEP_SKIN},
							bound.Maximum + half + core::Vector3{SWEEP_SKIN, SWEEP_SKIN, SWEEP_SKIN}
						},
						best.Hit ? best.Distance : length
					);
					if (!window.Touched) continue;
					FillTriangleHull(*mesh.Mesh, index, triangle);
					const ShapeInstance placed{
						mesh.Frame, core::Vector3::Zero, scene::ShapeKind::Hull, &triangle, nullptr
					};
					Landing hit = SweepOntoConvex(here, direction, length, placed);
					if (!hit.Hit || (best.Hit && hit.Distance >= best.Distance)) continue;
					// The plane of the triangle, facing the approach: a soup has
					// no inside for the gap between two shapes to point out of.
					const auto corners = mesh.Mesh->TriangleAt(index);
					const core::Vector3 plane =
						mesh.Frame.VectorToWorldSpace((corners.B - corners.A).Cross(corners.C - corners.A));
					if (plane.MagnitudeSquared() > 0.0f) {
						const core::Vector3 outward = plane.Unit();
						hit.Normal = outward.Dot(direction) > 0.0f ? outward * -1.0f : outward;
					}
					best = hit;
				}
				if (best.Hit) {
					best.StartsInside = best.StartsInside && piece == 0;
					best.Distance += begin;
					return best;
				}
			}
			return Landing{};
		}

		// One collider a sweep may meet, with the part of the path its
		// bounds allow.
		struct Approach {
			const QueriedCollider *Collider = nullptr;
			float Entry = 0.0f;
			float Exit = 0.0f;
		};

		// Sweeps a volume over `distance` of a path onto the colliders gathered for
		// a stretch of it, leaving out those `seen`.
		template <class OnLanding>
		void SweepOnto(
			const ShapeInstance &moving,
			const core::Vector3 &centre,
			const core::Vector3 &direction,
			const core::Vector3 &half,
			float distance,
			std::span<const QueriedCollider> colliders,
			std::span<const uint64_t> seen,
			float &reach,
			OnLanding &&land
		) {
			const core::math::raycast::Reciprocal reciprocal{direction};
			static thread_local std::vector<Approach> approaches;
			approaches.clear();
			for (const QueriedCollider &collider : colliders) {
				if (std::binary_search(seen.begin(), seen.end(), collider.Owner.Id)) continue;
				const core::AABB bound = ShapeReach(collider.Shape);
				const auto window = core::math::raycast::BoxWindow(
					{centre, direction},
					reciprocal,
					core::AABB{bound.Minimum - half, bound.Maximum + half},
					distance
				);
				if (window.Touched) approaches.push_back({&collider, window.Entry, window.Exit});
			}
			std::stable_sort(approaches.begin(), approaches.end(), [](const Approach &a, const Approach &b) {
				return a.Entry < b.Entry;
			});

			for (const Approach &approach : approaches) {
				if (approach.Entry > reach) break;
				// Begun beside the collider rather than at the far end of the
				// path, so a long cast keeps a short one's precision.
				// A few millimetres early, so the pair starts apart.
				constexpr float ENTRY_ROUNDING_MARGIN = 1.0f / 65536.0f;
				constexpr float APART = 0.005f;
				const float begin =
					std::max(approach.Entry - approach.Entry * ENTRY_ROUNDING_MARGIN - APART, 0.0f);
				const float end =
					std::min(distance, approach.Exit + approach.Exit * ENTRY_ROUNDING_MARGIN + APART);
				core::CFrame frame = moving.Frame;
				frame.Position = moving.Frame.Position + direction * begin;
				const ShapeInstance here{
					frame, moving.Extent, moving.Shape, moving.Hull, nullptr, moving.Compound
				};
				const ShapeInstance &fixed = approach.Collider->Shape;
				const float length = std::max(end - begin, SWEEP_SKIN);
				const Landing landing = fixed.Shape == scene::ShapeKind::Mesh
											? SweepOntoMesh(here, direction, length, fixed)
											: SweepOntoConvex(here, direction, length, fixed);
				if (!landing.Hit) continue;
				reach = land(
					ColliderHit{
						approach.Collider->Owner,
						std::min(begin + landing.Distance, distance),
						landing.Position,
						landing.Normal,
						landing.StartsInside && begin == 0.0f,
						landing.Approximate,
					}
				);
			}
		}

		// Sweeps a volume and hands `land` each collider it meets. `land` answers
		// how much of the path still matters.
		//
		// With `nearest` the indexes are asked for a short stretch of the path and
		// then twice as much, until what matters has been walked, so a long cast
		// that lands early costs a short one. Nearest bounds come first within a
		// stretch. Otherwise the path is asked for at once.
		template <bool Nearest, class OnLanding>
		void SweepVolume(
			const ecs::Store &store,
			const ShapeInstance &moving,
			const core::Vector3 &motion,
			const PhysicsQueryParams &params,
			OnLanding &&land
		) {
			if (!Askable(moving) || !Finite(motion)) return;
			const core::AABB start = ShapeReach(moving);
			static thread_local std::vector<QueriedCollider> colliders;
			const float distance = motion.Magnitude();
			// Standing still finds what the volume is already inside.
			const core::Vector3 direction = distance > 0.0f ? motion / distance : core::Vector3::Zero;
			const core::Vector3 half =
				start.Size() * 0.5f + core::Vector3{SWEEP_SKIN, SWEEP_SKIN, SWEEP_SKIN};

			float reach = distance;
			// The colliders of the stretches before, by entity.
			static thread_local std::vector<uint64_t> seen;
			seen.clear();
			// How early the next stretch begins and how far past the last one an
			// answer still has to be, against rounding and the skin.
			const float overlap = 0.05f + distance * (1.0f / 8192.0f);
			float from = 0.0f;
			float stretch =
				Nearest ? std::max({8.0f, start.Size().Magnitude() * 2.0f, overlap * 8.0f}) : distance;
			for (;;) {
				const float to = distance - from <= stretch * 1.5f ? distance : from + stretch;
				if (from == 0.0f && to == distance) {
					GatherQueried(store, start, motion, params, colliders);
				} else {
					const core::Vector3 by = direction * std::max(from - overlap, 0.0f);
					GatherQueried(
						store,
						core::AABB{start.Minimum + by, start.Maximum + by},
						direction * (to - std::max(from - overlap, 0.0f)),
						params,
						colliders
					);
				}
				SweepOnto(moving, start.Centre(), direction, half, distance, colliders, seen, reach, land);
				if (to >= distance || reach < to - overlap) return;
				for (const QueriedCollider &collider : colliders)
					seen.push_back(collider.Owner.Id);
				std::sort(seen.begin(), seen.end());
				from = to;
				stretch *= 2.0f;
			}
		}

		bool Sooner(const ColliderHit &a, const ColliderHit &b) {
			return a.Distance != b.Distance ? a.Distance < b.Distance : a.Owner.Id < b.Owner.Id;
		}

		std::optional<ColliderHit> CastVolume(
			const ecs::Store &store,
			const ShapeInstance &moving,
			const core::Vector3 &motion,
			const PhysicsQueryParams &params
		) {
			std::optional<ColliderHit> nearest;
			const float distance = motion.Magnitude();
			SweepVolume<true>(store, moving, motion, params, [&](const ColliderHit &hit) {
				if (!nearest || Sooner(hit, *nearest)) nearest = hit;
				return nearest ? nearest->Distance : distance;
			});
			CountQueryHits(store, nearest ? 1 : 0);
			return nearest;
		}

		// The nearest point of one convex piece's surface, and which way out.
		struct Nearest {
			bool Found = false;
			core::Vector3 Position;
			core::Vector3 Normal;
			float Distance = std::numeric_limits<float>::max();
		};

		// The nearest surface of a solid of revolution, worked in the plane
		// through the axis: how far out, and how far up.
		Nearest OnCylinder(const core::Vector3 &point, float radius, float halfHeight) {
			const float out = std::sqrt(point.X * point.X + point.Z * point.Z);
			const core::Vector3 side = out > 0.0f ? core::Vector3{point.X / out, 0.0f, point.Z / out}
												  : core::Vector3{1.0f, 0.0f, 0.0f};
			const core::Vector3 up{0.0f, point.Y < 0.0f ? -1.0f : 1.0f, 0.0f};
			const float past = out - radius;
			const float above = std::abs(point.Y) - halfHeight;
			if (past <= 0.0f && above <= 0.0f) {
				return past > above
						   ? Nearest{true, side * radius + core::Vector3{0.0f, point.Y, 0.0f}, side, past}
						   : Nearest{true, side * out + up * halfHeight, up, above};
			}
			const core::Vector3 surface =
				side * std::min(out, radius) +
				core::Vector3{0.0f, std::clamp(point.Y, -halfHeight, halfHeight), 0.0f};
			const core::Vector3 gap = point - surface;
			const float distance = gap.Magnitude();
			return Nearest{
				true, surface, distance > 0.0f ? gap / distance : (past > above ? side : up), distance
			};
		}

		Nearest OnBox(const core::Vector3 &point, const core::Vector3 &extent) {
			const core::Vector3 surface{
				std::clamp(point.X, -extent.X, extent.X),
				std::clamp(point.Y, -extent.Y, extent.Y),
				std::clamp(point.Z, -extent.Z, extent.Z),
			};
			const core::Vector3 gap = point - surface;
			if (const float distance = gap.Magnitude(); distance > 0.0f)
				return Nearest{true, surface, gap / distance, distance};
			// Inside: the face with the least left to go. X wins a tie, then Y.
			const float left[3] = {
				extent.X - std::abs(point.X), extent.Y - std::abs(point.Y), extent.Z - std::abs(point.Z)
			};
			Nearest answer{true, point, {}, 0.0f};
			if (left[0] <= left[1] && left[0] <= left[2]) {
				answer.Normal.X = point.X < 0.0f ? -1.0f : 1.0f;
				answer.Position.X = answer.Normal.X * extent.X;
				answer.Distance = -left[0];
			} else if (left[1] <= left[2]) {
				answer.Normal.Y = point.Y < 0.0f ? -1.0f : 1.0f;
				answer.Position.Y = answer.Normal.Y * extent.Y;
				answer.Distance = -left[1];
			} else {
				answer.Normal.Z = point.Z < 0.0f ? -1.0f : 1.0f;
				answer.Position.Z = answer.Normal.Z * extent.Z;
				answer.Distance = -left[2];
			}
			return answer;
		}

		// Around a centre, for a sphere and for a capsule's nearest cap.
		Nearest OnBall(const core::Vector3 &point, const core::Vector3 &centre, float radius) {
			const core::Vector3 gap = point - centre;
			const float distance = gap.Magnitude();
			const core::Vector3 normal = distance > 0.0f ? gap / distance : core::Vector3{0.0f, 1.0f, 0.0f};
			return Nearest{true, centre + normal * radius, normal, distance - radius};
		}

		Nearest OnHull(const core::Vector3 &point, const collision::ConvexHull &hull) {
			// Inside every face plane: the least deep face is the nearest
			// surface, and its own projection lies on it.
			float deepest = -std::numeric_limits<float>::max();
			const collision::HullFace *face = nullptr;
			for (const collision::HullFace &each : hull.Faces) {
				const float above = each.Normal.Dot(point) - each.Offset;
				if (above > deepest) {
					deepest = above;
					face = &each;
				}
			}
			if (face == nullptr) return Nearest{};
			if (deepest <= 0.0f) return Nearest{true, point - face->Normal * deepest, face->Normal, deepest};

			Nearest answer;
			for (const collision::HullFace &each : hull.Faces) {
				if (each.Normal.Dot(point) - each.Offset <= 0.0f) continue;
				const auto corner = [&](uint32_t at) {
					return hull.Points[hull.Loops[each.FirstIndex + at]];
				};
				for (uint32_t at = 2; at < each.IndexCount; at++) {
					const core::Vector3 surface =
						core::math::triangles::ClosestPoint(point, {corner(0), corner(at - 1), corner(at)});
					const float distance = (point - surface).Magnitude();
					if (distance < answer.Distance)
						answer = Nearest{
							true,
							surface,
							distance > 0.0f ? (point - surface) / distance : each.Normal,
							distance
						};
				}
			}
			return answer;
		}

		Nearest OnMesh(const core::Vector3 &point, const collision::TriangleMesh &mesh, float radius) {
			Nearest answer;
			const core::AABB box = core::AABB::FromCentre(point, core::Vector3{radius, radius, radius});
			for (const uint32_t index : TrianglesIn(mesh, box)) {
				const auto corners = mesh.TriangleAt(index);
				const core::Vector3 surface =
					core::math::triangles::ClosestPoint(point, {corners.A, corners.B, corners.C});
				const float distance = (point - surface).Magnitude();
				if (distance >= answer.Distance) continue;
				core::Vector3 normal = (corners.B - corners.A).Cross(corners.C - corners.A).Unit();
				if (normal.Dot(point - surface) < 0.0f) normal = normal * -1.0f;
				answer =
					Nearest{true, surface, distance > 0.0f ? (point - surface) / distance : normal, distance};
			}
			return answer;
		}

		std::optional<SurfacePoint>
		NearestOn(const QueriedCollider &collider, const core::Vector3 &point, float radius) {
			const ShapeInstance &shape = collider.Shape;
			const core::Vector3 local = ToLocalPoint(shape.Frame, point);
			Nearest nearest;
			bool exact = true;
			switch (shape.Shape) {
			case scene::ShapeKind::Box:
				nearest = OnBox(local, shape.Extent);
				break;
			case scene::ShapeKind::Sphere:
				nearest = OnBall(local, core::Vector3::Zero, shape.Extent.X);
				break;
			case scene::ShapeKind::Cylinder:
				nearest = OnCylinder(local, shape.Extent.X, shape.Extent.Y);
				break;
			case scene::ShapeKind::Capsule:
				nearest = OnBall(
					local,
					core::Vector3{0.0f, std::clamp(local.Y, -shape.Extent.Y, shape.Extent.Y), 0.0f},
					shape.Extent.X
				);
				break;
			case scene::ShapeKind::Hull:
				nearest = OnHull(local, *shape.Hull);
				break;
			case scene::ShapeKind::Mesh:
				// A soup has no inside, so this is never negative.
				nearest = OnMesh(local, *shape.Mesh, radius);
				break;
			case scene::ShapeKind::Compound:
				// Inside the union the true surface may lie past a seam between
				// two hulls, so the depth there is the least it can be.
				for (const collision::ConvexHull &hull : shape.Compound->Hulls) {
					const Nearest piece = OnHull(local, hull);
					if (piece.Found && piece.Distance < nearest.Distance) nearest = piece;
				}
				exact = nearest.Distance >= 0.0f;
				break;
			}
			if (!nearest.Found || !(nearest.Distance <= radius)) return std::nullopt;
			return SurfacePoint{
				collider.Owner,
				shape.Frame.PointToWorldSpace(nearest.Position),
				shape.Frame.VectorToWorldSpace(nearest.Normal),
				nearest.Distance,
				exact,
			};
		}

		// Each request owns an equal slice of what the caller provided, so an
		// answer lands in the same place whichever thread worked it out.
		template <class Result, class Ask>
		void AnswerInSlices(
			size_t requests, std::span<Result> found, std::span<QueryRange> ranges, size_t grain, Ask &&ask
		) {
			const size_t count = std::min(requests, ranges.size());
			const size_t room = count == 0 ? 0 : found.size() / count;
			parallel::Jobs::For(count, grain, [&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					const spatial::QueryResult result = ask(at, found.subspan(at * room, room));
					ranges[at] = QueryRange{at * room, result.Written, result.Overflowed};
				}
			});
		}
	}

	bool ShapesTouch(const ShapeInstance &convex, const ShapeInstance &other) {
		if (other.Shape != scene::ShapeKind::Mesh) return ContactBetween(convex, other).Touching;
		collision::ConvexHull triangle;
		for (const uint32_t index :
			 TrianglesIn(*other.Mesh, ToLocalBounds(other.Frame, ShapeReach(convex)))) {
			FillTriangleHull(*other.Mesh, index, triangle);
			const ShapeInstance placed{
				other.Frame, core::Vector3::Zero, scene::ShapeKind::Hull, &triangle, nullptr
			};
			if (ContactBetween(convex, placed).Touching) return true;
		}
		return false;
	}

	spatial::QueryResult OverlapBox(
		const ecs::Store &store,
		const core::AABB &box,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found
	) {
		return OverlapVolume(
			store,
			ShapeInstance{core::CFrame{box.Centre()}, box.Size() * 0.5f, scene::ShapeKind::Box},
			params,
			found
		);
	}

	spatial::QueryResult OverlapOrientedBox(
		const ecs::Store &store,
		const core::CFrame &frame,
		const core::Vector3 &halfExtent,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found
	) {
		return OverlapVolume(store, ShapeInstance{frame, halfExtent, scene::ShapeKind::Box}, params, found);
	}

	spatial::QueryResult OverlapSphere(
		const ecs::Store &store,
		const core::Vector3 &centre,
		float radius,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found
	) {
		return OverlapVolume(
			store,
			ShapeInstance{core::CFrame{centre}, {radius, radius, radius}, scene::ShapeKind::Sphere},
			params,
			found
		);
	}

	spatial::QueryResult OverlapShape(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &frame,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found
	) {
		return OverlapVolume(store, QueryVolume(store, collider, frame), params, found);
	}

	std::optional<ColliderHit> ShapeCast(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &motion,
		const PhysicsQueryParams &params
	) {
		return CastVolume(store, QueryVolume(store, collider, from), motion, params);
	}

	spatial::QueryResult ShapeCastAll(
		const ecs::Store &store,
		const scene::Collider &collider,
		const core::CFrame &from,
		const core::Vector3 &motion,
		const PhysicsQueryParams &params,
		std::span<ColliderHit> hits
	) {
		static thread_local std::vector<ColliderHit> all;
		all.clear();
		const float distance = motion.Magnitude();
		SweepVolume<false>(
			store, QueryVolume(store, collider, from), motion, params, [&](const ColliderHit &hit) {
				all.push_back(hit);
				return distance;
			}
		);
		spatial::QueryResult result;
		const size_t room = std::min<size_t>(hits.size(), params.MaximumResults);
		result.Written = std::min(all.size(), room);
		result.Overflowed = all.size() > room;
		std::partial_sort_copy(
			all.begin(),
			all.end(),
			hits.begin(),
			hits.begin() + static_cast<std::ptrdiff_t>(result.Written),
			Sooner
		);
		CountQueryHits(store, result.Written);
		return result;
	}

	std::optional<SurfacePoint> ClosestSurface(
		const ecs::Store &store, const core::Vector3 &point, float radius, const PhysicsQueryParams &params
	) {
		if (!Finite(point) || !std::isfinite(radius) || radius < 0.0f) return std::nullopt;
		static thread_local std::vector<QueriedCollider> colliders;
		GatherQueried(
			store,
			core::AABB::FromCentre(point, core::Vector3{radius, radius, radius}),
			core::Vector3::Zero,
			params,
			colliders
		);
		std::optional<SurfacePoint> nearest;
		for (const QueriedCollider &collider : colliders) {
			const std::optional<SurfacePoint> found = NearestOn(collider, point, radius);
			if (found && (!nearest || found->SignedDistance < nearest->SignedDistance)) nearest = found;
		}
		CountQueryHits(store, nearest ? 1 : 0);
		return nearest;
	}

	std::optional<SurfacePoint>
	ClosestPointOn(const ecs::Store &store, ecs::Entity collider, const core::Vector3 &point) {
		const auto *placed = store.Get<scene::Transform>(collider);
		const auto *shape = store.Get<scene::Collider>(collider);
		if (placed == nullptr || shape == nullptr || !Finite(point)) return std::nullopt;
		const ShapeInstance volume = QueryVolume(store, *shape, placed->Frame);
		// Far enough to reach the far corner of a soup from anywhere.
		const core::AABB reach = ShapeReach(volume);
		return NearestOn(
			QueriedCollider{collider, volume},
			point,
			(point - reach.Centre()).Magnitude() + reach.Size().Magnitude()
		);
	}

	std::optional<ColliderSurface>
	SurfaceAt(const ecs::Store &store, const core::Vector3 &point, const PhysicsQueryParams &params) {
		// A point read off a hit lies on the surface give or take rounding.
		constexpr float ON_SURFACE = 0.01f;
		const std::optional<SurfacePoint> nearest = ClosestSurface(store, point, ON_SURFACE, params);
		if (!nearest) return std::nullopt;
		return ColliderSurface{nearest->Owner, SurfaceOfCollider(store, nearest->Owner, params.Root)};
	}

	void RaycastBatch(
		const ecs::Store &store,
		std::span<const RaycastRequest> rays,
		const PhysicsQueryParams &params,
		std::span<std::optional<ColliderHit>> hits
	) {
		const size_t count = std::min(rays.size(), hits.size());
		// Each slot is written by the one range that owns it, so the answers are
		// the same bytes whether the pool split the batch or the caller ran it.
		parallel::Jobs::For(count, RAYCAST_GRAIN, [&](size_t begin, size_t end) {
			for (size_t at = begin; at < end; at++)
				hits[at] = Raycast(store, rays[at].Ray, rays[at].MaxDistance, params);
		});
	}

	void RaycastAllBatch(
		const ecs::Store &store,
		std::span<const RaycastRequest> rays,
		const PhysicsQueryParams &params,
		std::span<ColliderHit> hits,
		std::span<QueryRange> ranges
	) {
		AnswerInSlices(
			rays.size(), hits, ranges, RAYCAST_GRAIN, [&](size_t at, std::span<ColliderHit> slice) {
				return RaycastAll(store, rays[at].Ray, rays[at].MaxDistance, params, slice);
			}
		);
	}

	void ShapeCastBatch(
		const ecs::Store &store,
		std::span<const ShapeCastRequest> casts,
		const PhysicsQueryParams &params,
		std::span<std::optional<ColliderHit>> hits
	) {
		const size_t count = std::min(casts.size(), hits.size());
		parallel::Jobs::For(count, SHAPE_QUERY_GRAIN, [&](size_t begin, size_t end) {
			for (size_t at = begin; at < end; at++)
				hits[at] = ShapeCast(store, casts[at].Shape, casts[at].From, casts[at].Motion, params);
		});
	}

	void OverlapBatch(
		const ecs::Store &store,
		std::span<const OverlapRequest> volumes,
		const PhysicsQueryParams &params,
		std::span<ecs::Entity> found,
		std::span<QueryRange> ranges
	) {
		AnswerInSlices(
			volumes.size(), found, ranges, SHAPE_QUERY_GRAIN, [&](size_t at, std::span<ecs::Entity> slice) {
				return OverlapShape(store, volumes[at].Shape, volumes[at].Frame, params, slice);
			}
		);
	}
}
