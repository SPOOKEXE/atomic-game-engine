// Concavity-driven convex decomposition. The approach is that of V-HACD and
// CoACD: voxelise, cut the piece with the deepest hollow on an axis plane until
// every piece is nearly convex, then join pieces whose union still is.
//
// Pieces are compared on the grid in integers, so no decision depends on how a
// compiler orders a sum. The mesh itself is read again only at the end, to give
// each piece the corners the triangles really have.

#include "PointHull.hpp"
#include "VoxelSolid.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

namespace engine::collision {

	namespace {
		// Cells along the mesh's longest side.
		constexpr int RESOLUTION = 64;

		// The squared depth, in cells, of a hollow that is not worth a cut. Two
		// keeps a slope's staircase and a one-cell sliver from counting.
		constexpr uint16_t HOLLOW_TOLERANCE = 2;

		// The most pieces cutting makes before they are joined.
		constexpr size_t MAXIMUM_PIECES = 72;

		// Cut planes tried along one axis before the best one is refined.
		constexpr int COARSE_PLANES = 12;

		// What a cut is judged on besides the volume of its two hulls: how deep the
		// space they leave empty is, and how unevenly it shares the solid. The
		// second is small and only separates cuts that fit about equally well.
		constexpr double DEPTH_WEIGHT = 1.0;
		constexpr double UNEVEN_WEIGHT = 1.0 / 8.0;

		// The half thickness, in cells, a sheet is given. A hull without volume has
		// no faces to rest on.
		constexpr double SHEET_HALF_THICKNESS = 0.25;

		// How far outside a hull, in cells, a corner must lie to be worth a vertex.
		constexpr double CORNER_TOLERANCE = 0.02;
		constexpr double PLANE_TOLERANCE = 1.0e-5;

		constexpr size_t CUT_DIRECTIONS = 26;
		constexpr size_t CORNER_DIRECTIONS = 290;

		// Every integer direction with components up to three that is not a multiple
		// of a shorter one, about twelve degrees apart. The 26 directions of a
		// cube's faces, edges and corners come first: those are the ones a cut is
		// judged with.
		constexpr std::array<std::array<int, 3>, CORNER_DIRECTIONS> MakeDirections() {
			std::array<std::array<int, 3>, CORNER_DIRECTIONS> directions{};
			size_t at = 0;
			for (int reach = 1; reach <= 3; reach++) {
				for (int x = -reach; x <= reach; x++) {
					for (int y = -reach; y <= reach; y++) {
						for (int z = -reach; z <= reach; z++) {
							const int longest = std::max({x, -x, y, -y, z, -z});
							if (longest == reach && std::gcd(std::gcd(x, y), z) == 1) {
								directions[at++] = {x, y, z};
							}
						}
					}
				}
			}
			return directions;
		}
		constexpr auto DIRECTIONS = MakeDirections();

		// The furthest solid cell along each cut direction.
		struct Extremes {
			std::array<std::array<int, 3>, CUT_DIRECTIONS> Cell{};
			std::array<int, CUT_DIRECTIONS> Reach{};
			bool Empty = true;

			void Add(int x, int y, int z) {
				for (size_t at = 0; at < CUT_DIRECTIONS; at++) {
					const int reach = DIRECTIONS[at][0] * x + DIRECTIONS[at][1] * y + DIRECTIONS[at][2] * z;
					if (Empty || reach > Reach[at]) {
						Reach[at] = reach;
						Cell[at] = {x, y, z};
					}
				}
				Empty = false;
			}

			void Add(const Extremes &other) {
				if (other.Empty) {
					return;
				}
				if (Empty) {
					*this = other;
					return;
				}
				for (size_t at = 0; at < CUT_DIRECTIONS; at++) {
					if (other.Reach[at] > Reach[at]) {
						Reach[at] = other.Reach[at];
						Cell[at] = other.Cell[at];
					}
				}
			}
		};

		// One set of cells that becomes one hull.
		struct Piece {
			std::vector<CellBox> Boxes;
			Extremes Reach;
			// Squared depth of the deepest hollow the hull fills, in cells.
			uint16_t Hollow = 0;
			// Six times the hull's volume, on the doubled lattice.
			double SixVolume = 0.0;
		};

