#include "ConvexQuery.hpp"

#include "CompoundContact.hpp"
#include "ContactPairs.hpp"
#include "FaceManifold.hpp"
#include "RoundPath.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/collision/TriangleSweep.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/Integrate.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace engine::physics {

	namespace {
		float MaximumRadius(const ShapeInstance &shape) {
			const core::AABB bounds = ShapeReach(shape);
			const core::Vector3 low = bounds.Minimum - shape.Frame.Position;
			const core::Vector3 high = bounds.Maximum - shape.Frame.Position;
			return std::max(low.Magnitude(), high.Magnitude());
		}

		// One vertex of the Minkowski difference, with the two surface points it
		// came from.
		//
		// **The witnesses travel with the difference vertex** because the answer
		// a caller wants is two points on two surfaces, and recovering them
		// afterwards from the difference alone means solving for the barycentric
		// weights a second time.
		struct Vertex {
			core::Vector3 Difference;
			core::Vector3 First;
			core::Vector3 Second;
		};

		// `support(d) = first(d) - second(-d)`, with both witnesses kept.
		//
		// The origin lies inside the set this generates exactly when the two
		// shapes overlap, which is the whole of why the difference is the thing
		// being searched rather than the shapes.
		//
		// **The direction is normalised here and that is not tidiness.**
		// `SupportPoint`'s sphere case returns `centre + direction * radius`, so
		// it is exact for a unit direction and silently scales the sphere for
		// any other - and every search direction below is a closest-point vector
		// whose length is the thing being minimised, so it is never unit. A
		// sphere that grew as the shapes approached would converge to a contact
		// that is not there. The box and cylinder cases read only the direction's
		// signs and its radial part, so they are unaffected either way.
		Vertex
		Support(const ShapeInstance &first, const ShapeInstance &second, const core::Vector3 &direction) {
			const core::Vector3 unit = direction.Unit();

			Vertex vertex;
			vertex.First = SupportPoint(first, unit);
			vertex.Second = SupportPoint(second, unit * -1.0f);
			vertex.Difference = vertex.First - vertex.Second;
			return vertex;
		}

		// The closest point of a segment to the origin, as barycentric weights.
		//
		// Written as weights rather than as a point so that the caller can apply
		// them to the witnesses as well as to the difference - the two closest
		// surface points are the same combination of the same simplex.
		void
		ClosestOnSegment(const core::Vector3 &a, const core::Vector3 &b, float &weightA, float &weightB) {
			const core::Vector3 along = b - a;
			const float length = along.MagnitudeSquared();
			if (!(length > 0.0f)) {
				weightA = 1.0f;
				weightB = 0.0f;
				return;
			}

			const float t = std::clamp(-a.Dot(along) / length, 0.0f, 1.0f);
			weightA = 1.0f - t;
			weightB = t;
		}

		// The closest point of a triangle to the origin, as barycentric weights.
		//
		// The same region walk `core::math::triangles::Closest` uses, against
		// the origin rather than an arbitrary point, and returning weights for
		// the reason above.
		void ClosestOnTriangle(
			const core::Vector3 &a, const core::Vector3 &b, const core::Vector3 &c, float (&weights)[3]
		) {
			const core::Vector3 ab = b - a;
			const core::Vector3 ac = c - a;
			const core::Vector3 ao = a * -1.0f;

			const float d1 = ab.Dot(ao);
			const float d2 = ac.Dot(ao);
			if (d1 <= 0.0f && d2 <= 0.0f) {
				weights[0] = 1.0f;
				weights[1] = 0.0f;
				weights[2] = 0.0f;
				return;
			}

			const core::Vector3 bo = b * -1.0f;
			const float d3 = ab.Dot(bo);
			const float d4 = ac.Dot(bo);
			if (d3 >= 0.0f && d4 <= d3) {
				weights[0] = 0.0f;
				weights[1] = 1.0f;
				weights[2] = 0.0f;
				return;
			}

			const float vc = d1 * d4 - d3 * d2;
			if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
				const float denominator = d1 - d3;
				const float t = denominator != 0.0f ? d1 / denominator : 0.0f;
				weights[0] = 1.0f - t;
				weights[1] = t;
				weights[2] = 0.0f;
				return;
			}

			const core::Vector3 co = c * -1.0f;
			const float d5 = ab.Dot(co);
			const float d6 = ac.Dot(co);
			if (d6 >= 0.0f && d5 <= d6) {
				weights[0] = 0.0f;
				weights[1] = 0.0f;
				weights[2] = 1.0f;
				return;
			}

			const float vb = d5 * d2 - d1 * d6;
			if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
				const float denominator = d2 - d6;
				const float t = denominator != 0.0f ? d2 / denominator : 0.0f;
				weights[0] = 1.0f - t;
				weights[1] = 0.0f;
				weights[2] = t;
				return;
			}

			const float va = d3 * d6 - d5 * d4;
			if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
				const float denominator = (d4 - d3) + (d5 - d6);
				const float t = denominator != 0.0f ? (d4 - d3) / denominator : 0.0f;
				weights[0] = 0.0f;
				weights[1] = 1.0f - t;
				weights[2] = t;
				return;
			}

			const float denominator = va + vb + vc;
			if (denominator == 0.0f) {
				weights[0] = 1.0f;
				weights[1] = 0.0f;
				weights[2] = 0.0f;
				return;
			}
			weights[1] = vb / denominator;
			weights[2] = vc / denominator;
			weights[0] = 1.0f - weights[1] - weights[2];
		}

		// Whether the origin is inside a tetrahedron, and which face it is
		// outside if it is not.
		//
		// Returns the number of faces the origin is outside; `outside` names
		// them by the vertex each face omits.
		size_t OutsideFaces(const std::array<Vertex, 4> &simplex, bool (&outside)[4]) {
			// The vertex each face omits, and the three it uses, wound so that
			// the fourth is behind it.
			constexpr int FACES[4][3] = {{1, 2, 3}, {0, 3, 2}, {0, 1, 3}, {0, 2, 1}};

			size_t count = 0;
			for (int face = 0; face < 4; face++) {
				const core::Vector3 &a = simplex[static_cast<size_t>(FACES[face][0])].Difference;
				const core::Vector3 &b = simplex[static_cast<size_t>(FACES[face][1])].Difference;
				const core::Vector3 &c = simplex[static_cast<size_t>(FACES[face][2])].Difference;
				const core::Vector3 &opposite = simplex[static_cast<size_t>(face)].Difference;

				core::Vector3 normal = (b - a).Cross(c - a);
				if (normal.Dot(opposite - a) > 0.0f) {
					normal = normal * -1.0f;
				}

				outside[face] = normal.Dot(a * -1.0f) > 0.0f;
				count += outside[face] ? 1 : 0;
			}
			return count;
		}

		// The triple product `(a x b) x a`, which is the direction in the plane
		// of `a` and `b` that is perpendicular to `a` and points toward `b`.
		//
		// The whole of the simplex walk below is written out of this one
		// expression, so having it named is the difference between reading the
		// walk and re-deriving it.
		core::Vector3 PerpendicularToward(const core::Vector3 &along, const core::Vector3 &toward) {
			return along.Cross(toward).Cross(along);
		}

		// Reduces the simplex toward the origin and picks the next search
		// direction. Returns true when the simplex is a tetrahedron containing
		// the origin.
		//
		// **The classic intersection-form walk, with the newest point last.**
		// Every case asks which Voronoi region of the newest point's features
		// the origin is in, and drops whatever the answer says cannot contain
		// it. It is written as the standard nested tests rather than as a search
		// over regions because those tests are what every reference states and a
		// clever rewrite of them is where this is traditionally wrong.
		bool ReduceToOrigin(std::array<Vertex, 4> &simplex, size_t &count, core::Vector3 &direction) {
			const auto lineCase = [&simplex, &count, &direction](const Vertex &a, const Vertex &b) {
				const core::Vector3 ab = b.Difference - a.Difference;
				const core::Vector3 ao = a.Difference * -1.0f;
				if (ab.Dot(ao) > 0.0f) {
					simplex[0] = b;
					simplex[1] = a;
					count = 2;
					direction = PerpendicularToward(ab, ao);
				} else {
					simplex[0] = a;
					count = 1;
					direction = ao;
				}
			};

			// Written as a lambda taking its three points by value, because the
			// tetrahedron case calls it with points that are about to be
			// overwritten in `simplex`.
			const auto triangleCase =
				[&simplex, &count, &direction, &lineCase](const Vertex &a, const Vertex &b, const Vertex &c) {
					const core::Vector3 ab = b.Difference - a.Difference;
					const core::Vector3 ac = c.Difference - a.Difference;
					const core::Vector3 ao = a.Difference * -1.0f;
					const core::Vector3 face = ab.Cross(ac);

					if (face.Cross(ac).Dot(ao) > 0.0f) {
						if (ac.Dot(ao) > 0.0f) {
							simplex[0] = c;
							simplex[1] = a;
							count = 2;
							direction = PerpendicularToward(ac, ao);
							return;
						}
						lineCase(a, b);
						return;
					}

					if (ab.Cross(face).Dot(ao) > 0.0f) {
						lineCase(a, b);
						return;
					}

					// Above or below the face, and the winding is arranged so that
					// the next support point is taken away from the origin's side.
					if (face.Dot(ao) > 0.0f) {
						simplex[0] = c;
						simplex[1] = b;
						simplex[2] = a;
						direction = face;
					} else {
						simplex[0] = b;
						simplex[1] = c;
						simplex[2] = a;
						direction = face * -1.0f;
					}
					count = 3;
				};

			if (count == 2) {
				lineCase(simplex[1], simplex[0]);
				return false;
			}

			if (count == 3) {
				triangleCase(simplex[2], simplex[1], simplex[0]);
				return false;
			}

			const Vertex a = simplex[3];
			const Vertex b = simplex[2];
			const Vertex c = simplex[1];
			const Vertex d = simplex[0];

			const core::Vector3 ab = b.Difference - a.Difference;
			const core::Vector3 ac = c.Difference - a.Difference;
			const core::Vector3 ad = d.Difference - a.Difference;
			const core::Vector3 ao = a.Difference * -1.0f;

			if (ab.Cross(ac).Dot(ao) > 0.0f) {
				triangleCase(a, b, c);
				return false;
			}
			if (ac.Cross(ad).Dot(ao) > 0.0f) {
				triangleCase(a, c, d);
				return false;
			}
			if (ad.Cross(ab).Dot(ao) > 0.0f) {
				triangleCase(a, d, b);
				return false;
			}
			return true;
		}

		// The middle of a shape. The hulls of a compound all have its frame, so
		// for a hull that is the middle of its box.
		core::Vector3 MiddleOf(const ShapeInstance &shape) {
			return shape.Hull == nullptr ? shape.Frame.Position
										 : shape.Frame.PointToWorldSpace(shape.Hull->Bounds.Centre());
		}

		// `ClosestPoints` for two convex pieces.
		//
		// @param around Given the tetrahedron that holds the origin, when the walk
		//               ends in one. Left alone otherwise.
		ConvexSeparation WalkToOrigin(
			const ShapeInstance &first,
			const ShapeInstance &second,
			float beyond,
			float touching,
			std::optional<std::array<Vertex, 4>> *around
		) {
			ConvexSeparation answer;

			// **A direction that is a fact about the shapes rather than a constant.**
			// Starting from a fixed axis makes the first support point a function of
			// how the world happens to be oriented, and on a symmetric pair it can
			// pick two antipodal features that take several extra iterations to
			// leave. The centres are the cheapest honest guess.
			core::Vector3 direction = MiddleOf(first) - MiddleOf(second);
			if (direction.MagnitudeSquared() < CONVEX_EPSILON) {
				direction = core::Vector3::XAxis;
			}

			std::array<Vertex, 4> simplex{};
			size_t count = 1;
			simplex[0] = Support(first, second, direction);

			// The closest point of the current simplex to the origin, and the
			// weights that produced it - which are also what turn the simplex's
			// witnesses into the two surface points.
			core::Vector3 closest = simplex[0].Difference;
			float weights[4] = {1.0f, 0.0f, 0.0f, 0.0f};

			// **The nearest step is the answer, which need not be the last.** Over a wide
			// flat face the corners lie tens of metres out, and their rounding promises a
			// gain at the nearest point already. Three corners in one line then give a
			// point metres off, and the walk swings between the two until it runs out.
			struct {
				std::array<Vertex, 4> Simplex;
				std::array<float, 4> Weights;
				core::Vector3 Closest;
				size_t Count = 0;
			} nearest;
			const auto nearer = [&closest, &nearest] {
				return nearest.Count == 0 || closest.MagnitudeSquared() < nearest.Closest.MagnitudeSquared();
			};

			for (size_t iteration = 0; iteration < GJK_ITERATIONS; iteration++) {
				// **The search direction is toward the origin from the closest
				// point, and the termination test is against that point rather than
				// against zero.** Testing `support(d) . d <= 0` is the *intersection*
				// form of GJK, which asks "can the origin be reached at all"; used in
				// a distance search it terminates on the first step and hands back
				// the simplex it started from - which is the *furthest* pair of
				// features rather than the nearest. Two unit cubes four metres apart
				// came out five metres apart, with the witness points on their far
				// faces.
				if (closest.MagnitudeSquared() <= touching) {
					answer.Overlapping = true;
					return answer;
				}

				const core::Vector3 toOrigin = closest * -1.0f;
				const Vertex next = Support(first, second, toOrigin);

				// The plane through `next` parts the shapes, so they are at least this
				// far apart.
				const float ahead = closest.Dot(next.Difference);
				if (ahead > 0.0f && ahead > beyond * closest.Magnitude()) {
					answer.Distance = ahead / closest.Magnitude();
					return answer;
				}

				// No progress: the furthest the shapes reach toward the origin is no
				// nearer than the simplex already is, so nothing beyond the current
				// feature can be closer.
				const float gained = closest.Dot(closest) - closest.Dot(next.Difference);
				if (gained <= std::max(touching, CONVEX_EPSILON * closest.MagnitudeSquared())) {
					break;
				}

				if (nearer())
					nearest = {simplex, {weights[0], weights[1], weights[2], weights[3]}, closest, count};
				simplex[count++] = next;

				// Reduce to the feature nearest the origin, dropping the vertices
				// that feature does not use - which is what keeps the simplex from
				// carrying a corner it has already left behind.
				std::array<Vertex, 4> kept{};
				float keptWeights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
				size_t keptCount = 0;

				if (count == 2) {
					float pair[2] = {0.0f, 0.0f};
					ClosestOnSegment(simplex[0].Difference, simplex[1].Difference, pair[0], pair[1]);
					closest = simplex[0].Difference * pair[0] + simplex[1].Difference * pair[1];
					for (size_t index = 0; index < 2; index++) {
						if (pair[index] > 0.0f) {
							keptWeights[keptCount] = pair[index];
							kept[keptCount++] = simplex[index];
						}
					}
				} else if (count == 3) {
					float triple[3] = {0.0f, 0.0f, 0.0f};
					ClosestOnTriangle(
						simplex[0].Difference, simplex[1].Difference, simplex[2].Difference, triple
					);
					closest = simplex[0].Difference * triple[0] + simplex[1].Difference * triple[1] +
							  simplex[2].Difference * triple[2];
					for (size_t index = 0; index < 3; index++) {
						if (triple[index] > 0.0f) {
							keptWeights[keptCount] = triple[index];
							kept[keptCount++] = simplex[index];
						}
					}
				} else {
					bool outside[4] = {};
					// **A flat tetrahedron contains nothing.** A segment-backed
					// shape (a capsule's core) against a box face gives four
					// coplanar support points, and the side tests on a flat
					// simplex can all say "inside" for an origin off its plane -
					// which read as two shapes a metre apart overlapping. Every
					// face is a candidate for the nearest point instead.
					const core::Vector3 &origin = simplex[0].Difference;
					const float volume = std::abs(
						(simplex[1].Difference - origin)
							.Dot((simplex[2].Difference - origin).Cross(simplex[3].Difference - origin))
					);
					const float span = std::max(
						{(simplex[1].Difference - origin).MagnitudeSquared(),
						 (simplex[2].Difference - origin).MagnitudeSquared(),
						 (simplex[3].Difference - origin).MagnitudeSquared(),
						 CONVEX_EPSILON}
					);
					if (volume <= CONVEX_EPSILON * span * std::sqrt(span)) {
						outside[0] = outside[1] = outside[2] = outside[3] = true;
					} else if (OutsideFaces(simplex, outside) == 0) {
						if (around != nullptr) *around = simplex;
						answer.Overlapping = true;
						return answer;
					}

					// The face the origin is *nearest* to, over the faces it is
					// outside of. Written as a search over the four rather than as a
					// chain of tests, because the chain is where a tetrahedron case
					// is traditionally wrong.
					constexpr int FACES[4][3] = {{1, 2, 3}, {0, 3, 2}, {0, 1, 3}, {0, 2, 1}};
					float nearestSquared = -1.0f;

					for (int face = 0; face < 4; face++) {
						if (!outside[face]) {
							continue;
						}

						const Vertex *corners[3] = {
							&simplex[static_cast<size_t>(FACES[face][0])],
							&simplex[static_cast<size_t>(FACES[face][1])],
							&simplex[static_cast<size_t>(FACES[face][2])],
						};

						float triple[3] = {0.0f, 0.0f, 0.0f};
						ClosestOnTriangle(
							corners[0]->Difference, corners[1]->Difference, corners[2]->Difference, triple
						);
						const core::Vector3 point = corners[0]->Difference * triple[0] +
													corners[1]->Difference * triple[1] +
													corners[2]->Difference * triple[2];

						const float reachSquared = point.MagnitudeSquared();
						if (nearestSquared >= 0.0f && reachSquared >= nearestSquared) {
							continue;
						}

						nearestSquared = reachSquared;
						closest = point;
						keptCount = 0;
						for (size_t index = 0; index < 3; index++) {
							if (triple[index] > 0.0f) {
								keptWeights[keptCount] = triple[index];
								kept[keptCount++] = *corners[index];
							}
						}
					}
				}

				if (keptCount == 0) {
					// Every weight was zero, which only happens for a simplex whose
					// vertices coincide. The shapes touch at a point.
					answer.Overlapping = true;
					return answer;
				}

				simplex = kept;
				count = keptCount;
				for (size_t index = 0; index < 4; index++) {
					weights[index] = index < keptCount ? keptWeights[index] : 0.0f;
				}
			}

			if (!nearer()) {
				simplex = nearest.Simplex;
				std::copy(nearest.Weights.begin(), nearest.Weights.end(), weights);
				closest = nearest.Closest;
				count = nearest.Count;
			}

			// The two surface points are the same combination of the same simplex
			// the closest difference point is, which is why the witnesses were
			// carried along rather than recovered afterwards.
			for (size_t index = 0; index < count; index++) {
				answer.OnFirst = answer.OnFirst + simplex[index].First * weights[index];
				answer.OnSecond = answer.OnSecond + simplex[index].Second * weights[index];
			}
			answer.Distance = closest.Magnitude();
			answer.Overlapping = answer.Distance <= CONVEX_EPSILON;
			return answer;
		}

		// A tetrahedron of the Minkowski difference that contains the origin, or
		// nothing when the shapes do not overlap.
		//
		// **This is what EPA has to start from, and building one from four
		// hand-picked support directions does not work.** The obvious seed -
		// two opposed supports, one across, one off the plane - produces a
		// sliver for two boxes of the same height, with the origin sitting
		// exactly on one of its faces; EPA then expands from a face at distance
		// zero and converges on the wrong side. Measured against the exact
		// box-box pair it reported 0.27 m for an overlap of 0.70.
		bool
		OriginSimplex(const ShapeInstance &first, const ShapeInstance &second, std::array<Vertex, 4> &out) {
			core::Vector3 direction = first.Frame.Position - second.Frame.Position;
			if (direction.MagnitudeSquared() < CONVEX_EPSILON) {
				direction = core::Vector3::XAxis;
			}

			std::array<Vertex, 4> simplex{};
			simplex[0] = Support(first, second, direction);
			size_t count = 1;
			direction = simplex[0].Difference * -1.0f;

			for (size_t iteration = 0; iteration < GJK_ITERATIONS; iteration++) {
				if (direction.MagnitudeSquared() < CONVEX_EPSILON) {
					// The simplex passes through the origin, so the shapes touch.
					// Any direction continues the walk; a stated one keeps the
					// answer a function of the shapes.
					direction = core::Vector3::YAxis;
				}

				const Vertex next = Support(first, second, direction);
				if (next.Difference.Dot(direction) < 0.0f) {
					return false;
				}

				simplex[count++] = next;
				if (ReduceToOrigin(simplex, count, direction)) {
					out = simplex;
					return true;
				}
			}

			// The walk proves nothing by running out: it can circle among the same
			// few corners round an origin well inside. The distance walk only ever
			// gets nearer, so it decides.
			std::optional<std::array<Vertex, 4>> around;
			WalkToOrigin(first, second, 0.0f, 1e-12f, &around);
			if (around.has_value()) out = *around;
			return around.has_value();
		}

		// One face of the expanding polytope.
		struct Face {
			uint32_t Vertex[3] = {0, 0, 0};

			// The outward unit normal, and how far the plane is from the origin.
			core::Vector3 Normal;
			float Distance = 0.0f;

			// Whether this face is still part of the hull. Retired rather than
			// erased, because every horizon walk refers to faces by index.
			bool Live = true;
		};

		// Builds a face from three polytope vertices, in the winding it is given.
		//
		// **It does not fix the winding, and that refusal is the whole point.**
		// An earlier version flipped the normal whenever it pointed the wrong
		// way, which produces a correct plane and a *silently reordered* vertex
		// list - and the horizon walk that grows this polytope depends on two
		// adjacent faces naming their shared edge in opposite directions. One
		// swap breaks that for every face touching it, the boundary of the
		// visible region stops being a closed loop, and the cone patches a hole
		// that is not there. The polytope then has vertices sitting outside its
		// own faces, EPA converges on one of them, and the answer is a normal
		// tilted 67 degrees off the true one at two fifths of the depth. The
		// exact box-box pair is what caught it.
		//
		// So the winding is the caller's responsibility: the seed tetrahedron is
		// wound outward once, against a point known to be inside it, and every
		// face after that is coned onto a horizon edge in the direction the
		// retired face already had - which is outward by induction.
		//
		// Returns false for a face with no area, which is a polytope that has
		// folded on itself; the caller drops it rather than dividing by zero.
		bool MakeFace(const std::vector<Vertex> &points, uint32_t a, uint32_t b, uint32_t c, Face &face) {
			const core::Vector3 &first = points[a].Difference;
			const core::Vector3 &second = points[b].Difference;
			const core::Vector3 &third = points[c].Difference;

			core::Vector3 normal = (second - first).Cross(third - first);
			const float area = normal.Magnitude();
			if (!(area > CONVEX_EPSILON)) {
				return false;
			}

			normal = normal * (1.0f / area);

			face.Vertex[0] = a;
			face.Vertex[1] = b;
			face.Vertex[2] = c;
			face.Normal = normal;

			// Floored at zero: a face through the origin is at distance zero and
			// a rounding error either side of it must not become a negative
			// depth. Two shapes of the same size at the same height put the
			// origin exactly on a seed face, so this is the ordinary case.
			face.Distance = std::max(normal.Dot(first), 0.0f);
			face.Live = true;
			return true;
		}
	}

	ConvexSeparation
	ClosestPoints(const ShapeInstance &first, const ShapeInstance &second, float beyond, float touching) {
		if (NamesCompound(first, second)) return CompoundClosestPoints(first, second, beyond);
		return WalkToOrigin(first, second, beyond, touching, nullptr);
	}

	namespace {
		// Cores nearer than this, in metres, no longer give their direction well.
		constexpr float CORE_CLOSE = 0.0001f;

		// A sphere as its centre, or a capsule as the segment inside it. Other
		// shapes are left as they are.
		//
		// @return The radius taken off.
		float PeelRound(ShapeInstance &shape) {
			if (shape.Shape != scene::ShapeKind::Sphere && shape.Shape != scene::ShapeKind::Capsule)
				return 0.0f;
			const float radius = shape.Extent.X;
			shape.Extent.X = 0.0f;
			return radius;
		}
	}

	ConvexPenetration PenetrationBetween(const ShapeInstance &first, const ShapeInstance &second) {
		if (NamesCompound(first, second)) return CompoundPenetration(first, second);
		ConvexPenetration answer;

		// A round side is measured from its core, as the gap between the cores less
		// the radii. The searches below close on a round surface a little at a
		// time and can run out of steps on a shallow overlap, which then reads as
		// none. A core inside the other shape is searched for its own way out, and
		// only cores too thin to have one leave it to the round shapes.
		ShapeInstance firstCore = first, secondCore = second;
		const float radii = PeelRound(firstCore) + PeelRound(secondCore);
		if (radii > 0.0f) {
			const ConvexSeparation apart = ClosestPoints(firstCore, secondCore, radii, 1e-12f);
			if (!apart.Overlapping && apart.Distance > radii) return answer;
			if (!apart.Overlapping && apart.Distance > CORE_CLOSE) {
				answer.Normal = (apart.OnSecond - apart.OnFirst) * (1.0f / apart.Distance);
				answer.Depth = radii - apart.Distance;
				answer.Overlapping = true;
				return answer;
			}
			answer = PenetrationBetween(firstCore, secondCore);
			if (answer.Overlapping) {
				answer.Depth += radii;
				return answer;
			}
		}

		// **The tetrahedron comes from the intersection walk, not from four
		// chosen directions.** See `OriginSimplex`, which carries the
		// measurement that made this the second attempt.
		std::array<Vertex, 4> seed{};
		if (!OriginSimplex(first, second, seed)) {
			// The shapes do not overlap. Reported as "no penetration" rather
			// than as a failure - `ContactBetween` asks this of every pair whose
			// *boxes* touch, and most of those do not.
			return answer;
		}

		std::vector<Vertex> points;
		points.reserve(EPA_FACES);
		points.push_back(seed[0]);
		points.push_back(seed[1]);
		points.push_back(seed[2]);
		points.push_back(seed[3]);

		std::vector<Face> faces;
		faces.reserve(EPA_FACES);
		const auto addFace = [&faces, &points](uint32_t a, uint32_t b, uint32_t c) {
			Face face;
			if (MakeFace(points, a, b, c, face)) {
				faces.push_back(face);
			}
		};

		// **The four seed faces, wound outward once, against the vertex each one
		// omits.** From here on the winding maintains itself: every face is
		// coned onto a horizon edge in the direction the retired face had, so it
		// faces the same way its neighbour did. See `MakeFace`.
		const auto seedFace = [&points, &addFace](uint32_t a, uint32_t b, uint32_t c, uint32_t away) {
			const core::Vector3 normal = (points[b].Difference - points[a].Difference)
											 .Cross(points[c].Difference - points[a].Difference);
			if (normal.Dot(points[away].Difference - points[a].Difference) > 0.0f) {
				addFace(a, c, b);
			} else {
				addFace(a, b, c);
			}
		};

		seedFace(0, 1, 2, 3);
		seedFace(0, 1, 3, 2);
		seedFace(0, 2, 3, 1);
		seedFace(1, 2, 3, 0);
		if (faces.size() < 4) {
			return answer;
		}

		std::vector<std::pair<uint32_t, uint32_t>> horizon;

		// **The best plane found so far, so that running out of budget answers
		// with it rather than with nothing.** The polytope is an inner
		// approximation of the Minkowski difference at every step, so its
		// nearest face is always a real - if shallow - separating plane. A
		// version that fell out of the loop and returned the default said "not
		// overlapping" for two spheres that plainly were, which is a contact
		// dropped rather than a depth under-reported.
		ConvexPenetration best;

		for (size_t iteration = 0; iteration < EPA_ITERATIONS; iteration++) {
			// The live face nearest the origin. Its plane is the current best
			// answer, and the search is over when nothing reaches past it.
			size_t nearest = faces.size();
			float closest = 0.0f;
			for (size_t index = 0; index < faces.size(); index++) {
				if (!faces[index].Live) {
					continue;
				}
				if (nearest == faces.size() || faces[index].Distance < closest) {
					nearest = index;
					closest = faces[index].Distance;
				}
			}
			if (nearest == faces.size()) {
				return best;
			}

			const core::Vector3 normal = faces[nearest].Normal;
			best.Normal = normal;
			best.Depth = closest;
			best.Overlapping = true;

			const Vertex next = Support(first, second, normal);
			const float reach = next.Difference.Dot(normal);

			if (reach - closest <= EPA_TOLERANCE || faces.size() + 8 > EPA_FACES) {
				return best;
			}

			// **A support point the polytope already holds stops the search, and
			// it is a real stopping rule rather than a guard.** A box has eight
			// support points however many directions it is asked from, so a
			// polytope of one runs out of new vertices; coning to a repeat would
			// build faces with no area. When the furthest point in this
			// direction is already a vertex, the polytope reaches as far that
			// way as the Minkowski difference does, so the current plane is on
			// its boundary and is the answer.
			//
			// **It is only sound because the polytope is convex**, which is what
			// `MakeFace` refusing to reorder its vertices buys. With a broken
			// winding a vertex can sit outside a face, and then this rule fires
			// on a face that is nowhere near the boundary.
			bool repeated = false;
			for (const Vertex &held : points) {
				if ((held.Difference - next.Difference).MagnitudeSquared() <= CONVEX_EPSILON) {
					repeated = true;
					break;
				}
			}
			if (repeated) {
				return best;
			}

			// Every face the new point can see comes off, and the boundary of
			// what came off is coned to the new point - the same horizon walk
			// the hull builder does, over a polytope instead of a hull.
			// **Coplanar counts as visible, and that is the case this gets wrong
			// otherwise.** A support point often lands exactly on a neighbouring
			// face's plane - two boxes offset along one axis put it there
			// routinely - and coning past a face the point is *on* builds a
			// second face in the same plane. Two coplanar faces have no
			// well-defined shared edge, the next horizon walk cannot tell which
			// of them owns it, and the patch that follows leaves an inward-wound
			// face at a negative distance, which then looks like the nearest
			// face and answers a depth of zero. Retiring the coplanar face
			// instead merges the region and the cone comes out convex.
			horizon.clear();
			for (Face &face : faces) {
				if (!face.Live || face.Normal.Dot(next.Difference) - face.Distance < -EPA_TOLERANCE) {
					continue;
				}
				face.Live = false;
				for (int corner = 0; corner < 3; corner++) {
					horizon.emplace_back(face.Vertex[corner], face.Vertex[(corner + 1) % 3]);
				}
			}

			// An edge that appears in both directions is interior to the removed
			// region and is not part of its boundary.
			const auto interior = [&horizon](const std::pair<uint32_t, uint32_t> &edge) {
				return std::find(horizon.begin(), horizon.end(), std::pair{edge.second, edge.first}) !=
					   horizon.end();
			};

			const auto point = static_cast<uint32_t>(points.size());
			points.push_back(next);

			size_t added = 0;
			for (const auto &edge : horizon) {
				if (interior(edge)) {
					continue;
				}
				const size_t before = faces.size();
				addFace(edge.first, edge.second, point);
				added += faces.size() > before ? 1 : 0;
			}

			if (added == 0) {
				// Nothing could be coned, so the polytope has stopped being one.
				// The last good plane is still the best answer available.
				return best;
			}
		}

		// The iteration budget, which for a curved shape is the ordinary way out
		// rather than a failure. See `EPA_ITERATIONS`.
		return best;
	}

	namespace {
		// Fixed orientations keep all fifteen box SAT axes fixed. Wide, thin boxes
		// need their exact overlap intervals rather than GJK distance witnesses.
		ConvexSweep SweepBoxesTranslating(
			const ShapeInstance &first,
			const core::Vector3 &firstLinear,
			const ShapeInstance &second,
			const core::Vector3 &secondLinear,
			float seconds,
			bool permitSeparatingContact,
			float skin = SWEEP_SKIN
		) {
			ConvexSweep answer;
			if (!(seconds > 0.0f) || !std::isfinite(seconds)) return answer;
			const auto dot = [](const core::Vector3 &left, const core::Vector3 &right) {
				return static_cast<double>(left.X) * right.X + static_cast<double>(left.Y) * right.Y +
					   static_cast<double>(left.Z) * right.Z;
			};
			const auto radius = [&](const ShapeInstance &shape, const core::Vector3 &axis) {
				return std::abs(dot(shape.Axis[0], axis)) * shape.Extent.X +
					   std::abs(dot(shape.Axis[1], axis)) * shape.Extent.Y +
					   std::abs(dot(shape.Axis[2], axis)) * shape.Extent.Z;
			};
			// Without a skin to swallow it, the rounding of a path along a face would
			// end in that face some way ahead.
			const double level =
				skin > 0.0f ? 0.0 : CONVEX_EPSILON * (firstLinear - secondLinear).Magnitude();
			std::array<core::Vector3, 15> axes;
			size_t count = 0;
			for (size_t axis = 0; axis < 3; axis++) {
				axes[count++] = first.Axis[axis];
				axes[count++] = second.Axis[axis];
			}
			for (size_t left = 0; left < 3; left++)
				for (size_t right = 0; right < 3; right++)
					axes[count++] = first.Axis[left].Cross(second.Axis[right]);

			double entry = 0.0;
			double exit = seconds;
			double physicalEntry = 0.0;
			double nearestGap = -std::numeric_limits<double>::infinity();
			core::Vector3 entryNormal;
			core::Vector3 initialNormal;
			for (const auto &raw : axes) {
				const double lengthSquared = dot(raw, raw);
				if (!std::isfinite(lengthSquared)) return answer;
				// A tiny cross axis can still separate very long boxes. Double
				// normalization keeps every finite nonzero axis instead of dropping it
				// under the discrete contact solver's axis preference tolerance.
				if (lengthSquared == 0) continue;
				const double inverseLength = 1.0 / std::sqrt(lengthSquared);
				const core::Vector3 axis{
					static_cast<float>(raw.X * inverseLength),
					static_cast<float>(raw.Y * inverseLength),
					static_cast<float>(raw.Z * inverseLength)
				};
				const double offset = dot(first.Frame.Position, axis) - dot(second.Frame.Position, axis);
				const double speed = dot(firstLinear, axis) - dot(secondLinear, axis);
				const double reach = radius(first, axis) + radius(second, axis);
				if (!std::isfinite(offset) || !std::isfinite(speed) || !std::isfinite(reach) || reach < 0)
					return answer;
				const double gap = std::abs(offset) - reach;
				const core::Vector3 normal = offset < 0 ? -axis : axis;
				const double outward = offset < 0 ? -speed : speed;
				if (permitSeparatingContact && gap >= -CONVEX_EPSILON && outward >= 0) return answer;
				if (gap > nearestGap) {
					nearestGap = gap;
					initialNormal = normal;
				}
				const double paddedReach = reach + skin;
				if (std::abs(speed) <= level) {
					if (std::abs(offset) > paddedReach) return answer;
					continue;
				}
				double begin = (-paddedReach - offset) / speed;
				double end = (paddedReach - offset) / speed;
				if (begin > end) std::swap(begin, end);
				physicalEntry =
					std::max(physicalEntry, std::min((-reach - offset) / speed, (reach - offset) / speed));
				if (begin > entry) {
					entry = begin;
					entryNormal = offset + speed * begin < 0 ? -axis : axis;
				}
				exit = std::min(exit, end);
				if (entry > exit) return answer;
			}
			if (!std::isfinite(nearestGap)) return answer;
			const core::Vector3 normal = entry > 0 ? entryNormal : initialNormal;
			const double closing = -(dot(firstLinear, normal) - dot(secondLinear, normal));
			if (permitSeparatingContact && entry == 0 && closing <= CONVEX_EPSILON) return answer;
			answer.Hit = true;
			answer.Fraction = static_cast<float>(entry / seconds);
			answer.Normal = normal;
			answer.ClosingSpeed = static_cast<float>(
				std::clamp(closing, 0.0, static_cast<double>(std::numeric_limits<float>::max()))
			);
			// Build the surface witness at the unpadded contact time, bounded by the
			// submitted interval. The reported fraction keeps the conservative skin.
			const float witnessTime =
				static_cast<float>(std::min(physicalEntry, static_cast<double>(seconds)));
			core::CFrame firstFrame = first.Frame;
			core::CFrame secondFrame = second.Frame;
			firstFrame.Position = firstFrame.Position + firstLinear * witnessTime;
			secondFrame.Position = secondFrame.Position + secondLinear * witnessTime;
			const ShapeInstance placedFirst{firstFrame, first.Extent, first.Shape};
			const ShapeInstance placedSecond{secondFrame, second.Extent, second.Shape};
			const auto contact = ManifoldBetween(placedFirst, placedSecond, -normal, 0.0f);
			bool localWitness = contact.PointCount != 0;
			if (localWitness) {
				const auto onFirst = ToLocalPoint(firstFrame, contact.Positions[0]);
				localWitness = std::isfinite(onFirst.X) && std::isfinite(onFirst.Y) &&
							   std::isfinite(onFirst.Z) &&
							   std::abs(onFirst.X) <= first.Extent.X + SWEEP_SKIN &&
							   std::abs(onFirst.Y) <= first.Extent.Y + SWEEP_SKIN &&
							   std::abs(onFirst.Z) <= first.Extent.Z + SWEEP_SKIN;
			}
			if (localWitness) {
				answer.Position = contact.Positions[0];
			} else {
				// A skin-only edge gap can leave the face clip empty; its support
				// fallback can be a distant corner. Clamp near the mover instead.
				const auto local = ToLocalPoint(secondFrame, firstFrame.Position);
				const auto direction = ToLocalVector(secondFrame, normal);
				const std::array extent{second.Extent.X, second.Extent.Y, second.Extent.Z};
				const std::array centre{local.X, local.Y, local.Z};
				const std::array toward{direction.X, direction.Y, direction.Z};
				std::array<float, 3> point{};
				bool inside = true;
				size_t face = 0;
				for (size_t axis = 0; axis < 3; axis++) {
					point[axis] = std::clamp(centre[axis], -extent[axis], extent[axis]);
					inside = inside && point[axis] == centre[axis];
					if (std::abs(toward[axis]) > std::abs(toward[face])) face = axis;
				}
				// Initial overlap can put the mover's centre inside the fixed box.
				// Keep the witness on the responding face rather than in its interior.
				if (inside) point[face] = toward[face] < 0 ? -extent[face] : extent[face];
				answer.Position = secondFrame.PointToWorldSpace(core::Vector3{point[0], point[1], point[2]});
			}
			return answer;
		}

		// The sweep against one convex shape, which is what conservative
		// advancement is written against.
		//
		// Split out at v0.19 so that `SweepConvex` can route a triangle mesh to
		// the walk below without recursing into itself.
		ConvexSweep SweepConvexOnly(
			const ShapeInstance &moving, const core::Vector3 &motion, const ShapeInstance &fixed
		) {
			if (moving.Shape == scene::ShapeKind::Box && fixed.Shape == scene::ShapeKind::Box)
				return SweepBoxesTranslating(moving, motion, fixed, core::Vector3::Zero, 1.0f, false);
			ConvexSweep answer;

			const float travel = motion.Magnitude();
			if (!(travel > CONVEX_EPSILON)) {
				// No motion is an overlap question, and answering it here rather
				// than dividing by the travel keeps the caller from having to ask
				// two different functions depending on how fast something is going.
				const ConvexSeparation still = ClosestPoints(moving, fixed);
				if (still.Overlapping || still.Distance <= SWEEP_SKIN) {
					answer.Hit = true;
					answer.Fraction = 0.0f;
					answer.Position = still.OnSecond;
					answer.Normal = (still.OnFirst - still.OnSecond).Unit();
				}
				return answer;
			}

			const core::Vector3 direction = motion * (1.0f / travel);

			// The shape is re-placed rather than the query being told about the
			// motion, because a support function takes a frame and this is the one
			// thing a frame can express exactly.
			ShapeInstance advanced = moving;
			float covered = 0.0f;

			for (size_t advance = 0; advance < SWEEP_ADVANCES; advance++) {
				// **The position moves and the rotation does not**, which is the
				// stated limit of this sweep and keeps the axes right. Composing two
				// frames instead would apply the rotation to the offset and walk the
				// shape along a line that is not the motion.
				advanced.Frame.Position = moving.Frame.Position + direction * covered;

				const ConvexSeparation gap = ClosestPoints(advanced, fixed);
				if (gap.Overlapping || gap.Distance <= SWEEP_SKIN) {
					answer.Hit = true;
					answer.Fraction = std::clamp(covered / travel, 0.0f, 1.0f);
					answer.Position = gap.OnSecond;

					// **From the fixed shape toward the mover**, which is the
					// direction a contact would push it and the opposite of the
					// direction it was travelling in. Taken from the two closest
					// points rather than from the motion, because a glancing hit
					// pushes sideways.
					const core::Vector3 apart = gap.OnFirst - gap.OnSecond;
					answer.Normal =
						apart.MagnitudeSquared() > CONVEX_EPSILON ? apart.Unit() : direction * -1.0f;
					return answer;
				}

				// **How fast the gap can possibly close**, which is the whole of
				// conservative advancement: the two closest points approach at most
				// at the speed of the motion projected onto the line between them,
				// so the gap cannot vanish before that much of the motion is spent.
				const core::Vector3 toward = (gap.OnSecond - gap.OnFirst).Unit();
				const float closing = direction.Dot(toward);
				if (closing <= CONVEX_EPSILON) {
					// Moving away from the nearest feature, or along it. Nothing
					// ahead can bring these two together.
					return answer;
				}

				// Every step is a *lower* bound on the time of impact, so the walk
				// approaches a contact from before it and never steps past one.
				covered += gap.Distance / closing;
				if (covered > travel) {
					return answer;
				}
			}

			// The advance budget, which a grazing approach reaches. See
			// `SWEEP_ADVANCES` for why answering "no hit" is the conservative half
			// there and would not be for a head-on approach.
			return answer;
		}

		// How far back a pair that only just touches is moved to find its normal.
		constexpr float TOUCH_PROBE = 0.001f;

		// The gap between two shapes, told apart from touching down to the sweep's
		// skin. The plain search calls a millimetre a touch, which is all of
		// `CONTINUOUS_BITE`: a body stopped there is left short of the contact.
		// A round side is measured from its core, where the search is exact.
		//
		// @param toward Set to the direction from the first to the second, when
		// they are apart. The points between two surfaces this close no longer
		// give it.
		ConvexSeparation SweptGap(
			const ShapeInstance &first, const ShapeInstance &second, float beyond, core::Vector3 &toward
		) {
			ShapeInstance firstCore = first, secondCore = second;
			const float firstRadius = PeelRound(firstCore), secondRadius = PeelRound(secondCore);
			const float radii = firstRadius + secondRadius;
			ConvexSeparation gap = ClosestPoints(
				firstCore, secondCore, beyond + radii, radii > 0.0f ? 1e-12f : SWEEP_SKIN * SWEEP_SKIN
			);
			if (gap.Overlapping) return gap;
			toward = (gap.OnSecond - gap.OnFirst).Unit();
			if (!(radii > 0.0f)) return gap;
			gap.OnFirst = gap.OnFirst + toward * firstRadius;
			gap.OnSecond = gap.OnSecond - toward * secondRadius;
			gap.Overlapping = gap.Distance <= radii;
			gap.Distance = std::max(gap.Distance - radii, 0.0f);
			return gap;
		}

		// Whether a shape is the same from both ends of every axis, so that
		// `ProjectionRadius` measures it.
		bool Centred(const ShapeInstance &shape) {
			return shape.Shape == scene::ShapeKind::Box || shape.Shape == scene::ShapeKind::Sphere ||
				   shape.Shape == scene::ShapeKind::Cylinder || shape.Shape == scene::ShapeKind::Capsule;
		}

		// Whether one direction alone shows that two shapes stay apart for the
		// whole of a motion: their shadows on it are further apart than the motion
		// can close. Most neighbours in a heap slide past or away, and this settles
		// them without a distance search.
		//
		// @param relative How fast the first moves against the second.
		// @param turning  The most any point of either moves by turning, metres a
		//                 second.
		bool StayApart(
			const ShapeInstance &first,
			const ShapeInstance &second,
			const core::Vector3 &relative,
			float turning,
			float seconds
		) {
			if (!Centred(first) || !Centred(second)) return false;
			// Past anything the sweep would take for a touch, which is a millimetre.
			constexpr float CLEAR = 0.0015f;
			const core::Vector3 offset = second.Frame.Position - first.Frame.Position;
			const auto parts = [&](const core::Vector3 &axis) {
				const float along = offset.Dot(axis);
				const float closing = along >= 0.0f ? relative.Dot(axis) : -relative.Dot(axis);
				const float gap =
					std::abs(along) - ProjectionRadius(first, axis) - ProjectionRadius(second, axis);
				return gap > CLEAR + (std::max(closing, 0.0f) + turning) * seconds;
			};
			if (parts(offset.Unit())) return true;
			for (const ShapeInstance *shape : {&first, &second}) {
				if (shape->Shape != scene::ShapeKind::Box) continue;
				for (const core::Vector3 &axis : shape->Axis)
					if (parts(axis)) return true;
			}
			return false;
		}

		ConvexSweep SweepConvexMotionOnly(
			const ShapeInstance &first,
			const core::Vector3 &firstLinear,
			const core::Vector3 &firstAngular,
			const ShapeInstance &second,
			const core::Vector3 &secondLinear,
			const core::Vector3 &secondAngular,
			float seconds,
			bool permitSeparatingContact
		) {
			ConvexSweep answer;
			if (!(seconds > 0.0f)) {
				return SweepConvexOnly(first, core::Vector3::Zero, second);
			}

			if (first.Shape == scene::ShapeKind::Box && second.Shape == scene::ShapeKind::Box &&
				firstAngular == core::Vector3::Zero && secondAngular == core::Vector3::Zero)
				return SweepBoxesTranslating(
					first, firstLinear, second, secondLinear, seconds, permitSeparatingContact
				);

			const float firstRadius = MaximumRadius(first);
			const float secondRadius = MaximumRadius(second);
			const float angularBound =
				firstAngular.Magnitude() * firstRadius + secondAngular.Magnitude() * secondRadius;
			const core::Vector3 relativeLinear = firstLinear - secondLinear;
			if (StayApart(first, second, relativeLinear, angularBound, seconds)) return answer;
			const float relativeSpeed = relativeLinear.Magnitude();
			float elapsed = 0.0f;
			core::Vector3 lastNormal = core::Vector3::YAxis;
			core::Vector3 lastPosition;
			float lastClosing = 0.0f;

			for (size_t advance = 0; advance < MOTION_SWEEP_ADVANCES; advance++) {
				const core::CFrame firstFrame = Advanced(first.Frame, firstLinear, firstAngular, elapsed);
				const core::CFrame secondFrame = Advanced(second.Frame, secondLinear, secondAngular, elapsed);
				const ShapeInstance placedFirst{
					firstFrame, first.Extent, first.Shape, first.Hull, first.Mesh
				};
				const ShapeInstance placedSecond{
					secondFrame, second.Extent, second.Shape, second.Hull, second.Mesh
				};

				// A gap that what is left of the motion cannot close is no hit.
				const float reach = SWEEP_SKIN + (relativeSpeed + angularBound) * (seconds - elapsed);
				// A pair that begins within a millimetre is one that already
				// touches, such as a ball resting on the floor it rolls along.
				core::Vector3 toward;
				ConvexSeparation gap;
				if (elapsed == 0) {
					gap = ClosestPoints(placedFirst, placedSecond, reach);
					if (!gap.Overlapping) toward = (gap.OnSecond - gap.OnFirst).Unit();
				} else {
					gap = SweptGap(placedFirst, placedSecond, reach, toward);
				}
				if (!gap.Overlapping && gap.Distance > reach) return answer;
				// Two overlapping boxes ask the exact pair here and, at the start
				// of the walk, again below for its normal. Only whether they touch
				// and the normal are read, which `BoxBoxAxis` answers exactly as
				// `ContactBetween` would without clipping a manifold, once.
				std::optional<AxisChoice> boxContact;
				if (gap.Overlapping && placedFirst.Shape == scene::ShapeKind::Box &&
					placedSecond.Shape == scene::ShapeKind::Box)
					boxContact = BoxBoxAxis(placedFirst, placedSecond);
				if (boxContact.has_value() && !boxContact->Touching) {
					const SeparatedContact exact =
						SeparatedBetween(placedFirst, placedSecond, std::numeric_limits<float>::max());
					if (exact.Found) {
						gap.OnFirst = exact.OnFirst;
						gap.OnSecond = exact.OnSecond;
						gap.Distance = exact.Distance;
						gap.Overlapping = false;
						toward = (gap.OnSecond - gap.OnFirst).Unit();
					}
				}
				if (gap.Overlapping) {
					if (elapsed == 0) {
						// The exact pair first: GJK and EPA find no normal for a pair
						// that only just touches, such as a ball resting on a face.
						bool touching = false;
						core::Vector3 normal;
						if (boxContact.has_value()) {
							touching = boxContact->Touching;
							normal = boxContact->Normal;
						} else {
							const ContactSolution exact = ContactBetween(placedFirst, placedSecond);
							touching = exact.Touching;
							normal = exact.Normal;
						}
						ConvexPenetration contact;
						if (touching) {
							contact.Normal = normal;
							contact.Overlapping = true;
						} else {
							contact = PenetrationBetween(placedFirst, placedSecond);
						}
						// Not quite touching yet, so the gap that is left has a direction.
						if (!contact.Overlapping) {
							core::Vector3 nearer;
							if (!SweptGap(placedFirst, placedSecond, reach, nearer).Overlapping) {
								contact.Normal = nearer;
								contact.Overlapping = true;
							}
						}
						// Two curved surfaces meeting at exactly one point give both of
						// those nothing. A millimetre back along the motion they are
						// apart, and which way is the normal. A pair that is parting
						// overlaps there instead and stays unknown.
						if (!contact.Overlapping || !(contact.Normal.MagnitudeSquared() > CONVEX_EPSILON)) {
							ShapeInstance earlier = placedFirst;
							earlier.Frame.Position =
								earlier.Frame.Position - relativeLinear.Unit() * TOUCH_PROBE;
							const ConvexSeparation before = ClosestPoints(earlier, placedSecond);
							if (!before.Overlapping && before.Distance > CONVEX_EPSILON) {
								contact.Normal = (before.OnSecond - before.OnFirst).Unit();
								contact.Overlapping = true;
							}
						}
						const float normalTurn =
							firstAngular.Cross(contact.Normal).Magnitude() * firstRadius +
							secondAngular.Cross(contact.Normal).Magnitude() * secondRadius;
						const bool normalKnown =
							contact.Overlapping && contact.Normal.MagnitudeSquared() > CONVEX_EPSILON;
						const float closing = relativeLinear.Dot(contact.Normal) + normalTurn;
						// Placement may continue along an existing supporting plane. Test
						// this per convex pair so a mesh floor cannot hide a later wall.
						if (permitSeparatingContact && normalKnown && closing <= CONVEX_EPSILON)
							return answer;
						if (normalKnown) {
							answer.Hit = true;
							answer.Fraction = 0.0f;
							answer.Position = gap.OnSecond;
							answer.Normal = contact.Normal * -1.0f;
							// Linear only: the turn term above bounds every point of
							// both shapes, far above what the touching points do.
							answer.ClosingSpeed = std::max(relativeLinear.Dot(contact.Normal), 0.0f);
							answer.StartedOverlapping = true;
							return answer;
						}
					}
					answer.Hit = true;
					answer.Fraction = std::clamp(elapsed / seconds, 0.0f, 1.0f);
					answer.Position = gap.OnSecond;
					answer.Normal = lastNormal;
					answer.ClosingSpeed = lastClosing;
					return answer;
				}

				lastNormal = toward * -1.0f;
				lastPosition = gap.OnSecond;
				const core::Vector3 firstPointVelocity =
					firstLinear + firstAngular.Cross(gap.OnFirst - firstFrame.Position);
				const core::Vector3 secondPointVelocity =
					secondLinear + secondAngular.Cross(gap.OnSecond - secondFrame.Position);
				lastClosing = std::max((firstPointVelocity - secondPointVelocity).Dot(toward), 0.0f);
				if (gap.Distance <= SWEEP_SKIN) {
					if (lastClosing > CONVEX_EPSILON) {
						elapsed += (gap.Distance + SWEEP_SKIN) / lastClosing;
						if (elapsed <= seconds) {
							continue;
						}
					}
					answer.Hit = true;
					answer.Fraction = std::clamp(elapsed / seconds, 0.0f, 1.0f);
					answer.Position = gap.OnSecond;
					answer.Normal = lastNormal;
					answer.ClosingSpeed = lastClosing;
					return answer;
				}
				const float closingBound = relativeLinear.Dot(toward) + angularBound;
				if (closingBound <= CONVEX_EPSILON) {
					return answer;
				}

				elapsed += gap.Distance / closingBound;
				if (elapsed > seconds) {
					return answer;
				}
			}

			answer.Hit = true;
			answer.Fraction = std::clamp(elapsed / seconds, 0.0f, 1.0f);
			answer.Position = lastPosition;
			answer.Normal = lastNormal;
			answer.ConservativeFallback = true;
			answer.ClosingSpeed = lastClosing;
			return answer;
		}

		// The earliest of `sweep(triangle, index)` over the triangles of a mesh that
		// `moving` may meet. The walk goes along the path and ends where the hit it
		// holds comes first, so there is no limit on how many are near the path.
		//
		// **Ties broken by triangle index**, for the reason `SweepFastBodies`
		// gives about entity ids: two triangles sharing an edge answer the same
		// fraction for a body arriving at that edge, and which of them a walk
		// reached first is a property of the mesh's build rather than of the
		// scene. The lower index is the one that is the same on two runs.
		//
		// @param travel Where `moving` goes, in metres.
		// @param turn   How far outside its own box it may reach by turning.
		// @param arrival The metres of the path in which a triangle is known not to be
		//                met, zero for not known. Which triangle is asked first follows
		//                from it, and the answer does not.
		template <class Arrival, class Sweep>
		ConvexSweep FirstTriangle(
			const ShapeInstance &moving,
			const core::Vector3 &travel,
			float turn,
			const ShapeInstance &mesh,
			Arrival &&arrival,
			Sweep &&sweep
		) {
			ConvexSweep answer;
			if (mesh.Mesh == nullptr) return answer;
			// The distance search calls a millimetre a touch.
			constexpr float TOUCHING = 0.0015f;
			const float grow = turn + TOUCHING;
			const core::Vector3 room{grow, grow, grow};
			core::AABB box = ShapeReach(moving);
			box = core::AABB{box.Minimum - room, box.Maximum + room};
			const float length = travel.Magnitude();
			const core::Vector3 direction = length > 0.0f ? travel / length : core::Vector3::Zero;

			// Reused across the walk, so its three points are allocated and the mesh's
			// axes worked out once.
			collision::ConvexHull triangle;
			const ShapeInstance placed{
				mesh.Frame, core::Vector3::Zero, scene::ShapeKind::Hull, &triangle, nullptr
			};
			uint32_t nearest = 0;
			const auto reach = [&] { return answer.Hit ? answer.Fraction * length : length; };
			const auto search = [&](uint32_t index) {
				FillTriangleHull(*mesh.Mesh, index, triangle);
				const ConvexSweep hit = sweep(placed, index);
				if (hit.Hit && (!answer.Hit || hit.Fraction < answer.Fraction ||
								(hit.Fraction == answer.Fraction && index < nearest))) {
					answer = hit;
					nearest = index;
				}
			};

			// The triangles that are met later wait for a shorter reach, which leaves out
			// most of them. A full list is searched before the walk goes on.
			struct Later {
				float Earliest;
				uint32_t Index;
			};
			std::array<Later, 64> later;
			size_t waiting = 0;
			const auto searchLater = [&] {
				std::sort(later.begin(), later.begin() + waiting, [](const Later &left, const Later &right) {
					return left.Earliest != right.Earliest ? left.Earliest < right.Earliest
														   : left.Index < right.Index;
				});
				for (size_t next = 0; next < waiting && later[next].Earliest <= reach(); next++)
					search(later[next].Index);
				waiting = 0;
			};
			collision::SweepTriangles(
				*mesh.Mesh,
				ToLocalBounds(mesh.Frame, box),
				ToLocalVector(mesh.Frame, direction),
				length,
				[&](uint32_t index, float) {
					const float earliest = arrival(index);
					if (earliest > reach()) return reach();
					if (earliest > 0.0f) {
						later[waiting++] = {earliest, index};
						if (waiting == later.size()) searchLater();
						return reach();
					}
					search(index);
					return reach();
				}
			);
			searchLater();
			return answer;
		}

		// The sweep against a triangle mesh, one triangle at a time.
		//
		// **A soup is not convex, so the walk above has no answer for one.**
		// `Support` returns zero reach for `ShapeKind::Mesh` - `ShapeSupport.cpp`
		// says so and calls the case unreachable - which means a sweep against
		// mesh terrain separated from everything and reported no hit at all.
		// What that cost is everything built on sweeping: `SweepFastBodies`
		// could not stop a bullet at a terrain wall and the character sweep
		// could not stop a walk at a mountainside, on any world whose ground is
		// a mesh.
		//
		// **The same shape of answer the contact path already gives**: each
		// triangle is a three-point hull, one convex query each, and the
		// earliest hit wins. See `FirstTriangle` for which triangles.
		ConvexSweep
		SweepMeshShape(const ShapeInstance &moving, const core::Vector3 &motion, const ShapeInstance &mesh) {
			const RoundPath path(moving, motion, mesh);
			return FirstTriangle(
				moving,
				motion,
				0.0f,
				mesh,
				[&](uint32_t index) { return path.Arrival(mesh.Mesh->TriangleAt(index)); },
				[&](const ShapeInstance &placed, uint32_t index) {
					ConvexSweep hit = SweepConvexOnly(moving, motion, placed);
					if (!hit.Hit) return hit;

					// **The triangle's own plane, not the direction between the two
					// closest points.** A body that is already touching the mesh -
					// which for a character walking on terrain is every tick - gives
					// a separation of nothing, and the general sweep answers that
					// with the reverse of the motion, because between two convex
					// shapes there is nothing better to say. Against a soup there
					// is: a triangle is a plane and its normal is the direction the
					// surface pushes.
					//
					// What the made-up normal cost was a character walking three
					// studs from its spawn and stopping against what looked like a
					// vertical wall - the ground it was standing on, reported as
					// `(-1, 0, 0)` because that is where it had come from.
					//
					// **Flipped to face the approach**, so a soup resists whichever
					// side a body arrives from. A one-sided rule would let anything
					// under a floor rise through it, and a heightfield's underside
					// is where a body that has already gone wrong ends up.
					const core::math::Triangle corners = mesh.Mesh->TriangleAt(index);
					const core::Vector3 plane =
						mesh.Frame.VectorToWorldSpace((corners.B - corners.A).Cross(corners.C - corners.A));
					if (!(plane.MagnitudeSquared() > CONVEX_EPSILON)) return hit;
					const core::Vector3 outward = plane.Unit();
					hit.Normal = outward.Dot(motion) > 0.0f ? outward * -1.0f : outward;

					// The flip calls every motion one into the triangle, also one that
					// leaves it or meets its edge from the front. Where that is in doubt
					// the core of a round shape, still a radius away, says which way the
					// triangle is.
					const float length = motion.Magnitude();
					const float along = SWEEP_TANGENT * length;
					ShapeInstance met = moving;
					met.Frame.Position = met.Frame.Position + motion * hit.Fraction;
					const core::Vector3 centre = met.Frame.Position - mesh.Frame.PointToWorldSpace(corners.A);
					const bool behind = hit.Normal.Dot(centre) < 0.0f;
					const bool resting = hit.Fraction * length <= SWEEP_RESTING;
					if (!behind && !resting) return hit;
					core::Vector3 toward;
					(void)SweptGap(met, placed, 2.0f * SWEEP_RESTING, toward);
					if (toward != core::Vector3::Zero) {
						if (toward.Dot(motion) <= along) return ConvexSweep{};
						if (toward.Dot(hit.Normal) > 0.0f) hit.Normal = toward * -1.0f;
					}
					if (resting && hit.Normal.Dot(motion) >= -along) return ConvexSweep{};
					return hit;
				}
			);
		}

		// The earliest of the sweeps between the pieces of two shapes, at least
		// one of them a compound. Advancing the whole compound by its nearest
		// gap would stop at the first hull it moves away from, so each hull is
		// swept alone. A tie keeps the lowest hull indices.
		//
		// `travel` is how far `first` goes as `second` sees it, and `turn` bounds
		// what either turn adds. Each hull looks only where it goes itself, so a
		// compound costs the hulls near its path and not all of them.
		//
		// `stop` is how far along the motion a hit holds the pair, which picks
		// the earliest one.
		template <class Sweep, class Stop>
		ConvexSweep SweepPieces(
			const ShapeInstance &first,
			const ShapeInstance &second,
			const core::Vector3 &travel,
			float turn,
			const Sweep &sweep,
			const Stop &stop
		) {
			ConvexSweep answer;
			float earliest = std::numeric_limits<float>::max();
			const PieceBoxes boxes(first, second);
			std::array<uint32_t, collision::MAXIMUM_COMPOUND_HULLS> seconds;
			for (uint32_t a = 0; a < PieceCount(first); a++) {
				const size_t secondCount = boxes.Near(a, travel, turn + SWEEP_SKIN, seconds);
				if (secondCount == 0) continue;
				const ShapeInstance pieceA = PieceOf(first, a);
				for (size_t at = 0; at < secondCount; at++) {
					const ConvexSweep hit = sweep(pieceA, PieceOf(second, seconds[at]));
					if (!hit.Hit || stop(hit) >= earliest) continue;
					earliest = stop(hit);
					answer = hit;
				}
			}
			return answer;
		}
	}

	float SweepBite(const ConvexSweep &hit, float seconds) {
		if (hit.ConservativeFallback) return 0.0f;
		const float allowed = hit.StartedOverlapping ? CONTINUOUS_TOUCHING_DEPTH : CONTINUOUS_BITE;
		return allowed / std::max(hit.ClosingSpeed * seconds, allowed);
	}

	ConvexSweep
	SweepConvex(const ShapeInstance &moving, const core::Vector3 &motion, const ShapeInstance &fixed) {
		if (NamesCompound(moving, fixed)) {
			return SweepPieces(
				moving,
				fixed,
				motion,
				0.0f,
				[&motion](const ShapeInstance &piece, const ShapeInstance &other) {
					return SweepConvex(piece, motion, other);
				},
				[](const ConvexSweep &hit) { return hit.Fraction; }
			);
		}

		// **A mesh is the one kind that is not a convex query.** Everything else
		// - box, sphere, cylinder, hull - has a support function, and
		// conservative advancement is written against exactly that. See
		// `SweepMeshShape`.
		//
		// A *moving* mesh is not routed here and is not an oversight: nothing in
		// this engine sweeps one. `SweepFastBodies` sweeps bodies that move fast
		// and `MoveCharacter` sweeps a character's capsule, and neither is a
		// mesh - a triangle soup is the shape of a world rather than of a thing
		// in it. Should one ever move, it arrives here as its own bound, which
		// `ShapeInstance` states as the behaviour for a kind with nothing to
		// answer with.
		if (fixed.Shape == scene::ShapeKind::Mesh) {
			return SweepMeshShape(moving, motion, fixed);
		}

		return SweepConvexOnly(moving, motion, fixed);
	}

	ConvexSweep
	SweepBoxesExact(const ShapeInstance &moving, const core::Vector3 &motion, const ShapeInstance &fixed) {
		return SweepBoxesTranslating(moving, motion, fixed, core::Vector3::Zero, 1.0f, false, 0.0f);
	}

	ConvexSweep SweepConvexMotion(
		const ShapeInstance &first,
		const core::Vector3 &firstLinear,
		const core::Vector3 &firstAngular,
		const ShapeInstance &second,
		const core::Vector3 &secondLinear,
		const core::Vector3 &secondAngular,
		float seconds,
		bool permitSeparatingContact
	) {
		if (NamesCompound(first, second)) {
			// Where `first` goes as `second` sees it, with room for both turns.
			const core::Vector3 travel = (firstLinear - secondLinear) * std::max(seconds, 0.0f);
			const float turn = (firstAngular.Magnitude() * MaximumRadius(first) +
								secondAngular.Magnitude() * (MaximumRadius(second) + travel.Magnitude())) *
							   std::max(seconds, 0.0f);
			return SweepPieces(
				first,
				second,
				travel,
				turn,
				[&](const ShapeInstance &piece, const ShapeInstance &other) {
					return SweepConvexMotion(
						piece,
						firstLinear,
						firstAngular,
						other,
						secondLinear,
						secondAngular,
						seconds,
						permitSeparatingContact
					);
				},
				// A hull the pair already rests on lets it slide, so it must not
				// hide the wall the slide runs into.
				[seconds, permitSeparatingContact](const ConvexSweep &hit) {
					return permitSeparatingContact ? hit.Fraction : hit.Fraction + SweepBite(hit, seconds);
				}
			);
		}

		if (second.Shape != scene::ShapeKind::Mesh) {
			return SweepConvexMotionOnly(
				first,
				firstLinear,
				firstAngular,
				second,
				secondLinear,
				secondAngular,
				seconds,
				permitSeparatingContact
			);
		}

		ConvexSweep answer;
		if (second.Mesh == nullptr || secondLinear.MagnitudeSquared() > CONVEX_EPSILON ||
			secondAngular.MagnitudeSquared() > CONVEX_EPSILON) {
			return answer;
		}

		return FirstTriangle(
			first,
			firstLinear * std::max(seconds, 0.0f),
			firstAngular.Magnitude() * MaximumRadius(first) * std::max(seconds, 0.0f),
			second,
			[](uint32_t) { return 0.0f; },
			[&](const ShapeInstance &placed, uint32_t) {
				return SweepConvexMotionOnly(
					first,
					firstLinear,
					firstAngular,
					placed,
					core::Vector3::Zero,
					core::Vector3::Zero,
					seconds,
					permitSeparatingContact
				);
			}
		);
	}
}
