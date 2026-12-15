#include "TimeOfImpact.hpp"

#include "Assemblies.hpp"
#include "CompoundContact.hpp"
#include "ContactPairs.hpp"
#include "ConvexQuery.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/TriangleMesh.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace engine::physics {

	namespace {
		using core::Vector3;

		// How close to the wanted gap a search stops, in metres.
		constexpr float GAP_TOLERANCE = 0.0001f;

		// A pair parting faster than this is leaving, not resting, in metres per
		// second: just above what one step of gravity gives a resting body.
		constexpr float PARTING_SPEED = 0.25f;

		// The most a shape turns in one advance, in radians.
		constexpr float ADVANCE_TURN = 0.5f;

		// How much faster than a steady turn a point accelerates on the path
		// `Advanced` takes: the largest (1 + u) / (1 + u * u)^2.
		constexpr float TURN_BEND = 1.11f;

		// How far a shape is pushed past its impact to read the contact points.
		// The narrow phase cannot place a contact much shallower than this.
		constexpr float CONTACT_BITE = 0.004f;

		// The square of the distance at which two cores count as overlapping.
		constexpr float CORE_TOUCH = 1e-12f;

		// Cores nearer than this are also tried along their sides, in metres.
		constexpr float CLOSE_GAP = 0.01f;

		// How well a manifold has to agree with the impact's own normal.
		constexpr float CONTACT_FACING = 0.9f;

		// The cosine from which two resting contacts count as one side.
		constexpr float SAME_SIDE = 0.999f;

		// The cosine from which a resting contact lies on a flat side.
		constexpr float RESTS_FLAT = 0.95f;

		// Triangles a query holds before it asks for the whole mesh.
		constexpr size_t MESH_LIST = 1024;

		// One convex piece on its path, as a core and the radius around it. A
		// sphere's core is a point and a capsule's a segment, which keeps the
		// distance exact where the surfaces meet and past it.
		struct Piece {
			ShapeInstance Core;
			float Round = 0.0f;
			Vector3 Centre;
			Vector3 Linear;
			Vector3 Angular;
			float Start = 0.0f;
			// The most any point of the core accelerates by turning, and the
			// furthest one is from the centre it turns about.
			float Bend = 0.0f;
			float Circle = 0.0f;
			// One triangle of a mesh.
			bool Triangle = false;

			ShapeInstance At(float seconds) const {
				ShapeInstance placed = Core;
				Place(placed, AdvancedAbout(Core.Frame, Centre, Linear, Angular, seconds - Start));
				return placed;
			}

			static void Place(ShapeInstance &shape, const core::CFrame &frame) {
				shape.Frame = frame;
				shape.Axis[0] = frame.RightVector();
				shape.Axis[1] = frame.UpVector();
				shape.Axis[2] = frame.VectorToWorldSpace(Vector3::ZAxis);
			}
		};

		// How fast the core's points can accelerate along any direction. Spin
		// about a shape's own axis of symmetry does not move its core.
		float BendOf(const ShapeInstance &core, const Vector3 &centre, const Vector3 &angular) {
			const float spin = angular.Magnitude();
			if (!(spin > 0.0f)) return 0.0f;
			const float tilt = angular.Cross(BarrelAxis(core)).Magnitude();
			float own = 0.0f;
			switch (core.Shape) {
			case scene::ShapeKind::Sphere:
				break;
			case scene::ShapeKind::Capsule:
				own = spin * tilt * core.Extent.Y;
				break;
			case scene::ShapeKind::Cylinder:
				own = tilt * (tilt + spin) * std::hypot(core.Extent.X, core.Extent.Y);
				break;
			case scene::ShapeKind::Box:
				own = spin * spin * core.Extent.Magnitude();
				break;
			case scene::ShapeKind::Hull:
			case scene::ShapeKind::Mesh:
			case scene::ShapeKind::Compound: {
				const core::AABB bounds = core.Hull != nullptr		 ? core.Hull->Bounds
										  : core.Compound != nullptr ? core.Compound->Bounds
										  : core.Mesh != nullptr	 ? core.Mesh->Bounds
																	 : core::AABB{};
				const Vector3 far{
					std::max(std::abs(bounds.Minimum.X), std::abs(bounds.Maximum.X)),
					std::max(std::abs(bounds.Minimum.Y), std::abs(bounds.Maximum.Y)),
					std::max(std::abs(bounds.Minimum.Z), std::abs(bounds.Maximum.Z)),
				};
				own = spin * spin * far.Magnitude();
				break;
			}
			}
			return TURN_BEND * (spin * angular.Cross(core.Frame.Position - centre).Magnitude() + own);
		}

		core::AABB Grown(const core::AABB &box, float margin) {
			const Vector3 by{margin, margin, margin};
			return core::AABB{box.Minimum - by, box.Maximum + by};
		}

		// How far a point of the shape can leave the straight line between where
		// it is at `begin` and `span` seconds later: an eighth of the bend, and
		// never past the circle its corners draw.
		float ArcOf(const ImpactPath &path, float begin, float span) {
			const float bend = BendOf(path.Shape, path.Centre, path.Angular);
			if (!(bend > 0.0f) || !(span > 0.0f)) return 0.0f;
			const ShapeInstance placed = path.At(begin);
			const core::AABB from = ShapeReach(placed);
			const float circle =
				2.0f * ((path.Shape.Frame.Position - path.Centre).Magnitude() +
						(from.Centre() - placed.Frame.Position).Magnitude() + from.Size().Magnitude() * 0.5f);
			return std::min(bend * span * span * 0.125f, circle);
		}

		Piece PieceOn(const ImpactPath &path, ShapeInstance shape, const Vector3 &origin) {
			Piece piece;
			const bool round =
				shape.Shape == scene::ShapeKind::Sphere || shape.Shape == scene::ShapeKind::Capsule;
			if (round) {
				piece.Round = shape.Extent.X;
				shape.Extent.X = 0.0f;
			}
			shape.Frame.Position = shape.Frame.Position - origin;
			piece.Core = shape;
			piece.Centre = path.Centre - origin;
			piece.Linear = path.Linear;
			piece.Angular = path.Angular;
			piece.Start = path.Start;
			piece.Bend = BendOf(piece.Core, piece.Centre, piece.Angular);
			const core::AABB bounds = ShapeReach(piece.Core);
			piece.Circle = (bounds.Centre() - piece.Centre).Magnitude() + bounds.Size().Magnitude() * 0.5f;
			return piece;
		}

		// One side of a hull of three points, or nothing when it has no area.
		Vector3 TriangleSide(const ShapeInstance &triangle) {
			const std::vector<Vector3> &at = triangle.Hull->Points;
			const Vector3 across = (at[1] - at[0]).Cross(at[2] - at[0]);
			const float area = across.Magnitude();
			return area > 0.0f ? triangle.Frame.VectorToWorldSpace(across / area) : Vector3{};
		}

		// The outward normals of a shape's flat sides, and for a round side the
		// one that looks along `line`.
		template <class Visit> void EachSide(const ShapeInstance &shape, const Vector3 &line, Visit &&visit) {
			if (shape.Shape == scene::ShapeKind::Box) {
				for (const Vector3 &axis : shape.Axis) {
					visit(axis);
					visit(axis * -1.0f);
				}
			} else if (shape.Shape == scene::ShapeKind::Cylinder) {
				const Vector3 barrel = shape.Axis[1];
				visit(barrel);
				visit(barrel * -1.0f);
				const Vector3 across = line - barrel * line.Dot(barrel);
				if (across.MagnitudeSquared() > CONVEX_EPSILON) visit(across.Unit());
			} else if (shape.Shape == scene::ShapeKind::Hull && shape.Hull != nullptr) {
				for (const collision::HullFace &face : shape.Hull->Faces)
					visit(shape.Frame.VectorToWorldSpace(face.Normal));
				if (shape.Hull->Faces.empty() && shape.Hull->Points.size() == 3) {
					const Vector3 side = TriangleSide(shape);
					visit(side);
					visit(side * -1.0f);
				}
			}
		}

		// How far apart two placed pieces are along `normal`, which points from
		// the second to the first. Never more than the true distance.
		float Along(
			const Piece &first,
			const ShapeInstance &placedFirst,
			const Piece &second,
			const ShapeInstance &placedSecond,
			const Vector3 &normal
		) {
			return normal.Dot(
					   SupportPoint(placedFirst, normal * -1.0f) - SupportPoint(placedSecond, normal)
				   ) -
				   first.Round - second.Round;
		}

		// The direction two placed pieces are furthest apart along, or least
		// overlapped along.
		struct Parting {
			Vector3 Normal;
			Vector3 Position;
			float Gap = 0.0f;
			bool Known = false;
		};

		// @param held The direction the last query found, kept where the
		// distance is too small to give a better one.
		Parting PartingOf(
			const Piece &first,
			const ShapeInstance &placedFirst,
			const Piece &second,
			const ShapeInstance &placedSecond,
			const Parting &held
		) {
			Parting best;
			if (held.Known) {
				best = held;
				best.Gap = Along(first, placedFirst, second, placedSecond, held.Normal);
				best.Position = SupportPoint(placedFirst, held.Normal * -1.0f) - held.Normal * first.Round;
			}
			const auto offer = [&](const Vector3 &normal, const Vector3 &position) {
				if (!(normal.MagnitudeSquared() > 0.5f)) return;
				const float gap = Along(first, placedFirst, second, placedSecond, normal);
				if (best.Known && gap <= best.Gap) return;
				best = Parting{normal, position, gap, true};
			};
			// A side of either piece that faces the other, most along `line` or
			// any of them.
			const auto offerSides = [&](const Vector3 &line, bool all, const Vector3 *position) {
				for (const bool own : {true, false}) {
					const ShapeInstance &shape = own ? placedFirst : placedSecond;
					const Vector3 toward = own ? line * -1.0f : line;
					Vector3 facing;
					float most = -1.0f;
					const auto take = [&](const Vector3 &side) {
						const Vector3 normal = own ? side * -1.0f : side;
						offer(
							normal,
							position != nullptr
								? *position
								: SupportPoint(placedFirst, normal * -1.0f) - normal * first.Round
						);
					};
					EachSide(shape, toward, [&](const Vector3 &side) {
						if (all) take(side);
						const float along = side.Dot(toward);
						if (along <= most) return;
						most = along;
						facing = side;
					});
					if (!all && most > 0.0f) take(facing);
				}
			};

			const ConvexSeparation apart =
				ClosestPoints(placedFirst, placedSecond, std::numeric_limits<float>::max(), CORE_TOUCH);
			if (!apart.Overlapping) {
				const Vector3 normal = (apart.OnFirst - apart.OnSecond).Unit();
				const Vector3 position = apart.OnSecond + normal * second.Round;
				offer(normal, position);
				// So close together the points no longer give the direction to
				// the last degree, which a wide side needs.
				if (apart.Distance < CLOSE_GAP) {
					offerSides(normal, false, &position);
					if (best.Gap < -IMPACT_TOUCH) offerSides(normal, true, &position);
				}
				// The witnesses place the contact better than a support corner.
				best.Position = position;
				return best;
			}
			if (placedFirst.Shape == scene::ShapeKind::Box && placedSecond.Shape == scene::ShapeKind::Box) {
				const AxisChoice axis = BoxBoxAxis(placedFirst, placedSecond);
				offer(axis.Normal * -1.0f, SupportPoint(placedFirst, axis.Normal));
			} else {
				const ConvexPenetration inside = PenetrationBetween(placedFirst, placedSecond);
				if (inside.Overlapping)
					offer(
						inside.Normal * -1.0f,
						SupportPoint(placedFirst, inside.Normal) + inside.Normal * first.Round
					);
			}
			const Vector3 line = placedFirst.Frame.Position - placedSecond.Frame.Position;
			const Vector3 along = line.MagnitudeSquared() > CONVEX_EPSILON ? line.Unit() : Vector3::YAxis;
			// The search inside two shapes can miss the shallowest direction when
			// one is flat or they only just touch. A side of either often is it.
			if (placedFirst.Shape != scene::ShapeKind::Box || placedSecond.Shape != scene::ShapeKind::Box)
				offerSides(along, true, nullptr);
			if (!best.Known) offer(along, SupportPoint(placedFirst, along * -1.0f) - along * first.Round);
			return best;
		}

		Vector3 VelocityOf(const Piece &piece, const Vector3 &point, float seconds) {
			const Vector3 centre = piece.Centre + piece.Linear * (seconds - piece.Start);
			return piece.Linear + piece.Angular.Cross(point - centre);
		}

		// How fast the pair closes at a point, along a normal from second to first.
		float ClosingOf(const Piece &first, const Piece &second, const Parting &parting, float seconds) {
			return (VelocityOf(second, parting.Position, seconds) -
					VelocityOf(first, parting.Position, seconds))
				.Dot(parting.Normal);
		}

		// How deep a contact may get that already rests at `depth`. A quarter of
		// the thinner body, so no contact is found from the far side of it.
		float RestingGap(float depth, float thinnest) {
			return -std::min(depth + IMPACT_SINK, thinnest * 0.25f);
		}

		// How far the pair may go before it counts as an impact.
		float WantedGap(const Parting &start, float closing, float thinnest, const ImpactRest &rest) {
			if (start.Gap > IMPACT_TOUCH) return IMPACT_SKIN;
			if (closing < -PARTING_SPEED) return std::min(start.Gap, IMPACT_SKIN) - 2.0f * GAP_TOLERANCE;
			const float wanted = RestingGap(std::max(-start.Gap, rest.Deepest()), thinnest);
			return wanted < start.Gap - GAP_TOLERANCE ? wanted
													  : start.Gap - std::min(IMPACT_SINK, thinnest * 0.25f);
		}

		// The gap a met shape may close to when it is only the next tile of what
		// the first one rests on: it stands no higher along that side.
		float SeamGap(
			const Piece &first,
			const ShapeInstance &placedFirst,
			const Piece &second,
			const ShapeInstance &placedSecond,
			float thinnest,
			const ImpactRest &rest
		) {
			float wanted = IMPACT_SKIN;
			for (size_t side = 0; side < rest.Count; side++) {
				const float under = RestingGap(rest.Depths[side], thinnest);
				if (Along(first, placedFirst, second, placedSecond, rest.Normals[side]) >= under)
					wanted = std::min(wanted, under);
			}
			return wanted;
		}

		// How long the circles a turning pair draws stay apart along `normal`.
		// They move in a straight line however fast the pair spins, which
		// carries it to the wall in one step.
		float ClearOf(
			const Piece &first,
			const Piece &second,
			const Vector3 &normal,
			float wanted,
			float now,
			float left
		) {
			const auto near = [&](const Piece &piece, const Vector3 &toward) {
				if (!(piece.Bend > 0.0f)) return SupportPoint(piece.At(now), toward).Dot(toward);
				const Vector3 centre = piece.Centre + piece.Linear * (now - piece.Start);
				return centre.Dot(toward) + piece.Circle;
			};
			const float room =
				-near(first, normal * -1.0f) - near(second, normal) - first.Round - second.Round - wanted;
			if (!(room > 0.0f)) return 0.0f;
			const float closing = (second.Linear - first.Linear).Dot(normal);
			return closing * left <= room ? left : room / closing;
		}

		// Conservative advancement on one direction at a time.
		//
		// Along a fixed direction the gap less `bend * t * t / 2` is concave, as
		// the least of many curves that each bend no more than that. So a chord
		// between two times never lies above it, and where the chord meets the
		// wanted gap is proved free of contact.
		ImpactTime ImpactOfPieces(
			const Piece &first,
			const Piece &second,
			float begin,
			float end,
			float thinnest,
			const ImpactRest &rest
		) {
			ImpactTime answer;
			const auto centre = [begin](const Piece &piece) {
				return piece.Centre + piece.Linear * (begin - piece.Start);
			};
			float now = begin + BallsMeet(
									centre(first) - centre(second),
									first.Linear - second.Linear,
									first.Circle + first.Round + second.Circle + second.Round
								);
			if (!(now <= end)) return answer;
			Parting parting = PartingOf(first, first.At(now), second, second.At(now), {});
			float wanted = WantedGap(parting, ClosingOf(first, second, parting, now), thinnest, rest);
			bool asked = rest.Count == 0 || parting.Gap <= IMPACT_TOUCH;
			const float bend = first.Bend + second.Bend;
			const float spin = first.Angular.Magnitude() + second.Angular.Magnitude();
			const auto found = [&](bool unresolved) {
				if (second.Triangle) {
					// A triangle is part of a surface, so its own side is what was
					// met unless an edge is clearly nearer.
					const ShapeInstance placedFirst = first.At(now), placedSecond = second.At(now);
					const float slack = std::min(IMPACT_SINK, thinnest * 0.25f);
					const Vector3 side = TriangleSide(placedSecond);
					for (const Vector3 &normal : {side, side * -1.0f}) {
						const float gap = Along(first, placedFirst, second, placedSecond, normal);
						if (side == Vector3{} || gap >= parting.Gap || gap < parting.Gap - slack ||
							normal.Dot(parting.Normal) < 0.0f)
							continue;
						parting.Normal = normal;
						parting.Gap = gap;
					}
				}
				answer.Hit = true;
				answer.Unresolved = unresolved;
				answer.Seconds = now;
				answer.Normal = parting.Normal;
				answer.Position = parting.Position;
				answer.Gap = parting.Gap;
				return answer;
			};

			for (size_t advance = 0; advance < IMPACT_ADVANCES; advance++) {
				if (!asked && parting.Gap - wanted <= GAP_TOLERANCE) {
					asked = true;
					wanted = SeamGap(first, first.At(now), second, second.At(now), thinnest, rest);
				}
				const float room = parting.Gap - wanted;
				if (room <= GAP_TOLERANCE) return found(false);
				const float left = end - now;
				if (!(left > 0.0f)) return answer;

				const auto safe = [&](float span) {
					const float reached =
						Along(first, first.At(now + span), second, second.At(now + span), parting.Normal) -
						0.5f * bend * span * span;
					return reached >= wanted ? span : span * room / (parting.Gap - reached);
				};
				const float widest = bend > 0.0f ? std::min(left, ADVANCE_TURN / spin) : left;
				float step = safe(widest);
				// A short span bends less, which carries a tip that passes close.
				const float gentle = bend > 0.0f ? std::sqrt(2.0f * room / bend) : widest;
				if (gentle < widest) step = std::max(step, safe(gentle));
				if (bend > 0.0f)
					step = std::max(step, ClearOf(first, second, parting.Normal, wanted, now, left));
				if (step >= left) return answer;
				const float next = now + step;
				if (!(next > now)) return found(true);
				now = next;
				const ShapeInstance placedFirst = first.At(now), placedSecond = second.At(now);
				// The same direction goes on while it still has half its room,
				// which is far cheaper to ask than for a better one.
				const float held = Along(first, placedFirst, second, placedSecond, parting.Normal);
				if (held - wanted > std::max(0.5f * room, GAP_TOLERANCE))
					parting.Gap = held;
				else
					parting = PartingOf(first, placedFirst, second, placedSecond, parting);
			}
			return found(true);
		}

		// Runs `visit(piece, index, piece, index)` over every pair of convex
		// pieces whose boxes meet between the two times, with the mesh second.
		template <class Visit>
		void EachPiecePair(
			const ImpactPath &first, const ImpactPath &second, float begin, float end, Visit &&visit
		) {
			const Vector3 origin = first.Centre;
			static thread_local std::vector<uint32_t> triangles;
			static thread_local collision::ConvexHull triangle;

			const auto pieceOf = [](const ImpactPath &path, uint32_t piece) {
				ImpactPath one = path;
				one.Shape = PieceOf(path.Shape, piece);
				return one;
			};
			for (uint32_t i = 0; i < PieceCount(first.Shape); i++) {
				const ImpactPath one = pieceOf(first, i);
				const core::AABB reach = ImpactReach(one, begin, end);
				const Piece moving = PieceOn(first, one.Shape, origin);
				if (second.Shape.Mesh == nullptr) {
					for (uint32_t j = 0; j < PieceCount(second.Shape); j++) {
						const ImpactPath other = pieceOf(second, j);
						if (!reach.Overlaps(ImpactReach(other, begin, end))) continue;
						visit(moving, i, PieceOn(second, other.Shape, origin), j);
					}
					continue;
				}

				// The piece's box in the mesh's own space at both times, grown by
				// the arc it takes past a mesh that turns.
				const auto local = [&](float seconds) {
					const core::AABB world = ShapeReach(one.At(seconds));
					const core::CFrame frame = second.FrameAt(seconds);
					return core::OrientedBoxBounds(
						core::CFrame{ToLocalPoint(frame, world.Centre()), glm::conjugate(frame.Rotation())},
						world.Size() * 0.5f
					);
				};
				const float spin = second.Angular.Magnitude(), span = end - begin;
				const float lever = (reach.Centre() - second.Centre).Magnitude() + reach.Size().Magnitude();
				const float drift = (first.Linear - second.Linear).Magnitude();
				const float arc = ArcOf(one, begin, span) +
								  TURN_BEND * spin * (spin * lever + 2.0f * drift) * span * span * 0.125f;
				const core::AABB box = Grown(local(begin).Union(local(end)), arc + IMPACT_TOUCH);

				// Every triangle in reach, so a wide body over fine ground misses
				// none. The mesh bounds the list.
				const size_t whole = second.Shape.Mesh->TriangleCount();
				triangles.resize(std::max(triangles.size(), std::min(whole, MESH_LIST)));
				size_t count = collision::OverlapTriangles(*second.Shape.Mesh, box, triangles);
				if (count == triangles.size() && count < whole) {
					triangles.resize(whole);
					count = collision::OverlapTriangles(*second.Shape.Mesh, box, triangles);
				}
				for (size_t at = 0; at < count; at++) {
					FillTriangleHull(*second.Shape.Mesh, triangles[at], triangle);
					Piece still = PieceOn(
						second,
						ShapeInstance{
							second.Shape.Frame, Vector3::Zero, scene::ShapeKind::Hull, &triangle, nullptr
						},
						origin
					);
					still.Triangle = true;
					visit(moving, i, still, triangles[at]);
				}
			}
		}

		void Swap(ImpactTime &impact) {
			impact.Normal = impact.Normal * -1.0f;
			std::swap(impact.PieceFirst, impact.PieceSecond);
		}

		// The piece an impact names, for reading the contact off it alone.
		ShapeInstance
		NamedPiece(const ShapeInstance &shape, uint32_t piece, collision::ConvexHull &triangle) {
			if (shape.Mesh == nullptr) return PieceOf(shape, piece);
			FillTriangleHull(*shape.Mesh, piece, triangle);
			return ShapeInstance{shape.Frame, Vector3::Zero, scene::ShapeKind::Hull, &triangle, nullptr};
		}
	}

	float BallsMeet(const core::Vector3 &apart, const core::Vector3 &speed, float reach) {
		const float near = reach + CLOSE_GAP;
		const float outside = apart.MagnitudeSquared() - near * near;
		if (outside <= 0.0f) return 0.0f;
		constexpr float NEVER = std::numeric_limits<float>::infinity();
		const float square = speed.MagnitudeSquared(), toward = -apart.Dot(speed);
		if (!(toward > 0.0f) || !(square > 0.0f)) return NEVER;
		const float inside = toward * toward - square * outside;
		return inside < 0.0f ? NEVER : outside / (toward + std::sqrt(inside));
	}

	core::CFrame ImpactPath::FrameAt(float seconds) const {
		return AdvancedAbout(Shape.Frame, Centre, Linear, Angular, seconds - Start);
	}

	ShapeInstance ImpactPath::At(float seconds) const {
		ShapeInstance placed = Shape;
		Piece::Place(placed, FrameAt(seconds));
		return placed;
	}

	core::Vector3 ImpactPath::VelocityAt(const core::Vector3 &point, float seconds) const {
		return Linear + Angular.Cross(point - (Centre + Linear * (seconds - Start)));
	}

	core::AABB ImpactReach(const ImpactPath &path, float begin, float end) {
		const core::AABB from = ShapeReach(path.At(begin));
		const float span = end - begin;
		if (!(span > 0.0f)) return Grown(from, IMPACT_TOUCH);
		return Grown(from.Union(ShapeReach(path.At(end))), ArcOf(path, begin, span) + IMPACT_TOUCH);
	}

	bool ImpactPossible(const ShapeInstance &first, const ShapeInstance &second) {
		const auto solid = [](const ShapeInstance &shape) {
			switch (shape.Shape) {
			case scene::ShapeKind::Hull:
				return shape.Hull != nullptr;
			case scene::ShapeKind::Mesh:
				return shape.Mesh != nullptr;
			case scene::ShapeKind::Compound:
				return shape.Compound != nullptr;
			case scene::ShapeKind::Box:
			case scene::ShapeKind::Sphere:
			case scene::ShapeKind::Capsule:
			case scene::ShapeKind::Cylinder:
				return true;
			}
			return false;
		};
		return solid(first) && solid(second);
	}

	bool ImpactSupported(const ShapeInstance &first, const ShapeInstance &second) {
		return first.Mesh == nullptr || second.Mesh == nullptr;
	}

	void ImpactRest::Add(const core::Vector3 &normal, float depth) {
		size_t shallowest = 0;
		for (size_t side = 0; side < Count; side++) {
			if (Normals[side].Dot(normal) > SAME_SIDE) {
				Depths[side] = std::max(Depths[side], depth);
				return;
			}
			if (Depths[side] < Depths[shallowest]) shallowest = side;
		}
		if (Count < MAXIMUM_SIDES)
			shallowest = Count++;
		else if (depth <= Depths[shallowest])
			return;
		Normals[shallowest] = normal;
		Depths[shallowest] = depth;
	}

	float ImpactRest::Deepest() const {
		return Count == 0 ? 0.0f : *std::max_element(Depths, Depths + Count);
	}

	void AddRests(const ImpactPath &first, const ImpactPath &second, float seconds, ImpactRest &rest) {
		const bool turned = first.Shape.Mesh != nullptr;
		if (turned && second.Shape.Mesh != nullptr) return;
		EachPiecePair(
			turned ? second : first,
			turned ? first : second,
			seconds,
			seconds,
			[&](const Piece &a, uint32_t, const Piece &b, uint32_t) {
				const ShapeInstance placedA = a.At(seconds), placedB = b.At(seconds);
				const Parting parting = PartingOf(a, placedA, b, placedB, {});
				if (parting.Gap > IMPACT_TOUCH || ClosingOf(a, b, parting, seconds) < -PARTING_SPEED) return;
				// The side of what is rested on, as the next tile shares that and
				// not the slight tilt of the body.
				Vector3 normal = parting.Normal;
				float most = RESTS_FLAT;
				EachSide(turned ? placedA : placedB, normal, [&](const Vector3 &side) {
					const Vector3 toward = turned ? side * -1.0f : side;
					const float along = toward.Dot(parting.Normal);
					if (along <= most) return;
					most = along;
					normal = toward;
				});
				const float gap = Along(a, placedA, b, placedB, normal);
				rest.Add(normal * (turned ? -1.0f : 1.0f), std::max(-gap, 0.0f));
			}
		);
	}

	ImpactTime TimeOfImpact(
		const ImpactPath &first, const ImpactPath &second, float begin, float end, const ImpactRest &rest
	) {
		ImpactTime earliest;
		if (!ImpactSupported(first.Shape, second.Shape) || !(end >= begin)) return earliest;
		if (first.Shape.Mesh != nullptr) {
			ImpactRest turned = rest;
			for (size_t side = 0; side < turned.Count; side++)
				turned.Normals[side] = turned.Normals[side] * -1.0f;
			earliest = TimeOfImpact(second, first, begin, end, turned);
			Swap(earliest);
			return earliest;
		}
		const float thinnest = std::min(first.Thinnest, second.Thinnest);
		float last = end;
		EachPiecePair(first, second, begin, end, [&](const Piece &a, uint32_t i, const Piece &b, uint32_t j) {
			ImpactTime impact = ImpactOfPieces(a, b, begin, last, thinnest, rest);
			if (!impact.Hit) return;
			impact.PieceFirst = i;
			impact.PieceSecond = j;
			const bool before =
				!earliest.Hit || impact.Seconds < earliest.Seconds ||
				(impact.Seconds == earliest.Seconds &&
				 (i < earliest.PieceFirst || (i == earliest.PieceFirst && j < earliest.PieceSecond)));
			if (!before) return;
			impact.Position = impact.Position + first.Centre;
			earliest = impact;
			last = impact.Seconds;
		});
		return earliest;
	}

	ImpactTime FirstTouch(
		const ShapeInstance &moving,
		const core::Vector3 &direction,
		float distance,
		const ShapeInstance &fixed
	) {
		ImpactTime answer;
		// Worked beside the moving shape, where a float is finest.
		const core::Vector3 origin = moving.Frame.Position;
		const Piece first = PieceOn(ImpactPath{.Shape = moving}, moving, origin);
		const Piece second = PieceOn(ImpactPath{.Shape = fixed}, fixed, origin);
		ShapeInstance placed = first.Core;
		Parting parting;
		for (size_t advance = 0; advance < IMPACT_ADVANCES; advance++) {
			placed.Frame.Position = first.Core.Frame.Position + direction * answer.Seconds;
			parting = PartingOf(first, placed, second, second.Core, parting);
			// The plane this far off parts the pair, and stays while they do not
			// close on it.
			const float closing = -direction.Dot(parting.Normal);
			if (closing <= CONVEX_EPSILON) return answer;
			answer.Normal = parting.Normal;
			answer.Position = parting.Position + origin;
			answer.Gap = parting.Gap;
			const float next = answer.Seconds + std::max(parting.Gap, 0.0f) / closing;
			if (next > distance) return answer;
			const bool stuck = !(next > answer.Seconds);
			answer.Hit = parting.Gap <= FIRST_TOUCH || stuck;
			answer.Seconds = next;
			if (answer.Hit) return answer;
		}
		answer.Hit = true;
		answer.Unresolved = true;
		return answer;
	}

	ImpactContacts ContactsAt(const ImpactPath &first, const ImpactPath &second, const ImpactTime &impact) {
		ImpactContacts contacts;
		ShapeInstance placed = first.At(impact.Seconds);
		const ShapeInstance other = second.At(impact.Seconds);
		const float bite = std::min(CONTACT_BITE, 0.25f * std::min(first.Thinnest, second.Thinnest));
		placed.Frame.Position = placed.Frame.Position - impact.Normal * (std::max(impact.Gap, 0.0f) + bite);
		const core::AABB near = Grown(ShapeReach(placed), bite), otherNear = Grown(ShapeReach(other), bite);

		const auto take = [&](const ContactSolution &solution) {
			if (!solution.Touching || solution.Normal.Dot(impact.Normal) > -CONTACT_FACING) return;
			for (size_t at = 0; at < solution.PointCount && contacts.Count < ImpactContacts::MAXIMUM_POINTS;
				 at++)
				if (near.Contains(solution.Positions[at]) && otherNear.Contains(solution.Positions[at]))
					contacts.Points[contacts.Count++] = solution.Positions[at];
		};
		if (NamesCompound(placed, other)) {
			const PairContacts found = CompoundContacts(placed, other);
			for (size_t at = 0; at < found.Count; at++)
				take(found.Solutions[at]);
		} else {
			take(ContactBetween(placed, other));
		}
		if (contacts.Count == 0) {
			// The whole pair presses harder somewhere else, such as the floor
			// under a wall, so only the pieces that met are asked.
			collision::ConvexHull triangleFirst, triangleSecond;
			take(ContactBetween(
				NamedPiece(placed, impact.PieceFirst, triangleFirst),
				NamedPiece(other, impact.PieceSecond, triangleSecond)
			));
		}
		if (contacts.Count == 0) contacts.Points[contacts.Count++] = impact.Position;
		return contacts;
	}
}