		// Builds the hull of a set of whole cells on the doubled lattice, where
		// cell `i` spans `[2i, 2i + 2]` and every coordinate is an integer.
		double BuildCellHull(PointHull &hull, const Extremes &reach) {
			std::array<Point3, PointHull::MAXIMUM_POINTS> points;
			size_t count = 0;
			for (size_t at = 0; at < CUT_DIRECTIONS; at++) {
				const auto &cell = reach.Cell[at];
				const auto &direction = DIRECTIONS[at];
				// A direction that ignores an axis is reached by both cell walls.
				const auto walls = [&direction](size_t axis) { return direction[axis] == 0 ? 2 : 1; };
				for (int i = 0; i < walls(0); i++) {
					for (int j = 0; j < walls(1); j++) {
						for (int k = 0; k < walls(2); k++) {
							const int pick[3] = {i, j, k};
							double corner[3];
							for (size_t axis = 0; axis < 3; axis++) {
								const int side = direction[axis] == 0 ? pick[axis] * 2 - 1 : direction[axis];
								corner[axis] = cell[axis] * 2 + 1 + side;
							}
							points[count++] = {corner[0], corner[1], corner[2]};
						}
					}
				}
			}
			hull.Build(std::span(points).first(count), 0.0);
			return hull.SixVolume();
		}

		// The empty space a cell hull holds.
		struct Hollow {
			// The squared distance from its deepest cell to the solid, in cells.
			uint16_t Deepest = 0;
			// The sum of that over every empty cell. Deep hollows dominate it, so a
			// cut that lowers it opens the hollow up instead of shaving an end off.
			int64_t Total = 0;
		};

		// Measures the empty cells whose centres are inside a cell hull.
		//
		// @param deepest Whether to walk the cells for `Deepest`. `Total` alone
		//                costs one subtraction per row.
		Hollow MeasureHollow(const VoxelSolid &solid, const PointHull &hull, bool deepest) {
			std::array<double, 3> low{1e9, 1e9, 1e9};
			std::array<double, 3> high{-1e9, -1e9, -1e9};
			for (const Point3 &point : hull.Points()) {
				for (size_t axis = 0; axis < 3; axis++) {
					low[axis] = std::min(low[axis], point[axis]);
					high[axis] = std::max(high[axis], point[axis]);
				}
			}
			Hollow hollow;
			for (int z = static_cast<int>(low[2]) / 2; z < static_cast<int>(high[2]) / 2; z++) {
				for (int y = static_cast<int>(low[1]) / 2; y < static_cast<int>(high[1]) / 2; y++) {
					// The stretch of this row the hull covers.
					double from = low[0];
					double to = high[0];
					for (const PointHull::Face &face : hull.Faces()) {
						const double room =
							face.Offset - face.Normal.Y * (2 * y + 1) - face.Normal.Z * (2 * z + 1);
						if (face.Normal.X > 0.0) {
							to = std::min(to, room / face.Normal.X);
						} else if (face.Normal.X < 0.0) {
							from = std::max(from, room / face.Normal.X);
						} else if (room < 0.0) {
							to = from - 1.0;
							break;
						}
					}
					const int first = static_cast<int>(std::ceil((from - 1.0) * 0.5));
					const int last = static_cast<int>(std::floor((to - 1.0) * 0.5));
					if (first > last) {
						continue;
					}
					const size_t start = solid.Index(first, y, z);
					const size_t end = solid.Index(last, y, z);
					const int64_t total =
						int64_t{solid.RowTotal[end]} - solid.RowTotal[start] + solid.Distance[start];
					hollow.Total += total;
					if (deepest && total > hollow.Deepest) {
						for (size_t at = start; at <= end; at++) {
							hollow.Deepest = std::max(hollow.Deepest, solid.Distance[at]);
						}
					}
				}
			}
			return hollow;
		}

