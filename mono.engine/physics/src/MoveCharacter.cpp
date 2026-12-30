#include "ConvexQuery.hpp"
#include "ShapeSupport.hpp"
#include "SolidShapes.hpp"
#include "StandingMoves.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/content/FittedShapes.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <span>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using core::Vector3;

		// The most solid colliders one move considers. A character's envelope
		// holds a floor, a few walls and its neighbours; past this the move is
		// reported incomplete rather than silently missing a wall.
		constexpr size_t MAXIMUM_MOVE_SHAPES = 64;

		// What a character counts as weighing when it shoves a dynamic body, in
		// kilograms: a body this heavy takes half of the push.
		constexpr float CHARACTER_PUSH_MASS = 10.0f;

		// How far above walkable ground a grounded capsule rests, in metres.
		// Small enough to read as standing on it, large enough that a level
		// sweep across the floor does not start touching it.
		constexpr float GROUND_CONTACT_OFFSET = SWEEP_RESTING;

		// Vertical speed above which the capsule counts as rising, so it is not
		// snapped back onto what it just left.
		constexpr float RISING_SPEED = 0.01f;

		// How much a step's landing may exceed `StepHeight`, for a ledge exactly
		// that tall measured from feet resting `GROUND_CONTACT_OFFSET` above the
		// floor.
		constexpr float STEP_TOLERANCE = 0.01f;

		// The probe that reads the face under a ledge's edge: a small sphere
		// dropped from just above the edge and a little inside it.
		constexpr float EDGE_PROBE_RADIUS = 0.01f;
		constexpr float EDGE_PROBE_HEIGHT = 0.05f;
		constexpr float EDGE_PROBE_INSET = 0.03f;

		// How near a shape's bound the probe may pass and still ask the shape: well past
		// what a sweep calls a touch.
		constexpr float EDGE_PROBE_ROOM = 0.01f;

		// A contact normal whose Y reaches this is upright, and `StoodOn` has
		// no better face to find. Within 1e-6 is a tilt of 0.08 degrees, far
		// inside any walkable slope.
		constexpr float UPRIGHT_NORMAL_Y = 1.0f - 1e-6f;

		// How far from `GROUND_CONTACT_OFFSET` a resting capsule may sit before
		// the snap moves it, in metres.
		constexpr float SETTLE_TOLERANCE = 1e-4f;

		// A gap below this is a touch. Halfway to where a capsule rests, because the
		// gap to a floor hundreds of metres wide is measured to tenths of a millimetre.
		constexpr float TOUCHING_GAP = GROUND_CONTACT_OFFSET * 0.5f;

		// Travel shorter than this is no travel, in metres.
		constexpr float MOVE_EPSILON = 1e-5f;

		// How far below a body in the air the faces that may hold or guide it are
		// looked for, in skins: a move leaves up to two between it and a steep face.
		constexpr float HOLD_REACH = 3.0f;

		// How near two upright capsules' axes are to count as one axis, in metres.
		constexpr float SHARED_AXIS = 0.01f;

		// A speed or a length below this share of the whole is a zero that was turned.
		constexpr float TURNED_ZERO = 1e-6f;

		// The radius of the core segment a touching contact is measured from.
		// Not zero, so the support function keeps a direction to answer with.
		constexpr float CORE_RADIUS = 1e-3f;

		// The capsule `collider` moves as: its own shape, or for any other kind
		// the upright capsule round it.
		struct Capsule {
			float Radius = 0.0f;
			float HalfSegment = 0.0f;

			float FeetOffset() const {
				return Radius + HalfSegment;
			}
		};

		Capsule CapsuleOf(const scene::Collider &collider) {
			if (collider.Shape == scene::ShapeKind::Capsule)
				return {std::max(collider.Extent.X, 0.0f), std::max(collider.Extent.Y, 0.0f)};
			const float radius = std::max({collider.Extent.X, collider.Extent.Z, 0.0f});
			return {radius, std::max(collider.Extent.Y - radius, 0.0f)};
		}

		// Shapes gathered once for the move, each with its bound so a sweep
		// skips what its own envelope cannot reach.
		struct Gathered {
			std::array<SolidShape, MAXIMUM_MOVE_SHAPES> Shapes;
			std::array<core::AABB, MAXIMUM_MOVE_SHAPES> Bounds;
			size_t Count = 0;
		};

		// The earliest blocking surface along one sweep.
		struct SweepHit {
			bool Hit = false;
			float Distance = 0.0f;
			Vector3 Normal;
			ecs::Entity Owner;
			// Which gathered shape was hit.
			size_t Shape = 0;
		};

		Vector3 Horizontal(const Vector3 &value) {
			return Vector3{value.X, 0.0f, value.Z};
		}

		// How high `point` is over the top face of `solid`, when `solid` is a
		// box with a face looking exactly up and `point` is straight over that
		// face's inside. Nothing otherwise.
		//
		// Every move of a character on a floor box asks this: the ground sweep
		// and its normal. Here it is a subtraction; through GJK it was three
		// distance searches against the box, most of a walking crowd's step.
		std::optional<float> HeightOverTop(const ShapeInstance &solid, const Vector3 &point) {
			if (solid.Shape != scene::ShapeKind::Box) return std::nullopt;
			const float half[3] = {solid.Extent.X, solid.Extent.Y, solid.Extent.Z};
			size_t up = 3;
			for (size_t axis = 0; axis < 3; ++axis) {
				const Vector3 &direction = solid.Axis[axis];
				if (direction.X == 0.0f && direction.Z == 0.0f && std::abs(direction.Y) == 1.0f) up = axis;
			}
			if (up == 3) return std::nullopt;
			const Vector3 local = point - solid.Frame.Position;
			for (size_t axis = 0; axis < 3; ++axis) {
				if (axis == up) continue;
				if (!(std::abs(local.Dot(solid.Axis[axis])) < half[axis])) return std::nullopt;
			}
			return local.Y - half[up];
		}

		// Removes the part of `value` that drives into `plane`.
		Vector3 Clip(const Vector3 &value, const Vector3 &plane) {
			const float into = value.Dot(plane);
			return into < 0.0f ? value - plane * into : value;
		}

		// The steep faces one move has met.
		struct Planes {
			std::array<Vector3, MAXIMUM_CHARACTER_SLIDES> Normals;
			size_t Count = 0;

			void Add(const Vector3 &normal) {
				if (Count < Normals.size()) Normals[Count++] = normal;
			}

			// The nearest thing to `value` that drives into none of them: `value`
			// itself, along one plane, along the crease of two, or nothing.
			//
			// Taking the planes off one after the other instead goes to and fro
			// between two that meet at a blunt angle, and a body in a hollow of a
			// slope stops for want of a way it has.
			Vector3 Along(const Vector3 &value) const {
				const float slack = 1e-4f * value.Magnitude();
				const auto free = [&](const Vector3 &way) {
					for (size_t index = 0; index < Count; ++index)
						if (way.Dot(Normals[index]) < -slack) return false;
					return true;
				};
				if (free(value)) return value;
				Vector3 best;
				const auto consider = [&](const Vector3 &way) {
					if (way.MagnitudeSquared() > best.MagnitudeSquared() && free(way)) best = way;
				};
				for (size_t index = 0; index < Count; ++index)
					consider(Clip(value, Normals[index]));
				for (size_t first = 0; first < Count; ++first)
					for (size_t second = first + 1; second < Count; ++second) {
						const Vector3 crease = Normals[first].Cross(Normals[second]);
						const float length = crease.Magnitude();
						if (length > MOVE_EPSILON) consider(crease * (value.Dot(crease) / (length * length)));
					}
				return best;
			}
		};

		// The level direction out of a face, or none from one that lies level.
		Vector3 LevelOut(const Vector3 &normal) {
			const Vector3 flat = Horizontal(normal);
			return flat.Magnitude() > MOVE_EPSILON ? flat.Unit() : Vector3{};
		}

		// What a capsule let down a little comes to touch.
		struct Rest {
			bool Touching = false;
			Vector3 Position;
			// What is left of the drop that the faces allow, nothing when they hold
			// the capsule.
			Vector3 Down;
			// The face it lies on, or straight up where it is held.
			Vector3 Normal{0.0f, 1.0f, 0.0f};
			ecs::Entity Owner;
		};

		class Mover {
		  public:
			Mover(const Gathered &world, const Capsule &capsule, ecs::Entity self)
				: World(world), Shape(capsule), Self(self) {}

			// The capsule placed at `position`, upright whatever the body's yaw.
			ShapeInstance At(const Vector3 &position) const {
				return ShapeInstance{
					CFrame(position),
					Vector3{Shape.Radius, Shape.HalfSegment, Shape.Radius},
					scene::ShapeKind::Capsule
				};
			}

			// The sphere that rounds the capsule's base, for a capsule at
			// `position`. What stands on the ground, and what a downward sweep
			// asks about.
			ShapeInstance Base(const Vector3 &position) const {
				return ShapeInstance{
					CFrame(position - Vector3{0.0f, Shape.HalfSegment, 0.0f}),
					Vector3{Shape.Radius, Shape.Radius, Shape.Radius},
					scene::ShapeKind::Sphere
				};
			}

			// The first surface the capsule meets moving from `position` by
			// `motion`. A surface the capsule starts touching only counts when
			// the motion drives into it, so a body resting against a wall can
			// still walk away from it or along it. `base` sweeps only the
			// sphere at the bottom: a drop onto the ground, where a sweep of
			// the whole capsule past a ledge's edge can miss the edge.
			SweepHit Sweep(const Vector3 &position, const Vector3 &motion, bool base = false) const {
				SweepHit answer;
				const float length = motion.Magnitude();
				if (!(length > MOVE_EPSILON)) return answer;
				const ShapeInstance moving = base ? Base(position) : At(position);
				const core::AABB from = ShapeReach(moving);
				const core::AABB to{from.Minimum + motion, from.Maximum + motion};
				const core::AABB envelope = from.Union(to);
				for (size_t index = 0; index < World.Count; ++index) {
					if (!envelope.Overlaps(World.Bounds[index])) continue;
					const SolidShape &solid = World.Shapes[index];
					ConvexSweep hit;
					Vector3 normal;
					if (!DropOntoTop(moving, motion, solid.Shape, hit)) {
						hit = SweepConvex(moving, motion, solid.Shape);
						if (!hit.Hit) continue;
						// A sweep stops a hair short of the surface, where its
						// closest points are too near to give a direction; the
						// normal is measured again from where the capsule stopped.
						// A mesh triangle's own plane is already right.
						normal = hit.Normal;
						if (solid.Shape.Shape != scene::ShapeKind::Mesh)
							normal = Outward(position + motion * hit.Fraction, solid.Shape, normal);
					} else if (!hit.Hit) {
						continue;
					} else {
						normal = Vector3{0.0f, 1.0f, 0.0f};
					}
					// A surface met at the start that the motion runs along or away
					// from does not block it: a capsule resting on a floor walks.
					if (hit.Fraction * length <= GROUND_CONTACT_OFFSET &&
						motion.Dot(normal) >= -SWEEP_TANGENT * length)
						continue;
					const float distance = hit.Fraction * length;
					// Shapes are in entity order, so a strict compare keeps the
					// lower id on a tie.
					if (answer.Hit && !(distance < answer.Distance)) continue;
					answer = SweepHit{true, distance, normal, solid.Owner, index};
				}
				return answer;
			}

			// The sweep of the sphere `moving` straight down onto the top of the
			// box `solid`, answered as conservative advancement answers it
			// against a plane: a touch within `SWEEP_SKIN` at once, otherwise at
			// the gap. Its normal is the face's, which `Outward` would measure,
			// so `hit.Normal` is left unset.
			//
			// @return `false` when this is not that case (another shape, a
			// motion with any sideways part, a base not over the face's inside
			// or already in it); `SweepConvex` answers then.
			bool DropOntoTop(
				const ShapeInstance &moving,
				const Vector3 &motion,
				const ShapeInstance &solid,
				ConvexSweep &hit
			) const {
				if (moving.Shape != scene::ShapeKind::Sphere || motion.X != 0.0f || motion.Z != 0.0f ||
					!(motion.Y < 0.0f))
					return false;
				// The sphere's centre is the core segment's foot, which `Outward`
				// measures from: still a radius over the face where the sweep
				// stops, so its answer is the face's.
				const std::optional<float> over = HeightOverTop(solid, moving.Frame.Position);
				if (!over || !(*over >= moving.Extent.X) || !(moving.Extent.X - CORE_RADIUS > MOVE_EPSILON))
					return false;
				const float gap = *over - moving.Extent.X;
				const float length = -motion.Y;
				hit = ConvexSweep{};
				if (gap <= SWEEP_SKIN) {
					hit.Hit = true;
					hit.Fraction = 0.0f;
				} else if (gap <= length) {
					hit.Hit = true;
					hit.Fraction = gap / length;
				}
				return true;
			}

			// Which way `shape` pushes a capsule at `position` that touches it.
			// Touching closest points coincide and give no direction, so the
			// answer is measured from the capsule's core segment, which stays a
			// radius inside; only a capsule buried past its core falls back to
			// the overlap's own direction.
			Vector3
			Outward(const Vector3 &position, const ShapeInstance &shape, const Vector3 &fallback) const {
				const ShapeInstance core{
					CFrame(position),
					Vector3{CORE_RADIUS, Shape.HalfSegment, CORE_RADIUS},
					scene::ShapeKind::Capsule
				};
				const ConvexSeparation apart = ClosestPoints(core, shape);
				if (!apart.Overlapping && apart.Distance > MOVE_EPSILON)
					return (apart.OnFirst - apart.OnSecond) * (1.0f / apart.Distance);
				const ConvexPenetration overlap = PenetrationBetween(At(position), shape);
				if (overlap.Overlapping && overlap.Normal.MagnitudeSquared() > 0.5f)
					return overlap.Normal * -1.0f;
				return fallback;
			}

			// The surface a capsule resting at `position` with a contact of
			// normal `normal` stands on. A rounded base on a ledge's edge meets
			// the edge with a tilted normal; the face the edge belongs to is
			// found by a small probe dropped just inside the edge. Returns the
			// contact's own normal when there is no edge to look past.
			Vector3 StoodOn(const Vector3 &position, const Vector3 &normal) const {
				if (!(normal.Y > 0.0f)) return normal;
				// A contact within rounding of upright is already the most upright
				// face there is, so the probe's two convex queries are skipped.
				// Every step of a crowd walking on flat ground lands here.
				if (normal.Y >= UPRIGHT_NORMAL_Y) return normal;
				const Vector3 base =
					position - Vector3{0.0f, Shape.HalfSegment, 0.0f} - normal * Shape.Radius;
				const Vector3 inward = Horizontal(normal) * -EDGE_PROBE_INSET;
				const Vector3 from = base + inward + Vector3{0.0f, EDGE_PROBE_HEIGHT, 0.0f};
				const ShapeInstance probe{
					CFrame(from),
					Vector3{EDGE_PROBE_RADIUS, EDGE_PROBE_RADIUS, EDGE_PROBE_RADIUS},
					scene::ShapeKind::Sphere
				};
				const Vector3 drop{0.0f, -2.0f * EDGE_PROBE_HEIGHT, 0.0f};
				const core::AABB started = ShapeReach(probe);
				const Vector3 room{EDGE_PROBE_ROOM, EDGE_PROBE_ROOM, EDGE_PROBE_ROOM};
				const core::AABB passed{started.Minimum + drop - room, started.Maximum + room};
				float best = 2.0f;
				Vector3 found = normal;
				for (size_t index = 0; index < World.Count; ++index) {
					// A mesh has a finer index of its own.
					if (World.Shapes[index].Shape.Shape != scene::ShapeKind::Mesh &&
						!passed.Overlaps(World.Bounds[index]))
						continue;
					const ConvexSweep hit = SweepConvex(probe, drop, World.Shapes[index].Shape);
					// A probe that starts inside a solid is reading the wrong face.
					if (!hit.Hit || !(hit.Fraction > 0.0f) || !(hit.Fraction < best)) continue;
					best = hit.Fraction;
					// A mesh triangle's own plane is the face; anything else is
					// measured again below.
					found =
						World.Shapes[index].Shape.Shape == scene::ShapeKind::Mesh ? hit.Normal : Vector3{};
					if (World.Shapes[index].Shape.Shape != scene::ShapeKind::Mesh) {
						// Measured from a probe radius back up the drop, where the
						// closest points are far enough apart to give a direction.
						const ConvexSeparation apart = ClosestPoints(
							ShapeInstance{
								CFrame(from + drop * hit.Fraction + Vector3{0.0f, EDGE_PROBE_RADIUS, 0.0f}),
								Vector3{EDGE_PROBE_RADIUS, EDGE_PROBE_RADIUS, EDGE_PROBE_RADIUS},
								scene::ShapeKind::Sphere
							},
							World.Shapes[index].Shape
						);
						if (!apart.Overlapping && apart.Distance > MOVE_EPSILON)
							found = (apart.OnFirst - apart.OnSecond) * (1.0f / apart.Distance);
					}
				}
				return found.Y > normal.Y ? found : normal;
			}

			// The exact height of a capsule at `position` above the shape a
			// sweep `hit` from there, or `fallback` when it cannot be measured
			// (the shapes touch, or it is a mesh). A sweep stops anywhere inside
			// its skin of the surface, and over a large shape a little past it;
			// this is what lets a resting capsule settle to the same height
			// every tick.
			//
			// A box is measured in closed form from `position` itself: GJK
			// over a floor a kilometre wide carries that size into its
			// rounding, tenths of a millimetre that moved a resting body every
			// tick.
			float Height(const Vector3 &position, const SweepHit &hit, float fallback) const {
				const SolidShape &solid = World.Shapes[hit.Shape];
				if (solid.Shape.Shape == scene::ShapeKind::Mesh) return fallback;
				const ShapeInstance base = Base(position);
				if (solid.Shape.Shape == scene::ShapeKind::Box) {
					const Vector3 local = solid.Shape.Frame.PointToObjectSpace(base.Frame.Position);
					const Vector3 &half = solid.Shape.Extent;
					const Vector3 clamped{
						std::clamp(local.X, -half.X, half.X),
						std::clamp(local.Y, -half.Y, half.Y),
						std::clamp(local.Z, -half.Z, half.Z)
					};
					const float distance = (local - clamped).Magnitude() - Shape.Radius;
					return distance > 0.0f ? distance : fallback;
				}
				const Vector3 rest{position.X, position.Y - hit.Distance, position.Z};
				const ConvexSeparation apart = ClosestPoints(Base(rest), solid.Shape);
				return apart.Overlapping ? fallback : hit.Distance + apart.Distance;
			}

			// The push out of an upright capsule that shares this one's axis, as
			// two people put down on one spawn do. There is no nearest side to
			// leave by, and an answer that is the same for both would keep them
			// together, so the pair's ids choose a level direction and each of
			// the two goes its own way along it. Nothing when the axes are apart
			// or one stands on the other.
			std::optional<Vector3> OutOfAxis(const Vector3 &position, const SolidShape &solid) const {
				if (solid.Shape.Shape != scene::ShapeKind::Capsule) return std::nullopt;
				if (!(std::abs(solid.Shape.Axis[1].Y) >= UPRIGHT_NORMAL_Y)) return std::nullopt;
				const Vector3 gap = position - solid.Shape.Frame.Position;
				if (Horizontal(gap).Magnitude() > SHARED_AXIS ||
					std::abs(gap.Y) >= Shape.HalfSegment + solid.Shape.Extent.Y)
					return std::nullopt;
				const uint64_t low = std::min(Self.Id, solid.Owner.Id);
				const uint64_t high = std::max(Self.Id, solid.Owner.Id);
				// The golden angle keeps the directions of neighbouring pairs apart.
				const float turn = float((low * 7 + high) % 1024) * 2.39996323f;
				const float side = Self.Id < solid.Owner.Id ? 1.0f : -1.0f;
				// Half each, because the other leaves too.
				const float reach =
					side * ((Shape.Radius + solid.Shape.Extent.X) * 0.5f + GROUND_CONTACT_OFFSET);
				return Vector3{std::cos(turn) * reach, 0.0f, std::sin(turn) * reach};
			}

			// Pushes the capsule out of anything it starts inside, which a
			// support or a neighbour moving into it can cause, and off a level
			// floor it touches, which a pose from the wire does: feet put on a floor
			// to the bit have a level sweep that, at some places, never leaves the
			// start.
			// Meshes have no depth to measure and are left to the sweeps.
			Vector3 Depenetrate(Vector3 position) const {
				for (int pass = 0; pass < 2; ++pass) {
					bool moved = false;
					for (size_t index = 0; index < World.Count; ++index) {
						const SolidShape &solid = World.Shapes[index];
						if (solid.Shape.Shape == scene::ShapeKind::Mesh) continue;
						if (!ShapeReach(At(position)).Overlaps(World.Bounds[index])) continue;
						if (const std::optional<Vector3> apart = OutOfAxis(position, solid)) {
							position = position + *apart;
							moved = true;
							continue;
						}
						// Measured from the core segment, a radius inside the
						// surface: a clean distance whenever the capsule is only
						// shallowly in, which is the case this is for.
						const ShapeInstance core{
							CFrame(position),
							Vector3{CORE_RADIUS, Shape.HalfSegment, CORE_RADIUS},
							scene::ShapeKind::Capsule
						};
						const ConvexSeparation apart = ClosestPoints(core, solid.Shape);
						if (!apart.Overlapping) {
							const float depth = Shape.Radius - CORE_RADIUS - apart.Distance;
							if (!(depth > -TOUCHING_GAP) || !(apart.Distance > MOVE_EPSILON)) continue;
							const Vector3 out = (apart.OnFirst - apart.OnSecond) * (1.0f / apart.Distance);
							// Between two steep faces a push off each would walk a body along.
							if (!(depth > 0.0f) && !(out.Y >= UPRIGHT_NORMAL_Y)) continue;
							position = position + out * (depth + GROUND_CONTACT_OFFSET);
							moved = true;
							continue;
						}
						const ConvexPenetration overlap = PenetrationBetween(At(position), solid.Shape);
						if (!overlap.Overlapping || !(overlap.Depth > GROUND_CONTACT_OFFSET)) continue;
						position = position - overlap.Normal * (overlap.Depth + GROUND_CONTACT_OFFSET);
						moved = true;
					}
					if (!moved) break;
				}
				return position;
			}

			// Where a capsule let down from `position` by `reach` comes to touch steep
			// faces, whose normals rise less than `walkableY`, and which way they let
			// it go on down. Nothing when ground to stand on comes first.
			Rest RestAt(Vector3 position, float reach, float walkableY) const {
				Rest rest;
				Planes faces;
				Vector3 drop{0.0f, -reach, 0.0f};
				for (size_t slide = 0; slide < MAXIMUM_CHARACTER_SLIDES; ++slide) {
					const float length = drop.Magnitude();
					const SweepHit hit = Sweep(position, drop);
					// Free to fall, or to slide on down the faces it met.
					if (!hit.Hit || (slide == 0 && hit.Normal.Y >= walkableY)) return rest;
					const float moved = hit.Distance - GROUND_CONTACT_OFFSET;
					if (moved > SETTLE_TOLERANCE) {
						position = position + drop * (moved / length);
						drop = drop * (1.0f - moved / length);
					}
					faces.Add(hit.Normal);
					drop = faces.Along(drop);
					rest.Touching = true;
					rest.Position = position;
					rest.Owner = hit.Owner;
					rest.Down = drop;
					// The plane that holds the way down, as upright as it can be.
					const float left = drop.Magnitude();
					const Vector3 way = left > MOVE_EPSILON ? drop / left : Vector3{};
					rest.Normal = (Vector3{0.0f, 1.0f, 0.0f} - way * way.Y).Unit();
					if (!(left > MOVE_EPSILON)) break;
				}
				return rest;
			}

			const Gathered &World;
			Capsule Shape;
			ecs::Entity Self;
		};

		// The support's velocity at `point`: its linear velocity plus its spin
		// about its centre, with its turn about `up`. Zero for a support that is gone or
		// still.
		Vector3 SupportVelocityAt(
			const ecs::Store &store,
			ecs::Entity support,
			const Vector3 &point,
			const Vector3 &up,
			float &yawRate
		) {
			yawRate = 0.0f;
			if (support == ecs::NULL_ENTITY || !store.Alive(support)) return {};
			const scene::Motion *motion = store.Get<scene::Motion>(support);
			const scene::Transform *placed = store.Get<scene::Transform>(support);
			if (motion == nullptr || placed == nullptr) return {};
			yawRate = motion->Angular.Dot(up);
			return motion->Linear + motion->Angular.Cross(point - placed->Frame.Position);
		}

		void RecordHit(const ecs::Store &store, CharacterMoveResult &result, const SweepHit &hit) {
			if (result.HitCount == MAXIMUM_CHARACTER_HITS) return;
			const bool climbable =
				scene::ActiveAffordance(store, hit.Owner, scene::AuthoredAffordanceKind::Climbable) !=
				nullptr;
			result.Hits[result.HitCount++] = CharacterHit{hit.Owner, hit.Normal, climbable};
		}
	}

	namespace {
		// What a move is made with, worked out once from its parameters.
		struct Going {
			Capsule Shape;
			float Skin = 0.0f;
			float StepHeight = 0.0f;
			float SnapDistance = 0.0f;
			float Hover = 0.0f;
			float Slope = 0.0f;
			bool WasGrounded = false;
		};

		// The move itself, of a capsule that stands along +Y at `from` in the space of
		// `world`. Fills the velocity, the ground and the hits of `result`.
		//
		// @return Where the capsule's body ends.
		Vector3 Resolve(
			const ecs::Store &store,
			ecs::Entity body,
			Gathered &world,
			const Vector3 &from,
			const Vector3 &velocity,
			Vector3 travel,
			const Going &going,
			CharacterMoveResult &result
		) {
			const Capsule &capsule = going.Shape;
			const float skin = going.Skin;
			const float stepHeight = going.StepHeight;
			const float snapDistance = going.SnapDistance;
			const float slope = going.Slope;
			const bool wasGrounded = going.WasGrounded;
			float hover = going.Hover;
			const float walkableY = std::cos(slope) - 1e-4f;
			const auto walkable = [walkableY](const Vector3 &normal) { return normal.Y >= walkableY; };
			for (size_t index = 0; index < world.Count; ++index)
				world.Bounds[index] = ShapeReach(world.Shapes[index].Shape);

			// A body that is to stand higher than it does is lifted first, as far as
			// what is over it lets it; the gap is then what there is room for.
			Vector3 start = from;
			if (hover > 0.0f) {
				const Mover lifting(world, capsule, body);
				const SweepHit under = lifting.Sweep(start, Vector3{0.0f, -hover, 0.0f}, true);
				if (under.Hit && hover - under.Distance > 2.0f * GROUND_CONTACT_OFFSET) {
					const float wanted = hover - under.Distance + GROUND_CONTACT_OFFSET;
					const SweepHit over = lifting.Sweep(start, Vector3{0.0f, wanted, 0.0f});
					const float lift = over.Hit ? std::clamp(over.Distance - skin, 0.0f, wanted) : wanted;
					start.Y += lift;
					hover = std::clamp(under.Distance + lift - GROUND_CONTACT_OFFSET, 0.0f, hover);
				}
			}

			// The move itself is of a capsule that reaches over the gap to the ground,
			// with its middle half the gap lower.
			const Vector3 sunk{0.0f, hover * 0.5f, 0.0f};
			const Capsule standing{capsule.Radius, std::max(capsule.HalfSegment + hover * 0.5f, 0.0f)};
			const Mover mover(world, standing, body);
			const Vector3 begun = start - sunk;
			Vector3 position = mover.Depenetrate(begun);
			Vector3 resolved = velocity;
			const bool rising = velocity.Y > RISING_SPEED;
			// The steep faces met, as they are and as walls.
			Planes faces, walls;
			// Whether `way` climbs no more than ground that can be stood on.
			const auto gentle = [&](const Vector3 &way) {
				return std::abs(way.Y) <= (std::sin(slope) + 1e-4f) * way.Magnitude();
			};

			for (size_t slide = 0; slide < MAXIMUM_CHARACTER_SLIDES; ++slide) {
				const float length = travel.Magnitude();
				if (!(length > MOVE_EPSILON)) break;
				result.Slides++;
				const SweepHit hit = mover.Sweep(position, travel);
				if (!hit.Hit) {
					position = position + travel;
					travel = {};
					break;
				}

				const Vector3 direction = travel / length;
				const float open = hit.Distance - skin;
				// A skin of travel is next to no gap before a face the travel nearly runs
				// along, so the gap is kept as well.
				const float into = std::max(-direction.Dot(hit.Normal), SWEEP_TANGENT);
				const float moved =
					std::max(0.0f, std::min(open, hit.Distance - GROUND_CONTACT_OFFSET / into));
				position = position + direction * moved;
				travel = travel * (1.0f - moved / length);
				RecordHit(store, result, hit);

				// A steep face met while on the ground is a wall: try to climb it as
				// a step first, and otherwise slide along it level so the walk does
				// not ride up it. A walkable contact that stops the capsule dead is
				// tried as a step too: that is a rounded base resting on a ledge's
				// edge, which a slide along the contact never gets over.
				const bool steep = !walkable(hit.Normal);
				const bool stuck = open <= MOVE_EPSILON;
				const bool walking = wasGrounded && !rising;
				if ((steep || stuck) && hit.Normal.Y >= 0.0f && walking) {
					const Vector3 level = Horizontal(travel);
					if (stepHeight > 0.0f && level.Magnitude() > MOVE_EPSILON) {
						const float lift = stepHeight + skin;
						const SweepHit up = mover.Sweep(position, Vector3{0.0f, lift, 0.0f});
						const float raised = up.Hit ? std::max(0.0f, up.Distance - skin) : lift;
						const Vector3 top = position + Vector3{0.0f, raised, 0.0f};
						const SweepHit ahead = mover.Sweep(top, level);
						const float forward =
							ahead.Hit ? std::max(0.0f, ahead.Distance - skin) : level.Magnitude();
						const Vector3 across = top + level.Unit() * forward;
						const float drop = raised + skin;
						const SweepHit down = mover.Sweep(across, Vector3{0.0f, -drop, 0.0f}, true);
						const float rise = raised - (down.Hit ? down.Distance : drop) + GROUND_CONTACT_OFFSET;
						const Vector3 landed =
							across -
							Vector3{0.0f, std::max(0.0f, down.Distance - GROUND_CONTACT_OFFSET), 0.0f};
						// A landing no higher than where it started is not a step, and
						// neither is one whose contact is higher than a step: a rounded
						// base resting on the edge of a taller ledge sits lower than
						// the edge, and would ride up it on the next tick.
						const float feetBefore = position.Y - standing.FeetOffset();
						const float contact =
							landed.Y - standing.HalfSegment - down.Normal.Y * capsule.Radius;
						if (forward > skin && down.Hit && walkable(mover.StoodOn(landed, down.Normal)) &&
							rise > STEP_TOLERANCE && contact - feetBefore <= stepHeight + STEP_TOLERANCE) {
							position = landed;
							travel = {};
							result.Stepped = true;
							break;
						}
					}
				}

				// Walkable ground only stops a fall. The climb up a slope is the
				// travel's, so the velocity a motor reads back does not take off, also
				// not when a jump runs into the slope. Walking up it keeps its pace.
				if (!steep) {
					// Travel that runs along the face is neither let near it nor turned by it,
					// and would end where it began. A level walk meets the top of a low ledge
					// so from its rim, where the sweep can stop a little late. A hair higher it
					// goes over.
					if (direction.Dot(hit.Normal) > -SWEEP_TANGENT) {
						const Vector3 off = hit.Normal * GROUND_CONTACT_OFFSET;
						if (!mover.Sweep(position, off).Hit) position = position + off;
					}
					const float before = travel.Magnitude();
					travel = Clip(travel, hit.Normal);
					const float after = travel.Magnitude();
					if (wasGrounded && hit.Normal.Y > 0.0f && after > MOVE_EPSILON)
						travel = travel * (before / after);
					travel = (walking ? walls : faces).Along(travel);
					if (resolved.Y < 0.0f) resolved.Y = 0.0f;
					continue;
				}

				// A body this near a face touches it all along its way, and a rounding
				// error then ends each move where it began.
				const float gap = (hit.Distance - moved) * into;
				if (gap < GROUND_CONTACT_OFFSET - SETTLE_TOLERANCE) {
					const Vector3 off = hit.Normal * (GROUND_CONTACT_OFFSET - gap);
					if (!mover.Sweep(position, off).Hit) position = position + off;
				}

				// A steep face is a wall going up and a slide coming down: a push
				// against it never lifts the body.
				const Vector3 out = hit.Normal.Y >= 0.0f ? LevelOut(hit.Normal) : hit.Normal;
				faces.Add(hit.Normal);
				walls.Add(out);
				if (!walking) {
					travel = faces.Along(Clip(travel, out));
					resolved = faces.Along(Clip(resolved, out));
					continue;
				}
				const Vector3 up = faces.Along(travel);
				travel = walls.Along(travel);
				resolved = walls.Along(resolved);
				// Between two steep faces that meet in a gentle bed, the bed is walked.
				if (!(travel.Magnitude() > MOVE_EPSILON) && gentle(up)) travel = up;
			}

			// The ground under the feet: snapped to while walking, never while
			// rising, and only stood on when walkable.
			result.GroundNormal = Vector3{0.0f, 1.0f, 0.0f};
			if (!rising && !(resolved.Y > RISING_SPEED)) {
				const float reach = skin + (wasGrounded ? snapDistance : skin);
				const SweepHit ground = mover.Sweep(position, Vector3{0.0f, -reach, 0.0f}, true);
				const Vector3 rest{position.X, position.Y - ground.Distance, position.Z};
				const Vector3 stood = ground.Hit ? mover.StoodOn(rest, ground.Normal) : Vector3{};
				if (ground.Hit && walkable(stood)) {
					// Settles onto the contact offset from either side, so a capsule
					// left touching the floor is lifted clear of it again; one already
					// resting there is not moved at all.
					const float height = mover.Height(position, ground, ground.Distance);
					if (std::abs(height - GROUND_CONTACT_OFFSET) > SETTLE_TOLERANCE)
						position.Y -= height - GROUND_CONTACT_OFFSET;
					result.Grounded = true;
					result.GroundNormal = stood;
					result.GroundEntity = ground.Owner;
					if (resolved.Y < 0.0f) resolved.Y = 0.0f;
				} else if (const Rest rest = mover.RestAt(position, HOLD_REACH * skin, walkableY);
						   rest.Touching) {
					// Nothing to stand on, but steep faces under it. Where they leave no
					// way down that is steep itself, as in a ditch, they hold the body:
					// it can walk along and jump there, and is not stuck falling.
					result.GroundNormal = rest.Normal;
					if (gentle(rest.Down)) {
						position = rest.Position;
						result.Grounded = true;
						result.GroundEntity = rest.Owner;
						if (resolved.Y < 0.0f) resolved.Y = 0.0f;
					}
				}
			}

			result.Velocity = resolved;
			// A body that did not move keeps its very bytes.
			return position == begun ? start : position + sunk;
		}

		// The shapes of `world` as a capsule at `origin` with this up sees them, where +Y
		// is up. The move then reads heights off Y however the capsule stands.
		void Turn(const Gathered &world, const Vector3 &origin, const CFrame &upright, Gathered &turned) {
			const CFrame back = upright.Inverse();
			turned.Count = world.Count;
			for (size_t index = 0; index < world.Count; ++index) {
				const SolidShape &solid = world.Shapes[index];
				CFrame near = solid.Shape.Frame;
				near.Position = near.Position - origin;
				turned.Shapes[index] = SolidShape{
					solid.Owner,
					ShapeInstance{
						back * near,
						solid.Shape.Extent,
						solid.Shape.Shape,
						solid.Shape.Hull,
						solid.Shape.Mesh,
						solid.Shape.Compound
					},
					solid.Edition
				};
			}
		}

		// `velocity` in the capsule's space. What is left of a zero after a turn there and
		// back is a zero again, or a body that stands would creep.
		Vector3 Settled(const CFrame &upright, const Vector3 &velocity) {
			const Vector3 local = upright.VectorToObjectSpace(velocity);
			const float least = std::max(velocity.Magnitude(), 1.0f) * TURNED_ZERO;
			const auto settle = [least](float value) { return std::abs(value) < least ? 0.0f : value; };
			return {settle(local.X), settle(local.Y), settle(local.Z)};
		}
	}

	CharacterMoveResult MoveCharacter(
		const ecs::Store &store,
		ecs::Entity body,
		const scene::Collider &collider,
		const CFrame &frame,
		const Vector3 &velocity,
		float seconds,
		const CharacterMoveParams &params
	) {
		ENGINE_PROFILE_CAT("physics.move-character", core::ProfileCategory::Physics);
		ENGINE_DELTA("physics.characters.move");
		CharacterMoveResult result;
		result.Frame = frame;
		result.Velocity = velocity;
		const float delta = std::isfinite(seconds) && seconds > 0.0f ? seconds : 0.0f;
		const Capsule capsule = CapsuleOf(collider);
		if (!(capsule.Radius > 0.0f)) return result;

		const float skin = capsule.Radius * CHARACTER_SKIN_FRACTION;
		const float stepHeight = std::max(params.StepHeight, 0.0f);
		const bool wasGrounded = params.GroundEntity != ecs::NULL_ENTITY;
		const float hover = std::max(params.Hover, -2.0f * capsule.HalfSegment);
		const float lowered = wasGrounded ? std::max(params.StoodHover - hover, 0.0f) : 0.0f;
		const float snapDistance = std::max(params.GroundSnapDistance, 0.0f) + lowered;
		const float slope =
			std::clamp(params.MaxSlopeAngle, 0.0f, 90.0f) * (std::numbers::pi_v<float> / 180.0f);
		// Upright along +Y the world is the capsule's own space already.
		const bool tilted = params.Up != Vector3::YAxis;
		const CFrame upright = tilted ? scene::UprightOf(params.Up) : CFrame();

		// The support's carry, measured at the feet.
		const Vector3 feet = frame.Position - params.Up * (capsule.FeetOffset() + hover);
		float yawRate = 0.0f;
		if (params.CarrySupport)
			result.SupportVelocity = SupportVelocityAt(store, params.GroundEntity, feet, params.Up, yawRate);

		const Vector3 travel = (velocity + result.SupportVelocity) * delta;

		// One gather for the whole move: the travel, a step's lift and the
		// ground probe beneath, all inside one box.
		Gathered world;
		{
			const ShapeInstance start{
				CFrame(frame.Position) * upright,
				Vector3{capsule.Radius, capsule.HalfSegment, capsule.Radius},
				scene::ShapeKind::Capsule
			};
			const core::AABB reach = ShapeReach(start);
			const float margin =
				travel.Magnitude() + stepHeight + snapDistance + HOLD_REACH * skin + std::abs(hover);
			const Vector3 grow{margin, margin, margin};
			const SolidGather gathered = GatherSolidShapes(
				store, core::AABB{reach.Minimum - grow, reach.Maximum + grow}, collider, body, world.Shapes
			);
			result.Complete = gathered.Complete;
			world.Count = gathered.Count;
		}

		// A body that stands asks this again every tick.
		const Vector3 asked = tilted ? Settled(upright, velocity) : velocity;
		const bool stands = wasGrounded && result.Complete && asked.X == 0.0f && asked.Z == 0.0f &&
							result.SupportVelocity == Vector3{} && yawRate == 0.0f;
		StandingQuestion question;
		if (stands) {
			question = StandingQuestion{
				body.Id,
				{frame.Position.X,
				 frame.Position.Y,
				 frame.Position.Z,
				 frame.QuaternionX,
				 frame.QuaternionY,
				 frame.QuaternionZ,
				 frame.QuaternionW,
				 velocity.X,
				 velocity.Y,
				 velocity.Z,
				 capsule.Radius,
				 capsule.HalfSegment,
				 delta,
				 params.StepHeight,
				 params.MaxSlopeAngle,
				 params.GroundSnapDistance,
				 params.Hover,
				 params.StoodHover,
				 params.Up.X,
				 params.Up.Y,
				 params.Up.Z},
				std::span<const SolidShape>(world.Shapes).first(world.Count)
			};
			if (const std::optional<CharacterMoveResult> kept = FindStandingMove(store, question))
				return *kept;
		}

		const Going going{capsule, skin, stepHeight, snapDistance, hover, slope, wasGrounded};
		if (!tilted) {
			result.Frame.Position =
				Resolve(store, body, world, frame.Position, velocity, travel, going, result);
		} else {
			Gathered turned;
			Turn(world, frame.Position, upright, turned);
			const Vector3 way = Settled(upright, travel);
			const Vector3 moved = Resolve(store, body, turned, {}, asked, way, going, result);
			result.Frame.Position = frame.Position + upright.VectorToWorldSpace(moved);
			result.Velocity = upright.VectorToWorldSpace(result.Velocity);
			result.GroundNormal = upright.VectorToWorldSpace(result.GroundNormal);
			for (size_t index = 0; index < result.HitCount; ++index)
				result.Hits[index].Normal = upright.VectorToWorldSpace(result.Hits[index].Normal);
		}
		if (yawRate != 0.0f && delta > 0.0f)
			result.Frame = CFrame(result.Frame.Position) * CFrame::FromAxisAngle(params.Up, yawRate * delta) *
						   CFrame(Vector3{}, frame.Rotation());
		if (stands && result.Grounded) KeepStandingMove(store, question, result);
		return result;
	}

	size_t PushCharacterContacts(ecs::Store &store, const CharacterMoveResult &result, const Vector3 &push) {
		size_t pushed = 0;
		for (size_t index = 0; index < result.HitCount; ++index) {
			const CharacterHit &hit = result.Hits[index];
			const bool seen = std::any_of(
				result.Hits.begin(), result.Hits.begin() + index, [&](const CharacterHit &earlier) {
					return earlier.Entity == hit.Entity;
				}
			);
			if (seen) continue;
			const scene::RigidBody *rigid = store.Get<scene::RigidBody>(hit.Entity);
			const scene::Collider *collider = store.Get<scene::Collider>(hit.Entity);
			if (rigid == nullptr || collider == nullptr || rigid->Kind != scene::BodyKind::Dynamic ||
				!store.Has<scene::Simulated>(hit.Entity))
				continue;
			// Only the part of the walk that drove into the body pushes it.
			const float into = -push.Dot(hit.Normal);
			if (!(into > 0.0f)) continue;
			const float mass = scene::MassOf(
				*collider,
				*rigid,
				store.Get<scene::PhysicsProperties>(hit.Entity),
				scene::ColliderShapes(store),
				hit.Entity
			);
			if (!(mass > 0.0f) || !std::isfinite(mass)) continue;
			// A light body takes nearly the whole push and a heavy one a share.
			const float speed = std::min(into, MAXIMUM_CHARACTER_PUSH_SPEED) *
								(CHARACTER_PUSH_MASS / (CHARACTER_PUSH_MASS + mass));
			if (ApplyImpulse(store, hit.Entity, hit.Normal * (-speed * mass))) pushed++;
		}
		return pushed;
	}
}
