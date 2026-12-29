#include "ExactHull.hpp"

#include <engine/collision/ConvexHull.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace engine::collision {

	namespace {
		// Whether every component of a point is a real number.
		//
		// One infinity makes every plane test below meaningless - a face's
		// offset becomes a NaN, every point compares "not outside" against it,
		// and the result is a hull that swallows the world without anything
		// failing.
		bool Finite(const core::Vector3 &point) {
			return std::isfinite(point.X) && std::isfinite(point.Y) && std::isfinite(point.Z);
		}

		// One triangle of the growing hull.
		//
		// **Triangles throughout the build and polygons only at the end.** A
		// quickhull that merged coplanar faces as it went would have to keep
		// them convex through every horizon cut, which is where the numerically
		// awkward cases live; merging once, at the end, over faces that are
		// already final is a pass with nothing to undo.
		struct Facet {
			uint32_t Vertex[3] = {0, 0, 0};
			core::Vector3 Normal;
			float Offset = 0.0f;

			// Whether the point that is being added leaves this facet in the hull. The
			// others go before the next point, which is tested against every facet.
			bool Live = true;
		};

		// The distance of a point above a facet's plane. Positive is outside.
		float Above(const Facet &facet, const core::Vector3 &point) {
			return facet.Normal.Dot(point) - facet.Offset;
		}

		// Builds a facet from three vertex indices, facing the way they wind.
		Facet
		MakeFacet(std::span<const core::Vector3> points, uint32_t first, uint32_t second, uint32_t third) {
			Facet facet;
			facet.Vertex[0] = first;
			facet.Vertex[1] = second;
			facet.Vertex[2] = third;

			const core::Vector3 &a = points[first];
			const core::Vector3 &b = points[second];
			const core::Vector3 &c = points[third];
			facet.Normal = (b - a).Cross(c - a).Unit();
			facet.Offset = facet.Normal.Dot(a);
			return facet;
		}

		// Builds a facet of the seed, wound so that `interior` lies behind it.
		//
		// **For the seed alone.** Its corners come in no winding, so a point
		// strictly inside it has to fix one. A later facet gets its winding from the
		// edge it hangs on, and turning that round would tear it off its neighbours:
		// no edge would find its opposite again, and every later corner would add
		// more facets than it removes.
		Facet MakeSeedFacet(
			std::span<const core::Vector3> points,
			uint32_t first,
			uint32_t second,
			uint32_t third,
			const core::Vector3 &interior
		) {
			Facet facet = MakeFacet(points, first, second, third);
			if (facet.Normal.Dot(interior) > facet.Offset) {
				facet.Normal = facet.Normal * -1.0f;
				facet.Offset = -facet.Offset;
				std::swap(facet.Vertex[1], facet.Vertex[2]);
			}
			return facet;
		}

		// Whether directed edges follow each other round once, through all of them.
		bool IsOneLoop(std::span<const std::pair<uint32_t, uint32_t>> edges) {
			uint32_t at = edges.front().second;
			for (size_t step = 1; step < edges.size(); step++) {
				const auto next = std::find_if(edges.begin(), edges.end(), [at](const auto &edge) {
					return edge.first == at;
				});
				if (next == edges.begin() || next == edges.end()) {
					return false;
				}
				at = next->second;
			}
			return at == edges.front().first;
		}

		// Which cell of the weld grid a coordinate falls in.
		//
		// **Clamped rather than trusted to fit.** The input is finite, which is
		// not the same as small: a coordinate of 1e38 divided by a weld of 1e-4
		// is 1e42, and converting that to an integer is undefined behaviour
		// rather than a large number. The clamp is monotone, so a coordinate
		// between two others is in a cell between theirs - which is the only
		// property the neighbour search needs.
		int64_t CellOf(double value, double inverse) {
			constexpr double LIMIT = 4.0e18;
			const double scaled = std::floor(value * inverse);
			return static_cast<int64_t>(std::clamp(scaled, -LIMIT, LIMIT));
		}

		struct Cell {
			int64_t X = 0;
			int64_t Y = 0;
			int64_t Z = 0;

			bool operator==(const Cell &other) const {
				return X == other.X && Y == other.Y && Z == other.Z;
			}
		};

		// Kept points by the cell they are in, chained through two flat arrays.
		//
		// Cells that share a bucket share its chain, and nobody asks which is which:
		// a point within the weld distance is a duplicate whatever cell it is in.
		class WeldGrid {
		  public:
			explicit WeldGrid(size_t points)
				: Heads(std::bit_ceil(std::max<size_t>(points, 2)), NOBODY),
				  Shift(64 - std::countr_zero(Heads.size())) {
				Next.reserve(points);
			}

			// Whether a point of this cell, or of its bucket, is within the weld distance.
			bool Holds(
				const Cell &cell,
				std::span<const core::Vector3> kept,
				const core::Vector3 &point,
				float squared
			) const {
				for (uint32_t at = Heads[BucketOf(cell)]; at != NOBODY; at = Next[at])
					if ((kept[at] - point).MagnitudeSquared() <= squared) return true;
				return false;
			}

			// Adds the point that is kept next.
			void Add(const Cell &cell) {
				uint32_t &head = Heads[BucketOf(cell)];
				Next.push_back(std::exchange(head, static_cast<uint32_t>(Next.size())));
			}

		  private:
			static constexpr uint32_t NOBODY = std::numeric_limits<uint32_t>::max();

			// The high bits of a second product: a model on a grid of its own has cells
			// that are all multiples of some power of two, whose low bits say nothing.
			size_t BucketOf(const Cell &cell) const {
				uint64_t mixed = static_cast<uint64_t>(cell.X) * 0x9E3779B97F4A7C15ull ^
								 static_cast<uint64_t>(cell.Y) * 0xC2B2AE3D27D4EB4Full ^
								 static_cast<uint64_t>(cell.Z) * 0x165667B19E3779F9ull;
				mixed ^= mixed >> 32;
				return static_cast<size_t>((mixed * 0x9E3779B97F4A7C15ull) >> Shift);
			}

			std::vector<uint32_t> Heads;
			std::vector<uint32_t> Next;
			int Shift;
		};

		// How many weld distances a cell of the weld grid is across. Wide enough that
		// half the points along an axis look in one cell, and narrow enough that a model
		// a few welds in size does not put all its points in one.
		constexpr double WELD_CELL = 4.0;

		// The input with non-finite points dropped and coincident ones welded.
		//
		// **Welded first, because every count below is a count of *distinct*
		// points.** A mesh whose vertices were split for texture seams has three
		// copies of every corner, and a builder that treated them as three
		// points would spend its whole degeneracy budget deciding they are the
		// same one.
		//
		// **A grid rather than a scan, and the grid is the whole reason a game
		// no longer freezes while a model loads.** This used to compare every
		// point against every point already kept. The comment above it claimed
		// the cap bounded that, which was never true - `MAXIMUM_HULL_POINTS`
		// applies to the finished hull, not to the welded set - so a thirty
		// thousand vertex character was four hundred and fifty million distance
		// tests, measured at 111 ms in `release` inside the frame the mesh
		// arrived in. Cells are `WELD_CELL` welds across, so what is within the weld
		// distance is in this point's cell, or in the next one along an axis when the
		// point is that close to its side. The answer is the scan's: the test is an
		// existence test, so which candidate matches first cannot change it.
		std::vector<core::Vector3> Distinct(std::span<const core::Vector3> points, float weld) {
			ENGINE_PROFILE("collision hull weld");
			std::vector<core::Vector3> kept;
			const float squared = weld * weld;

			// Dropped rather than refused, for the reason `AGENTS.md` gives - a
			// collider that will not build is a part with no collision at all.
			// It is still an importer bug, so it is counted and named.
			size_t infinite = 0;
			const auto report = [&] {
				if (infinite != 0) {
					ENGINE_WARN(
						"{} of {} points had a non-finite coordinate and were dropped",
						infinite,
						points.size()
					);
				}
				ENGINE_DEBUG("welded {} points to {} distinct at {}", points.size(), kept.size(), weld);
			};

			// A weld of zero has no grid - every cell would be a point - and
			// welds only exactly-equal coordinates, so the scan is the answer.
			// Nothing in the engine passes one; a caller's tolerance could.
			if (!(weld > 0.0f)) {
				for (const core::Vector3 &point : points) {
					if (!Finite(point)) {
						infinite++;
						continue;
					}
					const bool duplicate =
						std::any_of(kept.begin(), kept.end(), [&](const core::Vector3 &seen) {
							return (seen - point).MagnitudeSquared() <= squared;
						});
					if (!duplicate) {
						kept.push_back(point);
					}
				}
				report();
				return kept;
			}

			const double inverse = 1.0 / (WELD_CELL * static_cast<double>(weld));
			// A little more than the weld, because the distance test rounds.
			const double reach = 1.001 * static_cast<double>(weld);
			WeldGrid grid(points.size());

			for (const core::Vector3 &point : points) {
				if (!Finite(point)) {
					infinite++;
					continue;
				}

				// Its own cell first, where the copies of a split vertex are.
				const Cell home{CellOf(point.X, inverse), CellOf(point.Y, inverse), CellOf(point.Z, inverse)};
				bool duplicate = grid.Holds(home, kept, point, squared);
				if (!duplicate) {
					const Cell low{
						CellOf(point.X - reach, inverse),
						CellOf(point.Y - reach, inverse),
						CellOf(point.Z - reach, inverse),
					};
					const Cell high{
						CellOf(point.X + reach, inverse),
						CellOf(point.Y + reach, inverse),
						CellOf(point.Z + reach, inverse),
					};
					for (int64_t x = low.X; x <= high.X && !duplicate; x++)
						for (int64_t y = low.Y; y <= high.Y && !duplicate; y++)
							for (int64_t z = low.Z; z <= high.Z && !duplicate; z++) {
								const Cell cell{x, y, z};
								duplicate = cell != home && grid.Holds(cell, kept, point, squared);
							}
				}

				if (!duplicate) {
					grid.Add(home);
					kept.push_back(point);
				}
			}
			report();
			return kept;
		}

		// The bound of a point set, or an empty box for an empty one.
		core::AABB BoundOf(std::span<const core::Vector3> points) {
			if (points.empty()) {
				return core::AABB{};
			}

			core::Vector3 minimum = points[0];
			core::Vector3 maximum = points[0];
			for (const core::Vector3 &point : points) {
				minimum = core::Vector3{
					std::min(minimum.X, point.X),
					std::min(minimum.Y, point.Y),
					std::min(minimum.Z, point.Z),
				};
				maximum = core::Vector3{
					std::max(maximum.X, point.X),
					std::max(maximum.Y, point.Y),
					std::max(maximum.Z, point.Z),
				};
			}
			return core::AABB{minimum, maximum};
		}

		// The four points of a non-degenerate starting tetrahedron.
		//
		// The two furthest apart on the widest axis, then the point furthest
		// from that line, then the point furthest from that plane. Returns false
		// when any stage finds nothing far enough away, which is exactly the
		// "all collinear" and "all coplanar" cases the header promises.
		bool SeedTetrahedron(std::span<const core::Vector3> points, float tolerance, uint32_t (&seed)[4]) {
			ENGINE_PROFILE("collision hull seed");
			if (points.size() < 4) {
				ENGINE_TRACE(
					"seed: {} distinct point(s), fewer than the four a tetrahedron needs", points.size()
				);
				return false;
			}

			// **By extent on each axis with the index breaking a tie**, so the
			// seed is a function of the point set rather than of whichever
			// candidate the comparison happened to see first.
			size_t lowest = 0;
			size_t highest = 0;
			float widest = -1.0f;
			for (int axis = 0; axis < 3; axis++) {
				size_t low = 0;
				size_t high = 0;
				for (size_t index = 1; index < points.size(); index++) {
					const float value = axis == 0	? points[index].X
										: axis == 1 ? points[index].Y
													: points[index].Z;
					const float least = axis == 0 ? points[low].X : axis == 1 ? points[low].Y : points[low].Z;
					const float most = axis == 0   ? points[high].X
									   : axis == 1 ? points[high].Y
												   : points[high].Z;
					if (value < least) {
						low = index;
					}
					if (value > most) {
						high = index;
					}
				}

				const float span = (points[high] - points[low]).Magnitude();
				if (span > widest) {
					widest = span;
					lowest = low;
					highest = high;
				}
			}

			if (!(widest > tolerance)) {
				ENGINE_TRACE(
					"seed: widest extent {} is within the tolerance {}; the cloud is one place",
					widest,
					tolerance
				);
				return false;
			}

			// The point furthest from the line through the first two.
			const core::Vector3 along = (points[highest] - points[lowest]).Unit();
			size_t third = 0;
			float furthest = -1.0f;
			for (size_t index = 0; index < points.size(); index++) {
				const core::Vector3 offset = points[index] - points[lowest];
				const float distance = (offset - along * offset.Dot(along)).Magnitude();
				if (distance > furthest) {
					furthest = distance;
					third = index;
				}
			}
			if (!(furthest > tolerance)) {
				ENGINE_TRACE("seed: every point is within {} of one line; the cloud is collinear", furthest);
				return false;
			}

			// The point furthest from the plane through the first three.
			const core::Vector3 normal =
				(points[highest] - points[lowest]).Cross(points[third] - points[lowest]).Unit();
			const float plane = normal.Dot(points[lowest]);
			size_t fourth = 0;
			float deepest = -1.0f;
			for (size_t index = 0; index < points.size(); index++) {
				const float distance = std::abs(normal.Dot(points[index]) - plane);
				if (distance > deepest) {
					deepest = distance;
					fourth = index;
				}
			}
			if (!(deepest > tolerance)) {
				ENGINE_TRACE("seed: every point is within {} of one plane; the cloud is coplanar", deepest);
				return false;
			}

			seed[0] = static_cast<uint32_t>(lowest);
			seed[1] = static_cast<uint32_t>(highest);
			seed[2] = static_cast<uint32_t>(third);
			seed[3] = static_cast<uint32_t>(fourth);
			return true;
		}

		// How far a point may end outside a hull that took it in, in weld distances
		// and as a share of the cloud's extent, whichever is more. Rounding stays
		// far below both.
		constexpr float LEAK_TOLERANCES = 10.0f;
		constexpr float LEAK_SHARE = 0.001f;

		// Whether every point up to `reached`, and every seed corner, is still behind
		// every facet.
		//
		// A sliver can tilt without facing the inside. The hull it cuts off is closed
		// and looks right, and only the points themselves tell.
		bool HoldsPoints(
			std::span<const core::Vector3> distinct,
			size_t reached,
			const uint32_t (&seed)[4],
			float limit,
			std::span<const Facet> facets
		) {
			ENGINE_PROFILE("collision hull check");
			for (const Facet &facet : facets) {
				for (const core::Vector3 &point : distinct.first(reached)) {
					if (Above(facet, point) > limit) {
						return false;
					}
				}
				for (const uint32_t corner : seed) {
					if (Above(facet, distinct[corner]) > limit) {
						return false;
					}
				}
			}
			return true;
		}

		// Grows the seed tetrahedron by every point outside it, in input order.
		//
		// **Every facet hangs on a horizon edge and takes its winding from it**, so
		// the hull stays closed and has two facets less than twice its corners. A
		// plane that then faces the inside belongs to a sliver too thin for its
		// normal to mean anything, and a horizon that is not one loop is what such a
		// plane does to the test above it. Either one ends the build, and so does a
		// finished hull that lost a point (`HoldsPoints`).
		//
		// @return How many corners were accepted, or 0 when a sliver ended it.
		size_t ExpandInOrder(
			std::span<const core::Vector3> distinct,
			const uint32_t (&seed)[4],
			float epsilon,
			std::vector<Facet> &facets
		) {
			ENGINE_PROFILE("collision hull expand");
			// The centroid of the seed is strictly inside it, and so inside every
			// hull that grows from it.
			const core::Vector3 interior =
				(distinct[seed[0]] + distinct[seed[1]] + distinct[seed[2]] + distinct[seed[3]]) * 0.25f;

			facets.push_back(MakeSeedFacet(distinct, seed[0], seed[1], seed[2], interior));
			facets.push_back(MakeSeedFacet(distinct, seed[0], seed[1], seed[3], interior));
			facets.push_back(MakeSeedFacet(distinct, seed[0], seed[2], seed[3], interior));
			facets.push_back(MakeSeedFacet(distinct, seed[1], seed[2], seed[3], interior));

			std::vector<bool> inside(distinct.size(), false);
			for (uint32_t corner : seed) {
				inside[corner] = true;
			}

			size_t corners = 4;
			size_t reached = 0;
			std::vector<uint32_t> visible;
			std::vector<std::pair<uint32_t, uint32_t>> horizon;

			// **Input order, so the hull is a function of the cloud.** Quickhull is
			// usually written to take the furthest outside point next, which
			// converges in fewer rounds and makes the result depend on a
			// floating-point maximum - two builds of one cloud on two machines could
			// then differ, which is the thing `just determinism` exists to prevent.
			for (size_t index = 0; index < distinct.size(); index++) {
				if (corners >= MAXIMUM_HULL_POINTS) {
					break;
				}
				reached = index + 1;
				if (inside[index]) {
					continue;
				}

				const core::Vector3 &point = distinct[index];

				visible.clear();
				for (size_t facet = 0; facet < facets.size(); facet++) {
					if (Above(facets[facet], point) > epsilon) {
						visible.push_back(static_cast<uint32_t>(facet));
					}
				}
				if (visible.empty()) {
					continue;
				}

				// The horizon is the boundary of the visible region: the directed
				// edges of visible facets whose opposite belongs to a facet that is
				// not visible.
				horizon.clear();
				for (uint32_t facet : visible) {
					for (int corner = 0; corner < 3; corner++) {
						const uint32_t from = facets[facet].Vertex[corner];
						const uint32_t to = facets[facet].Vertex[(corner + 1) % 3];

						bool shared = false;
						for (uint32_t other : visible) {
							if (other == facet) {
								continue;
							}
							for (int edge = 0; edge < 3; edge++) {
								if (facets[other].Vertex[edge] == to &&
									facets[other].Vertex[(edge + 1) % 3] == from) {
									shared = true;
									break;
								}
							}
							if (shared) {
								break;
							}
						}
						if (!shared) {
							horizon.emplace_back(from, to);
						}
					}
				}

				if (horizon.empty()) {
					// Every facet saw the point, which means the point is not
					// outside a closed hull at all - a plane test that disagreed
					// with itself. Skipping it keeps the hull closed, which is the
					// invariant everything below depends on.
					ENGINE_WARN_EVERY(
						1.0,
						"point {} is outside all {} live facets at once; the plane test disagreed with "
						"itself",
						index,
						visible.size()
					);
					continue;
				}

				if (!IsOneLoop(horizon)) {
					return 0;
				}
				for (uint32_t facet : visible) {
					facets[facet].Live = false;
				}
				for (const auto &edge : horizon) {
					facets.push_back(
						MakeFacet(distinct, edge.first, edge.second, static_cast<uint32_t>(index))
					);
					const Facet &made = facets.back();
					if (made.Normal.Dot(interior) > made.Offset) {
						return 0;
					}
				}
				// In place, so the rest keep their order and the hull its bytes.
				std::erase_if(facets, [](const Facet &facet) { return !facet.Live; });

				inside[index] = true;
				corners++;
			}

			const float extent = (distinct[seed[1]] - distinct[seed[0]]).Magnitude();
			const float limit = std::max(epsilon * LEAK_TOLERANCES, extent * LEAK_SHARE);
			return HoldsPoints(distinct, reached, seed, limit, facets) ? corners : 0;
		}

		// The facets of a cloud that made a sliver, built again from the start.
		//
		// **Not repaired in place.** Refusing the points that a sliver's plane spoils
		// keeps the hull closed and can lose nearly all of the cloud, because such a
		// plane sees every later point.
		std::vector<Facet> ExactFacets(std::span<const core::Vector3> distinct, float epsilon) {
			core::Metrics::Count("collision.hull.exact", 1);
			std::vector<Facet> facets;
			float furthest = 0.0f;
			for (const ExactFacet &exact : BuildExactHull(distinct, epsilon, MAXIMUM_HULL_POINTS, furthest)) {
				Facet &facet = facets.emplace_back();
				std::copy(exact.Vertex.begin(), exact.Vertex.end(), facet.Vertex);
				facet.Normal = exact.Normal;
				facet.Offset = exact.Offset;
			}
			ENGINE_DEBUG(
				"{} distinct points made a sliver; the exact hull leaves points up to {} outside",
				distinct.size(),
				furthest
			);
			return facets;
		}

		// Turns the facets into faces, merging ones that share a plane.
		//
		// **Merged by walking each face's boundary rather than by re-triangulating
		// a point set.** A merged group's outline is the edges that appear once
		// among its facets; chaining those gives the loop directly, in the
		// winding the facets already had, with no second convexity decision to
		// get wrong.
		//
		// A group whose boundary does not chain into one closed loop is emitted
		// as its individual triangles instead. That happens when a merge would
		// have produced a face with a hole or two disjoint pieces, which a
		// convex hull cannot have - so reaching it means the plane test grouped
		// two genuinely different faces, and falling back to triangles is a
		// coarser answer rather than a wrong one.
		void EmitFaces(const std::vector<Facet> &facets, float tolerance, ConvexHull &hull) {
			ENGINE_PROFILE("collision hull faces");
			std::vector<uint32_t> group;
			std::vector<bool> taken(facets.size(), false);

			const auto emitTriangle = [&hull](const Facet &facet) {
				HullFace face;
				face.FirstIndex = static_cast<uint32_t>(hull.Loops.size());
				face.IndexCount = 3;
				face.Normal = facet.Normal;
				face.Offset = facet.Offset;
				hull.Loops.push_back(facet.Vertex[0]);
				hull.Loops.push_back(facet.Vertex[1]);
				hull.Loops.push_back(facet.Vertex[2]);
				hull.Faces.push_back(face);
			};

			for (size_t index = 0; index < facets.size(); index++) {
				if (taken[index]) {
					continue;
				}

				// Everything on this facet's plane. **Both the normal and the
				// offset**, because two parallel faces on opposite sides of a
				// box agree on the first and must not be merged.
				group.clear();
				group.push_back(static_cast<uint32_t>(index));
				taken[index] = true;

				for (size_t other = index + 1; other < facets.size(); other++) {
					if (taken[other]) {
						continue;
					}
					if (facets[other].Normal.Dot(facets[index].Normal) < 1.0f - tolerance) {
						continue;
					}
					if (std::abs(facets[other].Offset - facets[index].Offset) > tolerance) {
						continue;
					}
					group.push_back(static_cast<uint32_t>(other));
					taken[other] = true;
				}

				if (group.size() == 1) {
					emitTriangle(facets[index]);
					continue;
				}

				// The boundary is the directed edges that have no opposite.
				std::vector<std::pair<uint32_t, uint32_t>> edges;
				for (uint32_t member : group) {
					const Facet &facet = facets[member];
					for (int corner = 0; corner < 3; corner++) {
						edges.emplace_back(facet.Vertex[corner], facet.Vertex[(corner + 1) % 3]);
					}
				}

				std::vector<std::pair<uint32_t, uint32_t>> boundary;
				for (const auto &edge : edges) {
					const bool shared =
						std::find(edges.begin(), edges.end(), std::pair{edge.second, edge.first}) !=
						edges.end();
					if (!shared) {
						boundary.push_back(edge);
					}
				}

				// Chain them. A convex face's boundary is one closed loop; if it
				// does not close, the group was not one face.
				std::vector<uint32_t> loop;
				bool closed = !boundary.empty();
				if (closed) {
					loop.push_back(boundary[0].first);
					uint32_t at = boundary[0].second;
					std::vector<bool> used(boundary.size(), false);
					used[0] = true;

					for (size_t step = 1; step < boundary.size(); step++) {
						bool found = false;
						for (size_t candidate = 0; candidate < boundary.size(); candidate++) {
							if (used[candidate] || boundary[candidate].first != at) {
								continue;
							}
							loop.push_back(at);
							at = boundary[candidate].second;
							used[candidate] = true;
							found = true;
							break;
						}
						if (!found) {
							closed = false;
							break;
						}
					}
					closed = closed && at == loop.front() && loop.size() >= 3;
				}

				if (!closed) {
					// The plane test grouped two genuinely different faces, so
					// their shared boundary is not one loop. Emitting the
					// triangles is coarser and not wrong, and the manifold this
					// hull produces is the thing that gets worse.
					ENGINE_DEBUG(
						"{} coplanar facets did not chain into one loop; emitting them as triangles",
						group.size()
					);
					for (uint32_t member : group) {
						emitTriangle(facets[member]);
					}
					continue;
				}

				HullFace face;
				face.FirstIndex = static_cast<uint32_t>(hull.Loops.size());
				face.IndexCount = static_cast<uint32_t>(loop.size());
				face.Normal = facets[index].Normal;
				face.Offset = facets[index].Offset;
				hull.Loops.insert(hull.Loops.end(), loop.begin(), loop.end());
				hull.Faces.push_back(face);
			}
		}
	}

	core::Vector3 SupportPoint(const ConvexHull &hull, const core::Vector3 &direction) {
		if (hull.Points.empty()) {
			return core::Vector3::Zero;
		}

		size_t best = 0;
		float furthest = hull.Points[0].Dot(direction);
		for (size_t index = 1; index < hull.Points.size(); index++) {
			const float reach = hull.Points[index].Dot(direction);
			if (reach > furthest) {
				furthest = reach;
				best = index;
			}
		}
		return hull.Points[best];
	}

	float SupportDistance(const ConvexHull &hull, const core::Vector3 &direction) {
		if (hull.Points.empty()) {
			return 0.0f;
		}
		return SupportPoint(hull, direction).Dot(direction);
	}

	ConvexHull BuildConvexHull(std::span<const core::Vector3> points, float tolerance) {
		ENGINE_PROFILE("collision hull build");
		const float epsilon = tolerance > 0.0f ? tolerance : HULL_WELD_DISTANCE;

		// A histogram rather than a counter, because the number that matters is
		// the worst build and not the mean: this runs in the frame a mesh
		// arrives in, and the scan this replaced was 111 ms on one character.
		const core::ScopedObservation timed("collision.hull.build");

		ConvexHull hull;
		const std::vector<core::Vector3> distinct = Distinct(points, HULL_WELD_DISTANCE);
		if (distinct.empty()) {
			ENGINE_WARN("no usable points out of {}; the hull is empty", points.size());
			return hull;
		}

		std::vector<Facet> facets;
		size_t corners = 0;
		uint32_t seed[4] = {0, 0, 0, 0};
		if (SeedTetrahedron(distinct, epsilon, seed)) {
			corners = ExpandInOrder(distinct, seed, epsilon, facets);
			if (corners == 0) {
				facets = ExactFacets(distinct, epsilon);
			}
		}
		if (facets.empty()) {
			// Flat, straight or a single place. Every point is a corner, there
			// are no faces, and every support query is still exact - which is
			// the contract the header states rather than an excuse.
			hull.Points.assign(distinct.begin(), distinct.end());
			if (hull.Points.size() > MAXIMUM_HULL_POINTS) {
				ENGINE_WARN(
					"degenerate cloud of {} points truncated to {}; support queries are no longer exact",
					hull.Points.size(),
					MAXIMUM_HULL_POINTS
				);
				hull.Points.resize(MAXIMUM_HULL_POINTS);
			}
			hull.Bounds = BoundOf(hull.Points);

			// `Solid()` is false from here, so a caller drawing this gets
			// nothing and a manifold is a point. The trace above says which
			// stage refused; this says the consequence.
			ENGINE_DEBUG("degenerate hull: {} point(s), no faces", hull.Points.size());
			return hull;
		}

		// The hull's points are the ones its facets name, in first-use
		// order - so the array is compact and the indices below refer to it
		// rather than to the welded cloud.
		std::vector<uint32_t> slotOf;
		{
			ENGINE_PROFILE("collision hull remap");
			slotOf = std::vector<uint32_t>(distinct.size(), UINT32_MAX);
			for (Facet &facet : facets) {
				for (uint32_t &corner : facet.Vertex) {
					if (slotOf[corner] == UINT32_MAX) {
						slotOf[corner] = static_cast<uint32_t>(hull.Points.size());
						hull.Points.push_back(distinct[corner]);
					}
					corner = slotOf[corner];
				}
			}
		}

		EmitFaces(facets, epsilon, hull);
		hull.Bounds = BoundOf(hull.Points);

		// **The cap is the one outcome a caller cannot detect from the result.**
		// The hull is convex and contains every point it accepted, so a caller
		// that wanted a *bounding* hull has one that is too small and nothing
		// said so.
		if (corners >= MAXIMUM_HULL_POINTS) {
			ENGINE_WARN(
				"hull stopped at the {}-corner cap with {} distinct points left to consider; it does not "
				"contain them",
				MAXIMUM_HULL_POINTS,
				distinct.size()
			);
		}
		ENGINE_DEBUG(
			"hull: {} corner(s) and {} face(s) from {} distinct points",
			hull.Points.size(),
			hull.Faces.size(),
			distinct.size()
		);
		return hull;
	}

	ConvexHull RefitHull(const ConvexHull &hull, const core::Vector3 &centre, const core::Vector3 &stretch) {
		ConvexHull fitted = hull;
		for (core::Vector3 &point : fitted.Points)
			point = (point - centre) * stretch;
		fitted.Bounds = core::AABB{
			(hull.Bounds.Minimum - centre) * stretch,
			(hull.Bounds.Maximum - centre) * stretch,
		};
		for (HullFace &face : fitted.Faces) {
			// A normal is divided where a point is multiplied. In double, because a
			// flat part divides by next to nothing.
			const double x = double(face.Normal.X) / stretch.X;
			const double y = double(face.Normal.Y) / stretch.Y;
			const double z = double(face.Normal.Z) / stretch.Z;
			const double length = std::sqrt(x * x + y * y + z * z);
			if (length > 0.0 && std::isfinite(length))
				face.Normal = core::Vector3{
					static_cast<float>(x / length),
					static_cast<float>(y / length),
					static_cast<float>(z / length),
				};
			// The corner furthest out, so rounding leaves none of them outside.
			face.Offset = -std::numeric_limits<float>::infinity();
			for (uint32_t at = 0; at < face.IndexCount; at++)
				face.Offset =
					std::max(face.Offset, face.Normal.Dot(fitted.Points[fitted.Loops[face.FirstIndex + at]]));
		}
		return fitted;
	}
}