		void Measure(const VoxelSolid &solid, PointHull &hull, Piece &piece) {
			piece.SixVolume = BuildCellHull(hull, piece.Reach);
			piece.Hollow = MeasureHollow(solid, hull, true).Deepest;
		}

		// The solid cells of a box, slab by slab along one axis.
		struct Slabs {
			std::vector<Extremes> Reach;
			std::vector<int64_t> Count;
		};

		void FillSlabs(const VoxelSolid &solid, const CellBox &box, size_t axis, Slabs &slabs) {
			const auto length = static_cast<size_t>(box.High[axis] - box.Low[axis]);
			slabs.Reach.assign(length, Extremes{});
			slabs.Count.assign(length, 0);
			// Only the two ends of a row can be an extreme in any direction.
			const size_t row = axis == 0 ? 1 : 0;
			const size_t other = 3 - axis - row;
			for (size_t slab = 0; slab < length; slab++) {
				for (int v = box.Low[other]; v < box.High[other]; v++) {
					int cell[3];
					cell[axis] = box.Low[axis] + static_cast<int>(slab);
					cell[other] = v;
					int first = -1;
					int last = -1;
					for (int u = box.Low[row]; u < box.High[row]; u++) {
						cell[row] = u;
						if (solid.Solid(cell[0], cell[1], cell[2])) {
							first = first < 0 ? u : first;
							last = u;
							slabs.Count[slab]++;
						}
					}
					if (first >= 0) {
						cell[row] = first;
						slabs.Reach[slab].Add(cell[0], cell[1], cell[2]);
						if (last != first) {
							cell[row] = last;
							slabs.Reach[slab].Add(cell[0], cell[1], cell[2]);
						}
					}
				}
			}
		}

		// Shrinks a box to its solid cells and measures the piece it makes.
		//
		// @return False when the box holds nothing.
		bool MakePiece(const VoxelSolid &solid, PointHull &hull, CellBox box, Piece &piece) {
			Slabs slabs;
			for (size_t axis = 0; axis < 3; axis++) {
				FillSlabs(solid, box, axis, slabs);
				size_t first = 0;
				size_t last = slabs.Count.size();
				while (first < last && slabs.Count[first] == 0) {
					first++;
				}
				while (last > first && slabs.Count[last - 1] == 0) {
					last--;
				}
				if (first == last) {
					return false;
				}
				box.High[axis] = box.Low[axis] + static_cast<int>(last);
				box.Low[axis] += static_cast<int>(first);
			}
			piece.Boxes = {box};
			piece.Reach = Extremes{};
			for (const Extremes &reach : slabs.Reach) {
				piece.Reach.Add(reach);
			}
			Measure(solid, hull, piece);
			return true;
		}

