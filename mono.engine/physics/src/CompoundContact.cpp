#include "CompoundContact.hpp"

#include "FaceManifold.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::physics {

	namespace {
		// Contacts whose normals are closer than this share a manifold. About
		// ten degrees: wide enough to join the facets of one curved wall, narrow
		// enough to keep a floor and the wall beside it apart.
		constexpr float SAME_NORMAL = 0.985f;

		// How far outside a hull's face the neighbouring hull is looked for, as
		// a part of the compound's longest side, and the most it may be in
		// metres. Far enough to cross the thin overlap neighbours are built with.
		constexpr float SEAM_PROBE = 0.02f;
		constexpr float SEAM_PROBE_LIMIT = 0.01f;

		// The most pieces or triangles one pair is charged for.
		constexpr size_t MAXIMUM_REACHED = 256;
		static_assert(MAXIMUM_REACHED >= collision::MAXIMUM_COMPOUND_HULLS);

		// One solved hull pair.
		struct PieceContact {
			ContactSolution Solution;
			float Depth = 0.0f;
			uint32_t First = 0;
			uint32_t Second = 0;
			bool Buried = false;
			bool Grazing = false;
		};

		// The box a local box fills once placed.
		core::AABB PlacedBox(const core::CFrame &frame, const core::AABB &local) {
			const core::Vector3 centre =
				frame.Position + frame.VectorToWorldSpace((local.Minimum + local.Maximum) * 0.5f);
			return core::OrientedBoxBounds(
				core::CFrame(centre, frame.Rotation()), (local.Maximum - local.Minimum) * 0.5f
			);
		}

		// `world` in the space of `frame`, grown by the contact tolerance.
		core::AABB LocalBox(const core::CFrame &frame, const core::AABB &world) {
			const core::Vector3 middle = ToLocalPoint(frame, (world.Minimum + world.Maximum) * 0.5f);
			const core::Vector3 half = (world.Maximum - world.Minimum) * 0.5f;
			const core::Vector3 right = frame.RightVector();
			const core::Vector3 up = frame.UpVector();
			const core::Vector3 back = frame.VectorToWorldSpace(core::Vector3::ZAxis);
			const auto reach = [&half](const core::Vector3 &axis) {
				return std::abs(axis.X) * half.X + std::abs(axis.Y) * half.Y + std::abs(axis.Z) * half.Z +
					   CONTACT_TOLERANCE;
			};
			return core::AABB::FromCentre(middle, core::Vector3{reach(right), reach(up), reach(back)});
		}

		// The distance between two boxes; zero when they meet.
		float BoxGap(const core::AABB &a, const core::AABB &b) {
			const auto apart = [](float lowA, float highA, float lowB, float highB) {
				return std::max({lowB - highA, lowA - highB, 0.0f});
			};
			return core::Vector3{
				apart(a.Minimum.X, a.Maximum.X, b.Minimum.X, b.Maximum.X),
				apart(a.Minimum.Y, a.Maximum.Y, b.Minimum.Y, b.Maximum.Y),
				apart(a.Minimum.Z, a.Maximum.Z, b.Minimum.Z, b.Maximum.Z),
			}
				.Magnitude();
		}

		bool Inside(const collision::ConvexHull &hull, const core::Vector3 &point) {
			return hull.Bounds.Contains(point) &&
				   std::ranges::all_of(hull.Faces, [&point](const collision::HullFace &face) {
					   return face.Normal.Dot(point) <= face.Offset;
				   });
		}

		// Whether the surface at `point`, facing `outward`, lies inside another
		// hull of the same compound.
		bool BuriedIn(
			const ShapeInstance &shape,
			uint32_t piece,
			const core::Vector3 &point,
			const core::Vector3 &outward
		) {
			if (shape.Compound == nullptr) return false;
			const core::Vector3 size = shape.Compound->Bounds.Size();
			const float step = std::min(SEAM_PROBE * std::max({size.X, size.Y, size.Z}), SEAM_PROBE_LIMIT);
			const core::Vector3 local = ToLocalPoint(shape.Frame, point + outward * step);
			for (uint32_t other = 0; other < PieceCount(shape); other++) {
				if (other != piece && Inside(shape.Compound->Hulls[other], local)) return true;
			}
			return false;
		}

		uint32_t PieceKey(uint32_t first, uint32_t second) {
			return ((first * 33u + second) % 255u + 1u) << 24;
		}
	}

	ShapeInstance PieceOf(const ShapeInstance &shape, uint32_t piece) {
		if (shape.Compound == nullptr) return shape;
		return ShapeInstance{
			shape.Frame, shape.Extent, scene::ShapeKind::Hull, &shape.Compound->Hulls[piece], nullptr
		};
	}

	core::AABB PieceReach(const ShapeInstance &shape, uint32_t piece) {
		return shape.Compound == nullptr ? ShapeReach(shape)
										 : PlacedBox(shape.Frame, shape.Compound->Hulls[piece].Bounds);
	}

	size_t PiecesNear(const ShapeInstance &shape, const core::AABB &world, std::span<uint32_t> out) {
		if (shape.Compound == nullptr) {
			out[0] = 0;
			return 1;
		}
		return collision::OverlapHulls(*shape.Compound, LocalBox(shape.Frame, world), out);
	}

	void PieceBoxes::Fill(const ShapeInstance &shape, Side &side) {
		side.Count = PieceCount(shape);
		if (shape.Compound == nullptr) {
			const core::AABB reach = ShapeReach(shape);
			side.Axes = {core::Vector3::XAxis, core::Vector3::YAxis, core::Vector3::ZAxis};
			side.Centres[0] = side.Centres[1] = reach.Centre();
			side.Halves[0] = side.Halves[1] = reach.Size() * 0.5f;
			return;
		}
		side.Axes = {
			shape.Frame.VectorToWorldSpace(core::Vector3::XAxis),
			shape.Frame.VectorToWorldSpace(core::Vector3::YAxis),
			shape.Frame.VectorToWorldSpace(core::Vector3::ZAxis),
		};
		for (uint32_t piece = 0; piece <= side.Count; piece++) {
			const core::AABB &box =
				piece == side.Count ? shape.Compound->Bounds : shape.Compound->Hulls[piece].Bounds;
			const core::Vector3 middle = box.Centre();
			side.Centres[piece] = shape.Frame.Position + side.Axes[0] * middle.X +
								  side.Axes[1] * middle.Y + side.Axes[2] * middle.Z;
			side.Halves[piece] = box.Size() * 0.5f;
		}
	}

	PieceBoxes::PieceBoxes(const ShapeInstance &first, const ShapeInstance &second) {
		Fill(first, First);
		Fill(second, Second);
		for (size_t i = 0; i < 3; i++)
			for (size_t j = 0; j < 3; j++)
				Turn[i][j] = std::abs(First.Axes[i].Dot(Second.Axes[j]));
	}

	size_t PieceBoxes::Near(
		uint32_t piece, const core::Vector3 &travel, float margin, std::span<uint32_t> out
	) const {
		const core::Vector3 &centre = First.Centres[piece];
		const float half[3] = {First.Halves[piece].X, First.Halves[piece].Y, First.Halves[piece].Z};
		// What each axis is worth whichever piece is tried: the motion along it,
		// and how far the moving piece reaches along the axes of the second.
		float along[6];
		float reach[3];
		for (size_t axis = 0; axis < 3; axis++) {
			along[axis] = travel.Dot(First.Axes[axis]);
			along[axis + 3] = travel.Dot(Second.Axes[axis]);
			reach[axis] = half[0] * Turn[0][axis] + half[1] * Turn[1][axis] + half[2] * Turn[2][axis];
		}
		const auto apart = [margin](float offset, float size, float motion) {
			const float closing = offset > 0.0f ? motion : -motion;
			return std::abs(offset) - size > margin + std::max(closing, 0.0f);
		};
		const auto parted = [&](uint32_t other) {
			const core::Vector3 offset = Second.Centres[other] - centre;
			const core::Vector3 &size = Second.Halves[other];
			const float sizes[3] = {size.X, size.Y, size.Z};
			for (size_t axis = 0; axis < 3; axis++)
				if (apart(offset.Dot(Second.Axes[axis]), sizes[axis] + reach[axis], along[axis + 3])) return true;
			for (size_t axis = 0; axis < 3; axis++) {
				const float across =
					size.X * Turn[axis][0] + size.Y * Turn[axis][1] + size.Z * Turn[axis][2];
				if (apart(offset.Dot(First.Axes[axis]), half[axis] + across, along[axis])) return true;
			}
			return false;
		};
		if (parted(Second.Count)) return 0;
		size_t count = 0;
		for (uint32_t other = 0; other < Second.Count; other++)
			if (!parted(other)) out[count++] = other;
		return count;
	}

	uint64_t CompoundPairWork(const ShapeInstance &first, const ShapeInstance &second, float reach) {
		// The pieces `shape` has near the other one: how many, the corners a
		// distance search reads, and the faces and edges a manifold is cut from.
		struct Share {
			uint64_t Pieces = 0;
			uint64_t Corners = 0;
			uint64_t Features = 0;
			uint64_t Walk = 1;
		};
		const auto near = [reach](const ShapeInstance &shape, const ShapeInstance &other) {
			Share share;
			core::AABB box = ShapeReach(other);
			box.Minimum = box.Minimum - core::Vector3{reach, reach, reach};
			box.Maximum = box.Maximum + core::Vector3{reach, reach, reach};
			std::array<uint32_t, MAXIMUM_REACHED> reached;
			if (shape.Mesh != nullptr) {
				share.Walk += shape.Mesh->Hierarchy.size();
				share.Pieces = collision::OverlapTriangles(*shape.Mesh, LocalBox(shape.Frame, box), reached);
				share.Corners = share.Features = share.Pieces * 3;
				return share;
			}
			if (shape.Compound != nullptr) share.Walk += shape.Compound->Nodes.size();
			share.Pieces = PiecesNear(shape, box, reached);
			for (uint64_t at = 0; at < share.Pieces; at++) {
				const ShapeInstance piece = PieceOf(shape, reached[at]);
				share.Corners += piece.Hull == nullptr ? 1 : piece.Hull->Points.size();
				share.Features += PhysicsShapeWork(piece);
			}
			return share;
		};
		const Share a = near(first, second);
		const Share b = near(second, first);
		if (a.Pieces == 0 || b.Pieces == 0) return a.Walk + b.Walk;
		// The hulls of a compound share its volume out and hardly overlap, so the
		// pairs whose boxes meet grow with the sum of the pieces and not the
		// product. Each is one distance search; about one a pair becomes a manifold.
		const uint64_t searches = std::min(a.Pieces * b.Pieces, a.Pieces + b.Pieces);
		const uint64_t search = a.Corners / a.Pieces + b.Corners / b.Pieces + 1;
		return a.Walk + b.Walk + searches * search + a.Features / a.Pieces + b.Features / b.Pieces;
	}

	PairContacts CompoundContacts(const ShapeInstance &first, const ShapeInstance &second) {
		PairContacts answer;

		// Reused across calls on one worker, so a resting pile allocates once.
		thread_local std::vector<PieceContact> solved;
		solved.clear();
		// Hull pairs that miss by less than the tolerance. They hold a body that
		// rests on several hulls, and count only beside one that touches.
		thread_local std::vector<PieceContact> grazing;
		grazing.clear();

		std::array<uint32_t, collision::MAXIMUM_COMPOUND_HULLS> firsts;
		std::array<uint32_t, collision::MAXIMUM_COMPOUND_HULLS> seconds;
		const size_t firstCount = PiecesNear(first, ShapeReach(second), firsts);
		if (firstCount == 0) return answer;
		const PieceBoxes boxes(first, second);
		for (size_t i = 0; i < firstCount; i++) {
			const ShapeInstance pieceA = PieceOf(first, firsts[i]);
			const size_t secondCount =
				boxes.Near(firsts[i], core::Vector3::Zero, CONTACT_TOLERANCE, seconds);
			for (size_t j = 0; j < secondCount; j++) {
				const ShapeInstance pieceB = PieceOf(second, seconds[j]);
				PieceContact contact;
				contact.First = firsts[i];
				contact.Second = seconds[j];
				const uint32_t key = PieceKey(contact.First, contact.Second);
				// Most pairs whose boxes meet miss, and the distance settles
				// those without a manifold. A mesh has no distance to ask for.
				if (pieceA.Shape != scene::ShapeKind::Mesh && pieceB.Shape != scene::ShapeKind::Mesh) {
					const ConvexSeparation gap = ClosestPoints(pieceA, pieceB, CONTACT_TOLERANCE);
					if (!gap.Overlapping && gap.Distance > CONVEX_EPSILON) {
						if (gap.Distance > CONTACT_TOLERANCE) continue;
						const core::Vector3 normal = (gap.OnSecond - gap.OnFirst).Unit();
						if (!(normal.MagnitudeSquared() > 0.0f)) continue;
						contact.Solution = SinglePoint(normal, gap.OnSecond, 0.0f, key);
						contact.Grazing = true;
						grazing.push_back(contact);
						continue;
					}
				}
				contact.Solution = ConvexContact(pieceA, pieceB);
				if (!contact.Solution.Touching) continue;
				size_t deepest = 0;
				for (size_t point = 0; point < contact.Solution.PointCount; point++) {
					contact.Solution.Features[point] |= key;
					if (contact.Solution.Penetrations[point] > contact.Solution.Penetrations[deepest])
						deepest = point;
				}
				contact.Depth = contact.Solution.Penetrations[deepest];
				const core::Vector3 &normal = contact.Solution.Normal;
				const core::Vector3 &onSecond = contact.Solution.Positions[deepest];
				contact.Buried = BuriedIn(second, contact.Second, onSecond, -normal) ||
								 BuriedIn(first, contact.First, onSecond + normal * contact.Depth, normal);
				solved.push_back(contact);
			}
		}
		if (solved.empty()) return answer;

		// A pair deep enough that every face it meets is buried still overlaps,
		// so then the buried ones are all there is to go by.
		if (!std::ranges::all_of(solved, &PieceContact::Buried)) {
			std::erase_if(solved, [](const PieceContact &contact) { return contact.Buried; });
		}
		solved.insert(solved.end(), grazing.begin(), grazing.end());

		// Deepest first; the hull indices settle a tie, so the order is a
		// function of the pair and not of the sort.
		std::ranges::sort(solved, [](const PieceContact &a, const PieceContact &b) {
			if (a.Depth != b.Depth) return a.Depth > b.Depth;
			if (a.First != b.First) return a.First < b.First;
			return a.Second < b.Second;
		});

		// Each group takes the normal of its deepest contact.
		constexpr size_t NO_GROUP = MAXIMUM_PAIR_MANIFOLDS;
		std::array<core::Vector3, MAXIMUM_PAIR_MANIFOLDS> normals;
		thread_local std::array<std::vector<ManifoldCandidate>, MAXIMUM_PAIR_MANIFOLDS> points;
		thread_local std::array<std::vector<uint32_t>, MAXIMUM_PAIR_MANIFOLDS> features;
		for (const PieceContact &contact : solved) {
			size_t group = NO_GROUP;
			float nearest = SAME_NORMAL;
			for (size_t at = 0; at < answer.Count; at++) {
				const float along = normals[at].Dot(contact.Solution.Normal);
				if (along > nearest) {
					nearest = along;
					group = at;
				}
			}
			if (group == NO_GROUP) {
				// One that only grazes may hold a group up, not start one.
				if (contact.Grazing || answer.Count == MAXIMUM_PAIR_MANIFOLDS) continue;
				group = answer.Count++;
				normals[group] = contact.Solution.Normal;
				points[group].clear();
				features[group].clear();
			}
			for (size_t point = 0; point < contact.Solution.PointCount; point++) {
				points[group].push_back(
					ManifoldCandidate{
						contact.Solution.Positions[point],
						contact.Solution.Penetrations[point],
						features[group].size(),
					}
				);
				features[group].push_back(contact.Solution.Features[point]);
			}
		}

		for (size_t group = 0; group < answer.Count; group++) {
			ContactSolution &solution = answer.Solutions[group];
			solution.Touching = true;
			solution.Normal = normals[group];
			const size_t kept = ReduceToBudget(points[group].data(), points[group].size(), normals[group]);
			solution.PointCount = static_cast<uint8_t>(kept);
			for (size_t point = 0; point < kept; point++) {
				const ManifoldCandidate &from = points[group][point];
				solution.Positions[point] = from.Position;
				solution.Penetrations[point] = from.Penetration;
				solution.Features[point] = features[group][from.Source];
			}
		}
		return answer;
	}

	ConvexSeparation
	CompoundClosestPoints(const ShapeInstance &first, const ShapeInstance &second, float within) {
		ConvexSeparation best;
		best.Distance = std::numeric_limits<float>::max();
		float limit = within;

		// The distance between boxes is never more than the one between what
		// they hold, so a pair whose boxes are further apart than the limit, or
		// than the nearest hulls so far, cannot win.
		const core::AABB whole = ShapeReach(second);
		if (BoxGap(ShapeReach(first), whole) > limit) return best;
		std::array<core::AABB, collision::MAXIMUM_COMPOUND_HULLS> seconds;
		for (uint32_t b = 0; b < PieceCount(second); b++) {
			seconds[b] = PieceReach(second, b);
		}
		for (uint32_t a = 0; a < PieceCount(first); a++) {
			const core::AABB reach = PieceReach(first, a);
			if (BoxGap(reach, whole) > limit) continue;
			for (uint32_t b = 0; b < PieceCount(second); b++) {
				if (BoxGap(reach, seconds[b]) > limit) continue;
				const ConvexSeparation gap = ClosestPoints(PieceOf(first, a), PieceOf(second, b), limit);
				if (gap.Overlapping) return gap;
				if (gap.Distance < best.Distance && gap.Distance <= limit) {
					best = gap;
					limit = gap.Distance;
				}
			}
		}
		return best;
	}

	ConvexPenetration CompoundPenetration(const ShapeInstance &first, const ShapeInstance &second) {
		ConvexPenetration best;
		std::array<uint32_t, collision::MAXIMUM_COMPOUND_HULLS> firsts;
		std::array<uint32_t, collision::MAXIMUM_COMPOUND_HULLS> seconds;
		const size_t firstCount = PiecesNear(first, ShapeReach(second), firsts);
		for (size_t i = 0; i < firstCount; i++) {
			const size_t secondCount = PiecesNear(second, PieceReach(first, firsts[i]), seconds);
			for (size_t j = 0; j < secondCount; j++) {
				const ConvexPenetration hit =
					PenetrationBetween(PieceOf(first, firsts[i]), PieceOf(second, seconds[j]));
				if (hit.Overlapping && (!best.Overlapping || hit.Depth > best.Depth)) best = hit;
			}
		}
		return best;
	}
}
