#include "RayMesh.hpp"

#include <engine/core/Float16.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <set>
#include <unordered_map>

namespace engine::render {
	namespace {
		// One scalar of a packed stream, read as `packed-mesh.glsl` reads it.
		float PackedScalar(const PackedMeshStream &stream, std::span<const std::byte> bytes, size_t index) {
			const auto byte = [&](size_t at) { return uint32_t(std::to_integer<uint8_t>(bytes[at])); };
			const auto pair = [&](size_t at) { return byte(at) | byte(at + 1) << 8; };
			const auto scaled = [&](uint32_t code, uint32_t most) {
				return stream.Minimum + (stream.Maximum - stream.Minimum) * float(code) / float(most);
			};
			const size_t first = stream.ByteOffset;
			switch (stream.Format) {
			case PackedMeshFormat::Float32:
				return std::bit_cast<float>(pair(first + index * 4) | pair(first + index * 4 + 2) << 16);
			case PackedMeshFormat::Float16:
				return core::DecodeFloat16(uint16_t(pair(first + index * 2)));
			case PackedMeshFormat::Float8E4M3FN: {
				const uint32_t bits = byte(first + index), exponent = bits >> 3 & 15u, mantissa = bits & 7u;
				const float sign = (bits & 128u) == 0 ? 1.0f : -1.0f;
				if (exponent == 0) return sign * std::ldexp(float(mantissa), -9);
				if (exponent == 15 && mantissa == 7) return sign * 448.0f;
				return sign * std::ldexp(1.0f + float(mantissa) / 8.0f, int(exponent) - 7);
			}
			case PackedMeshFormat::Signed16:
				return scaled((pair(first + index * 2) + 32768u) & 65535u, 65535u);
			case PackedMeshFormat::Unsigned16:
				return scaled(pair(first + index * 2), 65535u);
			case PackedMeshFormat::Signed8:
				return scaled((byte(first + index) + 128u) & 255u, 255u);
			case PackedMeshFormat::Unsigned8:
				return scaled(byte(first + index), 255u);
			case PackedMeshFormat::Signed4:
				return scaled(((byte(first + index / 2) >> index % 2 * 4 & 15u) + 8u) & 15u, 15u);
			case PackedMeshFormat::Unsigned4:
				return scaled(byte(first + index / 2) >> index % 2 * 4 & 15u, 15u);
			case PackedMeshFormat::Boolean:
				return float(byte(first + index / 8) >> index % 8 & 1u);
			}
			return 0.0f;
		}

		template <typename Vector>
		void Unpack(
			const PackedMeshStream &stream,
			std::span<const std::byte> bytes,
			uint32_t vertices,
			std::vector<Vector> &out
		) {
			constexpr uint32_t AXES = uint32_t(Vector::length());
			if (stream.ByteCount == 0 || stream.Components < AXES || stream.ValueCount < vertices ||
				size_t(stream.ByteOffset) + stream.ByteCount > bytes.size())
				return;
			out.resize(vertices);
			for (uint32_t vertex = 0; vertex < vertices; ++vertex)
				for (uint32_t axis = 0; axis < AXES; ++axis)
					out[vertex][int(axis)] =
						PackedScalar(stream, bytes, size_t(vertex) * stream.Components + axis);
		}
	}

	bool ReadMesh(const MeshTable &table, const MeshEntry &entry, GeometryMesh &out) {
		out = {};
		if (entry.Packed) {
			const std::span<const std::byte> bytes = table.HostPackedBytes();
			Unpack(entry.PackedStreams[0], bytes, entry.VertexCount, out.Positions);
			Unpack(entry.PackedStreams[1], bytes, entry.VertexCount, out.Normals);
			Unpack(entry.PackedStreams[2], bytes, entry.VertexCount, out.TexCoords);
		} else {
			const std::span<const assets::MeshVertex> vertices = table.HostVerticesOf(entry);
			out.Positions.reserve(vertices.size());
			out.Normals.reserve(vertices.size());
			out.TexCoords.reserve(vertices.size());
			for (const assets::MeshVertex &vertex : vertices) {
				out.Positions.emplace_back(vertex.Position[0], vertex.Position[1], vertex.Position[2]);
				out.Normals.emplace_back(vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]);
				out.TexCoords.emplace_back(vertex.TexCoord[0], vertex.TexCoord[1]);
			}
		}
		if (out.Positions.empty()) return false;