		// Finds the axis plane that leaves the least empty space in the two hulls
		// on either side of it.
		//
		// @return False when the box is one cell.
		bool
		BestCut(const VoxelSolid &solid, PointHull &hull, const CellBox &box, size_t &cutAxis, int &cutAt) {
			double best = std::numeric_limits<double>::infinity();
			int bestOffset = 0;
			Slabs slabs;
			std::vector<Extremes> below;
			std::vector<Extremes> above;
			std::vector<double> costs;
			for (size_t axis = 0; axis < 3; axis++) {
				const int length = box.High[axis] - box.Low[axis];
				if (length < 2) {
					continue;
				}
				FillSlabs(solid, box, axis, slabs);
				below.assign(static_cast<size_t>(length) + 1, Extremes{});
				above.assign(static_cast<size_t>(length) + 1, Extremes{});
				std::vector<int64_t> counted(static_cast<size_t>(length) + 1, 0);
				for (int at = 0; at < length; at++) {
					const auto slab = static_cast<size_t>(at);
					below[slab + 1] = below[slab];
					below[slab + 1].Add(slabs.Reach[slab]);
					counted[slab + 1] = counted[slab] + slabs.Count[slab];
					const auto mirror = static_cast<size_t>(length - 1 - at);
					above[mirror] = above[mirror + 1];
					above[mirror].Add(slabs.Reach[mirror]);
				}
				costs.assign(static_cast<size_t>(length) + 1, -1.0);

				const auto consider = [&](int plane) {
					if (plane < 1 || plane >= length || costs[static_cast<size_t>(plane)] >= 0.0) {
						return;
					}
					const auto at = static_cast<size_t>(plane);
					// A cell is 48 in units of a sixth of the doubled lattice.
					double cost =
						std::abs(
							2.0 * static_cast<double>(counted[at]) - static_cast<double>(counted.back())
						) *
						UNEVEN_WEIGHT;
					for (const Extremes *side : {&below[at], &above[at]}) {
						cost += BuildCellHull(hull, *side) / 48.0;
						cost += static_cast<double>(MeasureHollow(solid, hull, false).Total) * DEPTH_WEIGHT;
					}
					costs[at] = cost;
					const int offset = std::abs(2 * plane - length);
					if (cost < best || (cost == best && offset < bestOffset)) {
						best = cost;
						bestOffset = offset;
						cutAxis = axis;
						cutAt = box.Low[axis] + plane;
					}
				};
				const int step = std::max(1, length / COARSE_PLANES);
				for (int plane = step; plane < length; plane += step) {
					consider(plane);
				}
				// Refine around the best plane on this axis.
				int local = step;
				for (int plane = step; plane < length; plane += step) {
					if (costs[static_cast<size_t>(plane)] < costs[static_cast<size_t>(local)]) {
						local = plane;
					}
				}
				for (int plane = local - step + 1; plane < local + step; plane++) {
					consider(plane);
				}
			}
			return best < std::numeric_limits<double>::infinity();
		}

		// Cuts until every piece is nearly convex or there are too many.
		std::vector<Piece> Cut(const VoxelSolid &solid, PointHull &hull) {
			std::vector<Piece> pieces;
			Piece whole;
			if (!MakePiece(solid, hull, CellBox{{0, 0, 0}, solid.Size}, whole)) {
				return pieces;
			}
			pieces.push_back(std::move(whole));
			while (pieces.size() < MAXIMUM_PIECES) {
				size_t worst = 0;
				for (size_t at = 1; at < pieces.size(); at++) {
					if (pieces[at].Hollow > pieces[worst].Hollow) {
						worst = at;
					}
				}
				if (pieces[worst].Hollow <= HOLLOW_TOLERANCE) {
					break;
				}
				size_t axis = 0;
				int at = 0;
				const CellBox box = pieces[worst].Boxes[0];
				if (!BestCut(solid, hull, box, axis, at)) {
					break;
				}
				CellBox lower = box;
				CellBox upper = box;
				lower.High[axis] = at;
				upper.Low[axis] = at;
				Piece first;
				Piece second;
				// The box was tight, so both ends hold solid cells.
				MakePiece(solid, hull, lower, first);
				MakePiece(solid, hull, upper, second);
				pieces[worst] = std::move(first);
				pieces.push_back(std::move(second));
			}
			return pieces;
		}

		// Whether two pieces share a wall or come within a cell of it.
		bool Touching(const Piece &first, const Piece &second) {
			for (const CellBox &a : first.Boxes) {
				for (const CellBox &b : second.Boxes) {
					bool near = true;
					for (size_t axis = 0; axis < 3; axis++) {
						near = near && a.Low[axis] <= b.High[axis] + 1 && b.Low[axis] <= a.High[axis] + 1;
					}
					if (near) {
						return true;
					}
				}
			}
			return false;
		}

		// What joining two pieces would cost.
		struct Join {
			uint16_t Hollow = VoxelSolid::FAR_SQUARED;
			// Volume the joined hull has over the two apart.
			double Added = std::numeric_limits<double>::infinity();
			bool Known = false;
		};

