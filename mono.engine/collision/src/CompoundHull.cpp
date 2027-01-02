#include <engine/collision/CompoundHull.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace engine::collision {

	namespace {
		float Along(const core::Vector3 &value, size_t axis) {
			return axis == 0 ? value.X : (axis == 1 ? value.Y : value.Z);
		}

		// Volume integrals about the origin, in double because a bowl's hulls
		// cancel most of each other's first moments.
		struct Integrals {
			double Volume = 0.0;
			double First[3] = {};
			// XX, YY, ZZ, XY, XZ, YZ.
			double Second[6] = {};
		};

		// Adds the tetrahedron from `origin` to one triangle. The signed volumes
		// cancel outside a closed surface.
		void AddTetrahedron(
			Integrals &into,
			const core::Vector3 &origin,
			const core::Vector3 &a,
			const core::Vector3 &b,
			const core::Vector3 &c
		) {
			const double p[3][3] = {
				{double(a.X) - origin.X, double(a.Y) - origin.Y, double(a.Z) - origin.Z},
				{double(b.X) - origin.X, double(b.Y) - origin.Y, double(b.Z) - origin.Z},
				{double(c.X) - origin.X, double(c.Y) - origin.Y, double(c.Z) - origin.Z},
			};
			const double six = p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) -
							   p[0][1] * (p[1][0] * p[2][2] - p[1][2] * p[2][0]) +
							   p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0]);
			into.Volume += six / 6.0;
			double sum[3];
			for (size_t axis = 0; axis < 3; axis++) {
				sum[axis] = p[0][axis] + p[1][axis] + p[2][axis];
				into.First[axis] += six * sum[axis] / 24.0;
			}
			const auto product = [&](size_t i, size_t j) {
				double total = sum[i] * sum[j];
				for (const auto &corner : p) {
					total += corner[i] * corner[j];
				}
				return six * total / 120.0;
			};
			into.Second[0] += product(0, 0);
			into.Second[1] += product(1, 1);
			into.Second[2] += product(2, 2);
			into.Second[3] += product(0, 1);
			into.Second[4] += product(0, 2);
			into.Second[5] += product(1, 2);
		}

		void AddHull(Integrals &into, const ConvexHull &hull, const core::Vector3 &origin) {
			for (const HullFace &face : hull.Faces) {
				const core::Vector3 &first = hull.Points[hull.Loops[face.FirstIndex]];
				for (uint32_t at = 1; at + 1 < face.IndexCount; at++) {
					AddTetrahedron(
						into,
						origin,
						first,
						hull.Points[hull.Loops[face.FirstIndex + at]],
						hull.Points[hull.Loops[face.FirstIndex + at + 1]]
					);
				}
			}
		}

		MassProperties Resolve(const Integrals &sum, const core::Vector3 &origin) {
			MassProperties mass;
			if (!(sum.Volume > 0.0) || !std::isfinite(sum.Volume)) {
				mass.Centre = origin;
				return mass;
			}
			const double x = sum.First[0] / sum.Volume;
			const double y = sum.First[1] / sum.Volume;
			const double z = sum.First[2] / sum.Volume;
			mass.Volume = static_cast<float>(sum.Volume);
			mass.Centre = core::Vector3{
				static_cast<float>(origin.X + x),
				static_cast<float>(origin.Y + y),
				static_cast<float>(origin.Z + z),
			};
			mass.Squared = core::Vector3{
				static_cast<float>(std::max(0.0, sum.Second[0] / sum.Volume - x * x)),
				static_cast<float>(std::max(0.0, sum.Second[1] / sum.Volume - y * y)),
				static_cast<float>(std::max(0.0, sum.Second[2] / sum.Volume - z * z)),
			};
			mass.Products = core::Vector3{
				static_cast<float>(sum.Second[3] / sum.Volume - x * y),
				static_cast<float>(sum.Second[4] / sum.Volume - x * z),
				static_cast<float>(sum.Second[5] / sum.Volume - y * z),
			};
			return mass;
		}

		MassProperties Weigh(const CompoundHull &compound) {
			Integrals sum;
			const core::Vector3 origin = (compound.Bounds.Minimum + compound.Bounds.Maximum) * 0.5f;
			for (const ConvexHull &hull : compound.Hulls)
				AddHull(sum, hull, origin);
			return Resolve(sum, origin);
		}

		// Splits `order` at the median along the widest spread of hull centres,
		// and appends the hulls to `sorted` leaf by leaf.
		uint32_t BuildNode(
			std::span<uint32_t> order,
			std::vector<ConvexHull> &hulls,
			std::vector<ConvexHull> &sorted,
			std::vector<CompoundNode> &nodes
		) {
			const auto index = static_cast<uint32_t>(nodes.size());
			nodes.emplace_back();
			if (order.size() == 1) {
				CompoundNode &leaf = nodes[index];
				leaf.Bounds = hulls[order[0]].Bounds;
				leaf.First = static_cast<uint32_t>(sorted.size());
				sorted.push_back(std::move(hulls[order[0]]));
				return index;
			}

			const auto centre = [&hulls](uint32_t hull, size_t axis) {
				const core::AABB &bounds = hulls[hull].Bounds;
				return Along(bounds.Minimum, axis) + Along(bounds.Maximum, axis);
			};
			size_t widest = 0;
			float spread = -1.0f;
			for (size_t axis = 0; axis < 3; axis++) {
				float low = centre(order[0], axis);
				float high = low;
				for (const uint32_t hull : order) {
					low = std::min(low, centre(hull, axis));
					high = std::max(high, centre(hull, axis));
				}
				if (high - low > spread) {
					spread = high - low;
					widest = axis;
				}
			}
			std::sort(order.begin(), order.end(), [&](uint32_t left, uint32_t right) {
				const float a = centre(left, widest);
				const float b = centre(right, widest);
				return a != b ? a < b : left < right;
			});

			const size_t half = order.size() / 2;
			const uint32_t left = BuildNode(order.first(half), hulls, sorted, nodes);
			const uint32_t right = BuildNode(order.subspan(half), hulls, sorted, nodes);
			nodes[index].First = left;
			nodes[index].Right = right;
			nodes[index].Bounds = nodes[left].Bounds.Union(nodes[right].Bounds);
			return index;
		}
	}

	MassProperties MassOfHull(const ConvexHull &hull) {
		Integrals sum;
		const core::Vector3 origin = (hull.Bounds.Minimum + hull.Bounds.Maximum) * 0.5f;
		AddHull(sum, hull, origin);
		return Resolve(sum, origin);
	}

	CompoundHull AssembleCompoundHull(std::vector<ConvexHull> hulls) {
		std::erase_if(hulls, [](const ConvexHull &hull) { return !hull.Solid(); });
		if (hulls.size() > MAXIMUM_COMPOUND_HULLS) {
			hulls.resize(MAXIMUM_COMPOUND_HULLS);
		}

		CompoundHull compound;
		if (hulls.empty()) {
			return compound;
		}
		std::vector<uint32_t> order(hulls.size());
		std::iota(order.begin(), order.end(), 0u);
		compound.Hulls.reserve(hulls.size());
		compound.Nodes.reserve(hulls.size() * 2 - 1);
		BuildNode(order, hulls, compound.Hulls, compound.Nodes);
		compound.Bounds = compound.Nodes[0].Bounds;
		compound.Mass = Weigh(compound);
		return compound;
	}

	CompoundHull
	RefitCompound(const CompoundHull &compound, const core::Vector3 &centre, const core::Vector3 &stretch) {
		CompoundHull fitted;
		fitted.Hulls.reserve(compound.Hulls.size());
		for (const ConvexHull &hull : compound.Hulls)
			fitted.Hulls.push_back(RefitHull(hull, centre, stretch));
		const auto refit = [&](const core::AABB &box) {
			return core::AABB{(box.Minimum - centre) * stretch, (box.Maximum - centre) * stretch};
		};
		fitted.Nodes = compound.Nodes;
		for (CompoundNode &node : fitted.Nodes)
			node.Bounds = refit(node.Bounds);
		fitted.Bounds = refit(compound.Bounds);
		fitted.Mass = Weigh(fitted);
		fitted.Error = compound.Error * std::max({stretch.X, stretch.Y, stretch.Z});
		return fitted;
	}

	size_t OverlapHulls(const CompoundHull &compound, const core::AABB &box, std::span<uint32_t> out) {
		if (compound.Nodes.empty() || out.empty()) {
			return 0;
		}
		// A median split of at most `MAXIMUM_COMPOUND_HULLS` is six levels deep,
		// and the walk holds one pending node per level.
		uint32_t pending[16];
		size_t depth = 0;
		pending[depth++] = 0;
		size_t written = 0;
		while (depth > 0 && written < out.size()) {
			const CompoundNode &node = compound.Nodes[pending[--depth]];
			if (!node.Bounds.Overlaps(box)) {
				continue;
			}
			if (node.Leaf()) {
				out[written++] = node.First;
				continue;
			}
			// Left last, so it is walked first and the hulls come out in order.
			pending[depth++] = node.Right;
			pending[depth++] = node.First;
		}
		return written;
	}
}
