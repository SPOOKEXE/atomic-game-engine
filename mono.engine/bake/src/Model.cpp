#include <engine/bake/Importer.hpp>
#include <engine/bake/Model.hpp>
#include <engine/core/math/Mesh.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace engine::bake {

	bool ReadModel(
		std::string_view name, std::span<const std::byte> bytes, ImportedModel &out, std::string &failure
	) {
		const Importer *row = ImporterRegistry::BuiltIn().For(name, bytes);
		if (row == nullptr || !row->Model) {
			failure = "model: not a format this reads";
			return false;
		}
		ImportNote refused;
		if (row->Model(bytes, out, refused)) return true;
		failure = Text(refused);
		return false;
	}

	bool FitMesh(assets::MeshData &mesh, float size) {
		if (size <= 0.0f || !std::isfinite(size) || mesh.Vertices.empty()) {
			return false;
		}

		mesh.ComputeBounds();
		const float extent[3] = {
			mesh.Maximum.X - mesh.Minimum.X,
			mesh.Maximum.Y - mesh.Minimum.Y,
			mesh.Maximum.Z - mesh.Minimum.Z,
		};
		const float longest = std::max({extent[0], extent[1], extent[2]});
		if (longest <= 0.0f) {
			// Every vertex at one point. Scaled by `size / 0` it would become
			// infinities, which `MeshData::IsValid` would then refuse - with
			// nothing to say that the *input* was the degenerate thing.
			return false;
		}

		const float scale = size / longest;
		const float centre[3] = {
			(mesh.Maximum.X + mesh.Minimum.X) * 0.5f,
			(mesh.Maximum.Y + mesh.Minimum.Y) * 0.5f,
			(mesh.Maximum.Z + mesh.Minimum.Z) * 0.5f,
		};

		for (assets::MeshVertex &vertex : mesh.Vertices) {
			for (int axis = 0; axis < 3; axis++) {
				vertex.Position[axis] = (vertex.Position[axis] - centre[axis]) * scale;
			}
		}
		for (assets::MorphTarget &target : mesh.Morphs) {
			for (assets::MorphDelta &delta : target.Deltas) {
				for (float &component : delta.Position) {
					component *= scale;
				}
			}
		}

		// **The normals are left alone, and that is correct rather than lazy.**
		// A uniform scale about a point does not rotate anything, so every
		// normal still points where it did. A per-axis scale would, which is
		// why this only ever does uniform ones.
		mesh.ComputeBounds();
		return true;
	}

	namespace {
		std::vector<core::Vector3>
		SmoothedNormals(const std::vector<core::Vector3> &positions, const std::vector<uint32_t> &indices) {
			std::vector<core::Vector3> normals = core::math::mesh::NormalSums(positions, indices);
			for (core::Vector3 &normal : normals) {
				const float length = std::sqrt(normal.MagnitudeSquared());
				// A vertex no triangle uses, or one where opposite faces cancelled
				// exactly, is given an axis: a zero normal shades black and reads
				// as a hole.
				normal = length > 1e-12f ? normal / length : core::Vector3::YAxis;
			}
			return normals;
		}
	}

	void SmoothNormals(assets::MeshData &mesh) {
		std::vector<core::Vector3> positions;
		positions.reserve(mesh.Vertices.size());
		for (const assets::MeshVertex &vertex : mesh.Vertices)
			positions.push_back({vertex.Position[0], vertex.Position[1], vertex.Position[2]});

		const std::vector<core::Vector3> base = SmoothedNormals(positions, mesh.Indices);
		for (size_t at = 0; at < mesh.Vertices.size(); at++) {
			mesh.Vertices[at].Normal[0] = base[at].X;
			mesh.Vertices[at].Normal[1] = base[at].Y;
			mesh.Vertices[at].Normal[2] = base[at].Z;
		}

		// A target's normal deltas follow the new base, and reach the vertices
		// beside the ones it moves, whose faces turn too.
		for (assets::MorphTarget &target : mesh.Morphs) {
			std::vector<core::Vector3> shift(positions.size());
			for (const assets::MorphDelta &delta : target.Deltas)
				shift[delta.Vertex] = {delta.Position[0], delta.Position[1], delta.Position[2]};
			std::vector<core::Vector3> moved(positions.size());
			for (size_t at = 0; at < positions.size(); at++)
				moved[at] = positions[at] + shift[at];
			const std::vector<core::Vector3> normals = SmoothedNormals(moved, mesh.Indices);
			target.Deltas.clear();
			for (size_t at = 0; at < positions.size(); at++) {
				const core::Vector3 turn = normals[at] - base[at];
				if (shift[at] == core::Vector3() && turn.MagnitudeSquared() < 1e-12f) continue;
				target.Deltas.push_back(
					{static_cast<uint32_t>(at),
					 {shift[at].X, shift[at].Y, shift[at].Z},
					 {turn.X, turn.Y, turn.Z}}
				);
			}
		}
	}
}