		// Joins pieces while the union stays nearly convex, then by least harm
		// until no more than `MAXIMUM_COMPOUND_HULLS` are left.
		void Merge(const VoxelSolid &solid, PointHull &hull, std::vector<Piece> &pieces) {
			std::vector<std::vector<Join>> joins(pieces.size(), std::vector<Join>(pieces.size()));
			const auto price = [&](size_t first, size_t second) {
				Extremes reach = pieces[first].Reach;
				reach.Add(pieces[second].Reach);
				Join &join = joins[first][second];
				join.Added = BuildCellHull(hull, reach) - pieces[first].SixVolume - pieces[second].SixVolume;
				join.Hollow = MeasureHollow(solid, hull, true).Deepest;
				join.Known = true;
			};
			bool everyPair = false;
			const auto refresh = [&] {
				for (size_t first = 0; first < pieces.size(); first++) {
					for (size_t second = first + 1; second < pieces.size(); second++) {
						if (!joins[first][second].Known &&
							(everyPair || Touching(pieces[first], pieces[second]))) {
							price(first, second);
						}
					}
				}
			};
			while (pieces.size() > 1) {
				refresh();
				size_t bestFirst = 0;
				size_t bestSecond = 0;
				Join best;
				for (size_t first = 0; first < pieces.size(); first++) {
					for (size_t second = first + 1; second < pieces.size(); second++) {
						const Join &join = joins[first][second];
						if (!join.Known || (!everyPair && join.Hollow > HOLLOW_TOLERANCE)) {
							continue;
						}
						// Once joining does harm, depth is the harm.
						const bool better = everyPair && join.Hollow != best.Hollow
												? join.Hollow < best.Hollow
												: join.Added < best.Added;
						if (bestSecond == 0 || better) {
							best = join;
							bestFirst = first;
							bestSecond = second;
						}
					}
				}
				if (bestSecond == 0) {
					if (everyPair || pieces.size() <= MAXIMUM_COMPOUND_HULLS) {
						break;
					}
					everyPair = true;
					continue;
				}
				if (everyPair && pieces.size() <= MAXIMUM_COMPOUND_HULLS) {
					break;
				}

				Piece &into = pieces[bestFirst];
				const Piece &from = pieces[bestSecond];
				into.Boxes.insert(into.Boxes.end(), from.Boxes.begin(), from.Boxes.end());
				into.SixVolume += from.SixVolume + best.Added;
				into.Hollow = best.Hollow;
				into.Reach.Add(from.Reach);
				const auto gone = static_cast<std::ptrdiff_t>(bestSecond);
				pieces.erase(pieces.begin() + gone);
				joins.erase(joins.begin() + gone);
				for (auto &row : joins) {
					row.erase(row.begin() + gone);
				}
				for (size_t at = 0; at < pieces.size(); at++) {
					joins[std::min(at, bestFirst)][std::max(at, bestFirst)] = Join{};
				}
			}
		}

		// The furthest points of one piece of the mesh, one per direction.
		struct Corners {
			std::array<Point3, CORNER_DIRECTIONS> Point{};
			std::array<double, CORNER_DIRECTIONS> Reach{};
			bool Empty = true;

			void Add(const Point3 &point) {
				for (size_t at = 0; at < CORNER_DIRECTIONS; at++) {
					const double reach = DIRECTIONS[at][0] * point.X + DIRECTIONS[at][1] * point.Y +
										 DIRECTIONS[at][2] * point.Z;
					if (Empty || reach > Reach[at]) {
						Reach[at] = reach;
						Point[at] = point;
					}
				}
				Empty = false;
			}
		};

		// Adds the part of a triangle inside a box.
		void AddClipped(Corners &corners, const Point3 *triangle, const CellBox &box) {
			for (size_t axis = 0; axis < 3; axis++) {
				const double low = std::min({triangle[0][axis], triangle[1][axis], triangle[2][axis]});
				const double high = std::max({triangle[0][axis], triangle[1][axis], triangle[2][axis]});
				if (low > box.High[axis] || high < box.Low[axis]) {
					return;
				}
			}
			// Each of the six walls can add one corner to a convex polygon.
			std::array<Point3, 10> polygon{triangle[0], triangle[1], triangle[2]};
			size_t count = 3;
			for (size_t axis = 0; axis < 3 && count > 0; axis++) {
				for (const double side : {1.0, -1.0}) {
					const double wall = side > 0.0 ? box.High[axis] : box.Low[axis];
					std::array<Point3, 10> kept;
					size_t keptCount = 0;
					for (size_t at = 0; at < count; at++) {
						const Point3 &from = polygon[at];
						const Point3 &to = polygon[(at + 1) % count];
						const double fromRoom = (wall - from[axis]) * side;
						const double toRoom = (wall - to[axis]) * side;
						if (fromRoom >= 0.0 && keptCount < kept.size()) {
							kept[keptCount++] = from;
						}
						if ((fromRoom >= 0.0) != (toRoom >= 0.0) && keptCount < kept.size()) {
							const double along = fromRoom / (fromRoom - toRoom);
							kept[keptCount++] = {
								from.X + (to.X - from.X) * along,
								from.Y + (to.Y - from.Y) * along,
								from.Z + (to.Z - from.Z) * along,
							};
						}
					}
					polygon = kept;
					count = keptCount;
				}
			}
			for (size_t at = 0; at < count; at++) {
				corners.Add(polygon[at]);
			}
		}

