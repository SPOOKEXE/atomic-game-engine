#include "BodyShapes.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/collision/ConvexHull.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

namespace engine::render {
	namespace {
		glm::vec3 VectorOf(const core::Vector3 &value) {
			return {value.X, value.Y, value.Z};
		}

		// The rotation whose columns are the principal axes of a symmetric matrix,
		// by Jacobi's method. `moments` is left diagonal.
		glm::mat3 PrincipalAxes(glm::mat3 &moments) {
			glm::mat3 axes(1.0f);
			for (int sweep = 0; sweep < 12; sweep++) {
				for (int p = 0; p < 2; p++) {
					for (int q = p + 1; q < 3; q++) {
						const float off = moments[q][p];
						if (std::abs(off) < 1e-12f) continue;
						const float angle = 0.5f * std::atan2(2.0f * off, moments[q][q] - moments[p][p]);
						glm::mat3 turn(1.0f);
						turn[p][p] = turn[q][q] = std::cos(angle);
						turn[q][p] = std::sin(angle);
						turn[p][q] = -std::sin(angle);
						moments = glm::transpose(turn) * moments * turn;
						axes = axes * turn;
					}
				}
			}
			return axes;
		}

		void PutByte(std::span<uint32_t> words, size_t index, uint32_t value) {
			words[index / 4] |= value << (index % 4 * 8);
		}

		// Fills the corners, faces and edges from a closed hull, in body axes.
		// False when the hull is too large or an edge has no partner.
		bool PutHull(
			const collision::ConvexHull &hull,
			const glm::vec3 &centre,
			const glm::mat3 &axes,
			BodyShapeRow &row
		) {
			if (!hull.Solid() || hull.Points.size() > BODY_HULL_POINTS || hull.Faces.size() > BODY_HULL_FACES)
				return false;
			const glm::mat3 toBody = glm::transpose(axes);
			row.PointCount = static_cast<uint32_t>(hull.Points.size());
			for (size_t index = 0; index < hull.Points.size(); index++)
				row.Points[index] = glm::vec4(toBody * (VectorOf(hull.Points[index]) - centre), 0.0f);

			struct Run {
				uint32_t From, To, Face;
			};
			std::vector<Run> runs;
			uint32_t corners = 0;
			for (uint32_t face = 0; face < hull.Faces.size(); face++) {
				const collision::HullFace &source = hull.Faces[face];
				const glm::vec3 normal = VectorOf(source.Normal);
				row.Planes[face] = glm::vec4(toBody * normal, source.Offset - glm::dot(normal, centre));
				row.Faces[face] = corners | source.IndexCount << 16;
				if (corners + source.IndexCount > 2 * BODY_HULL_EDGES) return false;
				for (uint32_t at = 0; at < source.IndexCount; at++) {
					const uint32_t from = hull.Loops[source.FirstIndex + at];
					const uint32_t to = hull.Loops[source.FirstIndex + (at + 1) % source.IndexCount];
					PutByte(row.Loops, corners++, from);
					runs.push_back({from, to, face});
				}
			}
			row.FaceCount = static_cast<uint32_t>(hull.Faces.size());
			for (const Run &run : runs) {
				const auto partner = std::find_if(runs.begin(), runs.end(), [&](const Run &other) {
					return other.From == run.To && other.To == run.From;
				});
				if (partner == runs.end()) return false;
				if (run.From > run.To) continue;
				if (row.EdgeCount >= BODY_HULL_EDGES) return false;
				row.Edges[row.EdgeCount++] = run.From | run.To << 8 | run.Face << 16 | partner->Face << 24;
			}
			return row.EdgeCount + 2 == row.PointCount + row.FaceCount;
		}

