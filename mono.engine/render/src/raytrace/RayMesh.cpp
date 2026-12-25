#include "RayMesh.hpp"

#include <engine/core/Float16.hpp>
#include <engine/core/math/Four.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/foliage/FoliageSpray.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <set>
#include <unordered_map>

namespace engine::render {
	namespace {
		using core::Four;

		// Three axes of four vectors.
		struct Lanes {
			Four X, Y, Z;
		};

		Lanes Cross(const Lanes &a, const Lanes &b) {
			return {
				a.Y * b.Z - b.Y * a.Z,
				a.Z * b.X - b.Z * a.X,
				a.X * b.Y - b.X * a.Y,
			};
		}

		// Four vectors, each turned by its own quaternion of `axis` and `w`, step for step
		// as glm turns one.
		Lanes Rotated(const Lanes &axis, Four w, const Lanes &v) {
			const Lanes once = Cross(axis, v), twice = Cross(axis, once);
			const Four two = Four::Of(2.0f);
			return {
				v.X + (once.X * w + twice.X) * two,
				v.Y + (once.Y * w + twice.Y) * two,
				v.Z + (once.Z * w + twice.Z) * two,
			};
		}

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

	void NarrowSprays(const MeshTable &table, const MeshEntry &entry, GeometryMesh &mesh) {
		if ((entry.AttributeMask & 2u) == 0) return;
		const std::span<const float> values = table.AttributeValuesOf(entry);
		for (size_t at = 0; at + 2 < mesh.Indices.size(); at += 3) {
			const uint32_t *const corners = &mesh.Indices[at];
			const size_t tissue = size_t(corners[0]) * 16 + 7;
			const float fill = tissue < values.size() ? scene::FoliageFill(values[tissue]) : 1.0f;
			if (fill >= 1.0f) continue;
			glm::vec3 *const places[3]{
				&mesh.Positions[corners[0]], &mesh.Positions[corners[1]], &mesh.Positions[corners[2]]
			};
			const glm::vec2 a = mesh.TexCoords[corners[0]], b = mesh.TexCoords[corners[1]],
							c = mesh.TexCoords[corners[2]];
			scene::NarrowFoliageLeaf(places, {a.x, b.x, c.x}, {a.y, b.y, c.y}, fill);
		}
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
		struct Joint {
			Four Turn, Place;
		};
		std::vector<Joint> palette;
		palette.reserve(joints.size() + 1);
		for (const core::CFrame &joint : joints)
			palette.push_back({
				Four::From(joint.QuaternionX, joint.QuaternionY, joint.QuaternionZ, joint.QuaternionW),
				Four::From(joint.Position.X, joint.Position.Y, joint.Position.Z, 0.0f),
			});
		// Stands in where a vertex names no joint; its share is then masked out.
		const size_t none = palette.size();
		palette.push_back({Four::From(0.0f, 0.0f, 0.0f, 1.0f), Four::Of(0.0f)});

		const Four zero = Four::Of(0.0f), whole = Four::Of(65535.0f);
		// Four vertices at a time, the last one repeated to fill the last four. A large body has
		// more threads than the one that asks.
		constexpr size_t GRAIN = 512;
		parallel::Jobs::For(
			(vertices.size() + 3) / 4,
			GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t index = begin * 4; index < std::min(end * 4, vertices.size()); index += 4) {
					const size_t taken = std::min<size_t>(4, vertices.size() - index);
					std::array<const assets::MeshVertex *, 4> four;
					for (size_t lane = 0; lane < 4; ++lane)
						four[lane] = &vertices[index + std::min(lane, taken - 1)];
					const auto turned = [&](const auto &member) {
						const auto lanes = [&](int axis) {
							return Four::From(
								(four[0]->*member)[axis],
								(four[1]->*member)[axis],
								(four[2]->*member)[axis],
								(four[3]->*member)[axis]
							);
						};
						return Lanes{lanes(0), lanes(1), lanes(2)};
					};
					const Lanes position = turned(&assets::MeshVertex::Position),
								normal = turned(&assets::MeshVertex::Normal);
					Lanes skinned{zero, zero, zero}, faced{zero, zero, zero};
					Four total = zero;
					for (size_t influence = 0; influence < 4; ++influence) {
						float shares[4];
						std::array<const Joint *, 4> held;
						for (size_t lane = 0; lane < 4; ++lane) {
							const size_t joint = four[lane]->Joints[influence];
							shares[lane] = joint < none ? float(four[lane]->Weights[influence]) : 0.0f;
							held[lane] = &palette[std::min(joint, none)];
						}
						const Four weight = Four::Load(shares) / whole;
						if (Four::MaskOver(weight, zero) == 0) continue;
						Four x = held[0]->Turn, y = held[1]->Turn, z = held[2]->Turn, w = held[3]->Turn;
						Four::Transpose(x, y, z, w);
						Four atX = held[0]->Place, atY = held[1]->Place, atZ = held[2]->Place,
							 atW = held[3]->Place;
						Four::Transpose(atX, atY, atZ, atW);
						const Lanes moved = Rotated({x, y, z}, w, position),
									aimed = Rotated({x, y, z}, w, normal);
						const auto add = [&](Four &sum, Four value) {
							sum = sum + Four::WhereOver(weight, zero, value * weight, zero);
						};
						add(skinned.X, moved.X + atX);
						add(skinned.Y, moved.Y + atY);
						add(skinned.Z, moved.Z + atZ);
						add(faced.X, aimed.X);
						add(faced.Y, aimed.Y);
						add(faced.Z, aimed.Z);
						total = total + weight;
					}
					// Back to one row a vertex: divided by its weights, or as it was without any.
					const auto write =
						[&](const Lanes &sum, const Lanes &still, std::vector<glm::vec3> &out) {
							float x[4], y[4], z[4];
							Four::WhereOver(total, zero, sum.X / total, still.X).Store(x);
							Four::WhereOver(total, zero, sum.Y / total, still.Y).Store(y);
							Four::WhereOver(total, zero, sum.Z / total, still.Z).Store(z);
							for (size_t lane = 0; lane < taken; ++lane)
								out[index + lane] = {x[lane], y[lane], z[lane]};
						};
					write(skinned, position, positions);
					write(faced, normal, normals);
				}
			},
			GRAIN * 2
		);
	}
}