		// The least distance between a hull's face and the corner furthest behind
		// it.
		double Thickness(const PointHull &hull) {
			double least = std::numeric_limits<double>::infinity();
			for (const PointHull::Face &face : hull.Faces()) {
				double depth = 0.0;
				for (const PointHull::Face &other : hull.Faces()) {
					for (const uint32_t corner : other.Corner) {
						depth = std::max(
							depth, (face.Offset - face.Normal.Dot(hull.Points()[corner])) / face.Length
						);
					}
				}
				least = std::min(least, depth);
			}
			return least;
		}

		// Grows a hull over `candidates`, the point furthest outside first, until
		// the rest are close enough or the corners run out.
		bool GrowHull(
			PointHull &hull,
			std::span<const Point3> candidates,
			size_t maximumCorners,
			std::vector<uint32_t> &corners
		) {
			if (!hull.Build(candidates, PLANE_TOLERANCE, true)) {
				return false;
			}
			for (;;) {
				hull.Corners(corners);
				if (corners.size() >= maximumCorners) {
					return true;
				}
				double furthest = CORNER_TOLERANCE;
				const Point3 *next = nullptr;
				for (const Point3 &candidate : candidates) {
					const double outside = hull.Outside(candidate);
					if (outside > furthest) {
						furthest = outside;
						next = &candidate;
					}
				}
				if (next == nullptr || !hull.Add(*next)) {
					return true;
				}
			}
		}

		// The distinct corners of a piece, each swollen by `half` on every axis.
		std::vector<Point3> Candidates(const Corners &corners, double half) {
			std::vector<Point3> points;
			for (size_t at = 0; at < CORNER_DIRECTIONS; at++) {
				const Point3 &point = corners.Point[at];
				const auto &direction = DIRECTIONS[at];
				const auto walls = [&](size_t axis) { return half > 0.0 && direction[axis] == 0 ? 2 : 1; };
				for (int i = 0; i < walls(0); i++) {
					for (int j = 0; j < walls(1); j++) {
						for (int k = 0; k < walls(2); k++) {
							const int pick[3] = {i, j, k};
							double moved[3];
							for (size_t axis = 0; axis < 3; axis++) {
								const double side = direction[axis] == 0
														? (walls(axis) == 2 ? pick[axis] * 2 - 1 : 0)
														: (direction[axis] > 0 ? 1 : -1);
								moved[axis] = point[axis] + side * half;
							}
							const Point3 swollen{moved[0], moved[1], moved[2]};
							if (std::find(points.begin(), points.end(), swollen) == points.end()) {
								points.push_back(swollen);
							}
						}
					}
				}
			}
			return points;
		}