		bool BuildHullRow(std::span<const core::Vector3> points, float density, BodyShapeRow &row) {
			const collision::ConvexHull hull = collision::BuildConvexHull(points);
			const collision::MassProperties mass = collision::MassOfHull(hull);
			if (!(mass.Volume > 0.0f)) return false;
			glm::mat3 moments(
				mass.Squared.X,
				mass.Products.X,
				mass.Products.Y,
				mass.Products.X,
				mass.Squared.Y,
				mass.Products.Z,
				mass.Products.Y,
				mass.Products.Z,
				mass.Squared.Z
			);
			const glm::mat3 axes = PrincipalAxes(moments);
			const glm::vec3 centre = VectorOf(mass.Centre);
			if (!PutHull(hull, centre, axes, row)) return false;
			row.Inertia = {
				moments[1][1] + moments[2][2],
				moments[0][0] + moments[2][2],
				moments[0][0] + moments[1][1],
				mass.Volume * density
			};
			float radius = 0.0f;
			for (size_t index = 0; index < row.PointCount; index++)
				radius = std::max(radius, glm::length(glm::vec3(row.Points[index])));
			row.Size = {0.0f, 0.0f, 0.0f, radius};
			const glm::quat turn = glm::normalize(glm::quat_cast(axes));
			row.Turn = {turn.x, turn.y, turn.z, turn.w};
			row.Centre = glm::vec4(centre, 0.0f);
			return true;
		}

		void BuildBoxRow(const glm::vec3 &low, const glm::vec3 &high, float density, BodyShapeRow &row) {
			std::array<core::Vector3, 8> corners;
			for (size_t index = 0; index < corners.size(); index++)
				corners[index] = {
					index & 1 ? high.x : low.x, index & 2 ? high.y : low.y, index & 4 ? high.z : low.z
				};
			(void)BuildHullRow(corners, density, row);
		}
	}

	BodyShapeRow BodyShapeRowOf(const scene::GpuBodyShape &shape) {
		BodyShapeRow row;
		if (shape.Kind == scene::GpuBodyShapeKind::None) return row;
		const glm::vec3 half = VectorOf(shape.HalfExtent);
		constexpr float PI = glm::pi<float>();
		switch (shape.Kind) {
		case scene::GpuBodyShapeKind::Sphere: {
			const float inertia = 0.4f * half.x * half.x;
			row.Size = {half.x, 0.0f, 0.0f, half.x};
			row.Inertia = {
				inertia, inertia, inertia, shape.Density * 4.0f / 3.0f * PI * half.x * half.x * half.x
			};
			break;
		}
		case scene::GpuBodyShapeKind::Capsule: {
			const float radius = half.x, segment = std::max(half.y - half.x, 0.0f);
			const float tube = PI * radius * radius * 2.0f * segment;
			const float ends = 4.0f / 3.0f * PI * radius * radius * radius;
			const float total = tube + ends, square = radius * radius;
			// The two half balls sit past the ends of the tube.
			const float along = (tube * 0.5f + ends * 0.4f) * square;
			const float across = tube * (square * 0.25f + segment * segment / 3.0f) +
								 ends * (square * 0.4f + segment * segment + 0.75f * segment * radius);
			row.Size = {radius, segment, 0.0f, half.y};
			row.Inertia = {across / total, along / total, across / total, total * shape.Density};
			break;
		}
		case scene::GpuBodyShapeKind::Hull:
			if (!BuildHullRow(shape.Points, shape.Density, row)) {
				glm::vec3 low = VectorOf(shape.Points.front()), high = low;
				for (const core::Vector3 &point : shape.Points) {
					low = glm::min(low, VectorOf(point));
					high = glm::max(high, VectorOf(point));
				}
				row = {};
				BuildBoxRow(low, high, shape.Density, row);
			}
			break;
		default:
			BuildBoxRow(-half, half, shape.Density, row);
			break;
		}
		row.Kind = static_cast<uint32_t>(shape.Kind);
		row.Report = {
			shape.Layer, shape.EventMask, shape.Events, std::bit_cast<uint32_t>(shape.ImpulseThreshold)
		};
		row.Look = {shape.Colour.R, shape.Colour.G, shape.Colour.B, shape.MinimumScale};
		return row;
	}
}