		const auto add = [&](const MeshRange &range, uint32_t run) {
			const std::span<const uint32_t> indices = table.HostIndicesOf(range);
			out.Indices.insert(out.Indices.end(), indices.begin(), indices.end());
			out.Runs.insert(out.Runs.end(), indices.size() / 3, run);
		};
		if (entry.Runs.empty()) add(entry.Whole, 0);
		for (size_t run = 0; run < entry.Runs.size(); ++run)
			add(entry.Runs[run], uint32_t(run));
		return !out.Indices.empty();
	}

	void CoarsenMesh(GeometryMesh &mesh, uint32_t cells) {
		if (mesh.Positions.empty()) return;
		glm::vec3 low = mesh.Positions.front(), high = low;
		for (const glm::vec3 &position : mesh.Positions) {
			low = glm::min(low, position);
			high = glm::max(high, position);
		}
		const glm::vec3 across = high - low;
		const float longest = std::max({across.x, across.y, across.z});
		if (!std::isfinite(longest) || longest <= 0.0f) return;
		const float scale = float(std::clamp(cells, 1u, 1023u)) / longest;

		struct Cell {
			glm::dvec3 Sum{0.0};
			uint32_t Count = 0;
		};
		std::unordered_map<uint32_t, Cell> grid;
		// A corner of the coarse mesh: a cell, and which way it faces by octant.
		struct Corner {
			uint32_t Cell = 0, From = 0;
			glm::vec3 Normal{0.0f};
		};
		std::vector<Corner> corners;
		std::unordered_map<uint64_t, uint32_t> found;
		std::vector<uint32_t> moved(mesh.Positions.size());
		const bool lit = mesh.Normals.size() == mesh.Positions.size();
		for (uint32_t index = 0; index < mesh.Positions.size(); ++index) {
			// Rounded, so a face that lies along the grid does not flicker between two
			// layers of cells.
			const glm::uvec3 at((mesh.Positions[index] - low) * scale + 0.5f);
			const uint32_t cell = at.x | at.y << 10 | at.z << 20;
			Cell &held = grid[cell];
			held.Sum += glm::dvec3(mesh.Positions[index]);
			++held.Count;
			const glm::vec3 normal = lit ? mesh.Normals[index] : glm::vec3(0.0f);
			const uint32_t octant =
				(normal.x < 0.0f ? 1u : 0u) | (normal.y < 0.0f ? 2u : 0u) | (normal.z < 0.0f ? 4u : 0u);
			const auto [corner, fresh] =
				found.try_emplace(uint64_t(cell) << 3 | octant, uint32_t(corners.size()));
			if (fresh) corners.push_back({cell, index});
			corners[corner->second].Normal += normal;
			moved[index] = corner->second;
		}

		GeometryMesh coarse;
		// One triangle between three cells is enough, whichever way it winds.
		std::set<std::array<uint32_t, 4>> kept;
		for (size_t triangle = 0; triangle < mesh.Indices.size() / 3; ++triangle) {
			std::array<uint32_t, 4> key{};
			for (size_t corner = 0; corner < 3; ++corner)
				key[corner] = corners[moved[mesh.Indices[triangle * 3 + corner]]].Cell;
			std::sort(key.begin(), key.begin() + 3);
			if (key[0] == key[1] || key[1] == key[2]) continue;
			key[3] = triangle < mesh.Runs.size() ? mesh.Runs[triangle] : 0;
			if (!kept.insert(key).second) continue;
			for (size_t corner = 0; corner < 3; ++corner)
				coarse.Indices.push_back(moved[mesh.Indices[triangle * 3 + corner]]);
			coarse.Runs.push_back(key[3]);
		}
		for (const Corner &corner : corners) {
			const Cell &cell = grid[corner.Cell];
			coarse.Positions.push_back(glm::vec3(cell.Sum / double(cell.Count)));
			if (lit) {
				const float length = glm::length(corner.Normal);
				coarse.Normals.push_back(length > 1e-4f ? corner.Normal / length : mesh.Normals[corner.From]);
			}
			if (mesh.TexCoords.size() == mesh.Positions.size())
				coarse.TexCoords.push_back(mesh.TexCoords[corner.From]);
		}
		mesh = std::move(coarse);
	}

	void SkinMesh(
		std::span<const assets::MeshVertex> vertices,
		std::span<const core::CFrame> joints,
		std::vector<glm::vec3> &positions,
		std::vector<glm::vec3> &normals
	) {
		positions.resize(vertices.size());
		normals.resize(vertices.size());
		for (size_t index = 0; index < vertices.size(); ++index) {
			const assets::MeshVertex &vertex = vertices[index];
			const glm::vec3 position(vertex.Position[0], vertex.Position[1], vertex.Position[2]),
				normal(vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]);
			glm::vec3 skinned(0.0f), turned(0.0f);
			float total = 0.0f;
			for (size_t influence = 0; influence < 4; ++influence) {
				const float weight = float(vertex.Weights[influence]) / 65535.0f;
				if (weight <= 0.0f || vertex.Joints[influence] >= joints.size()) continue;
				const core::CFrame &joint = joints[vertex.Joints[influence]];
				const glm::quat rotation = joint.Rotation();
				const glm::vec3 moved(joint.Position.X, joint.Position.Y, joint.Position.Z);
				skinned += (rotation * position + moved) * weight;
				turned += rotation * normal * weight;
				total += weight;
			}
			positions[index] = total > 0.0f ? skinned / total : position;
			normals[index] = total > 0.0f ? turned / total : normal;
		}
	}
}