		// Turns one piece's corners into a hull in the mesh's own space.
		ConvexHull
		Finish(const VoxelSolid &solid, PointHull &hull, const Corners &corners, size_t maximumCorners) {
			std::vector<uint32_t> used;
			bool thick = GrowHull(hull, Candidates(corners, 0.0), maximumCorners, used);
			thick = thick && Thickness(hull) >= SHEET_HALF_THICKNESS;
			if (!thick && !GrowHull(hull, Candidates(corners, SHEET_HALF_THICKNESS), maximumCorners, used)) {
				return {};
			}

			// The hull is built in voxel space, where the weld distance is small
			// against any piece, and then placed.
			std::vector<core::Vector3> points;
			points.reserve(used.size());
			for (const uint32_t at : used) {
				const Point3 &point = hull.Points()[at];
				points.push_back({
					static_cast<float>(point.X),
					static_cast<float>(point.Y),
					static_cast<float>(point.Z),
				});
			}
			ConvexHull built = BuildConvexHull(points);
			if (!built.Solid()) {
				return {};
			}
			for (core::Vector3 &point : built.Points) {
				point = core::Vector3{
					static_cast<float>(point.X * solid.CellSize + solid.Origin[0]),
					static_cast<float>(point.Y * solid.CellSize + solid.Origin[1]),
					static_cast<float>(point.Z * solid.CellSize + solid.Origin[2]),
				};
			}
			built.Bounds = core::AABB{built.Points[0], built.Points[0]};
			for (const core::Vector3 &point : built.Points) {
				built.Bounds = built.Bounds.Union(core::AABB{point, point});
			}
			for (HullFace &face : built.Faces) {
				face.Offset = face.Normal.Dot(built.Points[built.Loops[face.FirstIndex]]);
				for (uint32_t at = 1; at < face.IndexCount; at++) {
					const core::Vector3 &point = built.Points[built.Loops[face.FirstIndex + at]];
					face.Offset = std::max(face.Offset, face.Normal.Dot(point));
				}
			}
			return built;
		}
	}

	CompoundHull
	BuildCompoundHull(std::span<const core::Vector3> vertices, std::span<const uint32_t> indices) {
		ENGINE_PROFILE("collision compound build");
		const core::ScopedObservation timed("collision.compound.build");

		const VoxelSolid solid = Voxelise(vertices, indices, RESOLUTION);
		if (solid.Cells.empty()) {
			ENGINE_WARN("no usable triangle out of {}; the compound is empty", indices.size() / 3);
			return {};
		}
		PointHull hull;
		std::vector<Piece> pieces = Cut(solid, hull);
		Merge(solid, hull, pieces);

		std::vector<Corners> corners(pieces.size());
		for (size_t at = 0; at + 2 < solid.Corners.size(); at += 3) {
			for (size_t piece = 0; piece < pieces.size(); piece++) {
				for (const CellBox &box : pieces[piece].Boxes) {
					AddClipped(corners[piece], &solid.Corners[at], box);
				}
			}
		}
		uint16_t hollow = 0;
		std::vector<ConvexHull> hulls;
		hulls.reserve(pieces.size());
		for (size_t piece = 0; piece < pieces.size(); piece++) {
			hollow = std::max(hollow, pieces[piece].Hollow);
			// The triangles do not reach a box corner inside the solid.
			for (const CellBox &box : pieces[piece].Boxes) {
				for (int corner = 0; corner < 8; corner++) {
					int cell[3];
					double wall[3];
					for (size_t axis = 0; axis < 3; axis++) {
						const bool far = ((corner >> axis) & 1) != 0;
						cell[axis] = far ? box.High[axis] - 1 : box.Low[axis];
						wall[axis] = far ? box.High[axis] : box.Low[axis];
					}
					if (solid.Cells[solid.Index(cell[0], cell[1], cell[2])] == Voxel::Interior) {
						corners[piece].Add({wall[0], wall[1], wall[2]});
					}
				}
			}
			if (corners[piece].Empty) {
				continue;
			}
			hulls.push_back(Finish(
				solid,
				hull,
				corners[piece],
				pieces.size() == 1 ? MAXIMUM_HULL_POINTS : MAXIMUM_COMPOUND_HULL_POINTS
			));
		}

		CompoundHull compound = AssembleCompoundHull(std::move(hulls));
		// Depth is measured between cell centres. A point of each cell can lie
		// half a diagonal from its centre.
		compound.Error =
			static_cast<float>((std::sqrt(static_cast<double>(hollow)) + std::sqrt(3.0)) * solid.CellSize);
		return compound;
	}
}
