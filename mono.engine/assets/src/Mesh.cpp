#include "MeshPacking.hpp"

#include <engine/assets/Mesh.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::assets {

	namespace {
		// How many bytes one vertex occupies on disk.
		//
		// Written out rather than `sizeof(MeshVertex)`, because the file layout
		// must not follow the struct: a padding byte or a fourth component
		// added to the struct would change every published mesh's meaning with
		// nothing to notice. Eight floats, written one at a time by
		// `ByteWriter`, is the format.
		constexpr uint64_t LEGACY_VERTEX_BYTES = 8 * sizeof(float);
		constexpr uint64_t VERTEX_BYTES = LEGACY_VERTEX_BYTES + 8 * sizeof(uint16_t);

		// One morph delta on disk: the vertex, then six floats.
		constexpr uint64_t MORPH_DELTA_BYTES = sizeof(uint32_t) + 6 * sizeof(float);

		// Whether every coordinate of a vertex is a real number.
		//
		// A NaN in a position poisons the bounds fold - every comparison
		// against it is false, so the box silently stops covering the mesh -
		// and a NaN in a normal produces a black fragment that reads as a
		// lighting bug. Both are much cheaper to refuse at the boundary than to
		// find on a screen.
		// A position is bounded as well as finite. Two corners near the float limit
		// have an infinite difference, and that difference is the size a client and
		// its physics are given.
		bool Finite(const MeshVertex &vertex) {
			for (int axis = 0; axis < 3; axis++) {
				if (!(std::abs(vertex.Position[axis]) <= Mesh::MAXIMUM_COORDINATE) ||
					!std::isfinite(vertex.Normal[axis])) {
					return false;
				}
			}
			return std::isfinite(vertex.TexCoord[0]) && std::isfinite(vertex.TexCoord[1]);
		}

		bool FiniteFrame(const core::CFrame &frame) {
			return std::isfinite(frame.Position.X) && std::isfinite(frame.Position.Y) &&
				   std::isfinite(frame.Position.Z) && std::isfinite(frame.QuaternionX) &&
				   std::isfinite(frame.QuaternionY) && std::isfinite(frame.QuaternionZ) &&
				   std::isfinite(frame.QuaternionW);
		}

		// Names non-empty, bounded and unique; deltas ascending, in range and
		// finite.
		bool ValidMorphs(const std::vector<MorphTarget> &targets, size_t vertexCount) {
			if (targets.size() > Mesh::MAXIMUM_MORPH_TARGETS) {
				return false;
			}
			uint64_t total = 0;
			for (size_t index = 0; index < targets.size(); index++) {
				const MorphTarget &target = targets[index];
				total += target.Deltas.size();
				if (target.Name.empty() || target.Name.size() > Mesh::MAXIMUM_MORPH_NAME_BYTES ||
					!std::isfinite(target.DefaultWeight) || total > Mesh::MAXIMUM_MORPH_DELTAS) {
					return false;
				}
				for (size_t other = 0; other < index; other++) {
					if (targets[other].Name == target.Name) {
						return false;
					}
				}
				uint64_t next = 0;
				for (const MorphDelta &delta : target.Deltas) {
					if (delta.Vertex < next || delta.Vertex >= vertexCount) {
						return false;
					}
					next = static_cast<uint64_t>(delta.Vertex) + 1;
					for (int axis = 0; axis < 3; axis++) {
						if (!std::isfinite(delta.Position[axis]) || !std::isfinite(delta.Normal[axis])) {
							return false;
						}
					}
				}
			}
			return true;
		}

		// Seven floats: position, then the quaternion's x, y, z and w.
		void WriteFrame(core::ByteWriter &writer, const core::CFrame &frame) {
			writer.WriteFloat(frame.Position.X);
			writer.WriteFloat(frame.Position.Y);
			writer.WriteFloat(frame.Position.Z);
			writer.WriteFloat(frame.QuaternionX);
			writer.WriteFloat(frame.QuaternionY);
			writer.WriteFloat(frame.QuaternionZ);
			writer.WriteFloat(frame.QuaternionW);
		}

		core::CFrame ReadFrame(core::ByteReader &reader) {
			core::CFrame frame;
			frame.Position.X = reader.ReadFloat();
			frame.Position.Y = reader.ReadFloat();
			frame.Position.Z = reader.ReadFloat();
			frame.QuaternionX = reader.ReadFloat();
			frame.QuaternionY = reader.ReadFloat();
			frame.QuaternionZ = reader.ReadFloat();
			frame.QuaternionW = reader.ReadFloat();
			return frame;
		}

		// Reads version 4's morph targets. Each delta count is checked against
		// the bytes left before it allocates.
		bool ReadMorphs(core::ByteReader &reader, std::vector<MorphTarget> &out) {
			const uint16_t targetCount = reader.ReadUInt16();
			if (reader.Failed() || targetCount > Mesh::MAXIMUM_MORPH_TARGETS) {
				return false;
			}
			out.resize(targetCount);
			for (MorphTarget &target : out) {
				const std::string_view name = reader.ReadString();
				if (name.size() > Mesh::MAXIMUM_MORPH_NAME_BYTES) {
					return false;
				}
				target.Name.assign(name);
				target.DefaultWeight = reader.ReadFloat();
				const uint32_t deltaCount = reader.ReadUInt32();
				if (reader.Failed() || static_cast<uint64_t>(deltaCount) * MORPH_DELTA_BYTES >
										   static_cast<uint64_t>(reader.Remaining())) {
					return false;
				}
				target.Deltas.resize(deltaCount);
				for (MorphDelta &delta : target.Deltas) {
					delta.Vertex = reader.ReadUInt32();
					for (float &component : delta.Position) {
						component = reader.ReadFloat();
					}
					for (float &component : delta.Normal) {
						component = reader.ReadFloat();
					}
				}
			}
			return true;
		}
	}

	bool MeshData::IsValid() const {
		if (Vertices.empty() || Indices.empty()) {
			return false;
		}
		if (Indices.size() % 3 != 0) {
			return false;
		}
		if (JointCount > Mesh::MAXIMUM_JOINTS) {
			return false;
		}

		const uint64_t vertexCount = static_cast<uint64_t>(Vertices.size());
		for (const uint32_t index : Indices) {
			if (static_cast<uint64_t>(index) >= vertexCount) {
				return false;
			}
		}

		const uint64_t indexCount = static_cast<uint64_t>(Indices.size());
		for (const Submesh &submesh : Submeshes) {
			if (submesh.IndexCount % 3 != 0) {
				return false;
			}

			// Summed in 64 bits, so a first index and a count that each fit in
			// 32 cannot wrap past the end and land back inside the buffer.
			const uint64_t end =
				static_cast<uint64_t>(submesh.FirstIndex) + static_cast<uint64_t>(submesh.IndexCount);
			if (end > indexCount) {
				return false;
			}
			if (submesh.Material.size() > Mesh::MAXIMUM_MATERIAL_BYTES) {
				return false;
			}
			if (submesh.Texture.size() > Mesh::MAXIMUM_MATERIAL_BYTES) {
				return false;
			}
			for (const float channel : submesh.BaseColour) {
				// Non-finite reaches a shader as a black or a white fragment
				// depending on the blend, and negative light is not a thing.
				if (!std::isfinite(channel) || channel < 0.0f) {
					return false;
				}
			}
		}

		if (!Skeleton.empty()) {
			if (Skeleton.size() != JointCount) {
				return false;
			}
			for (size_t joint = 0; joint < Skeleton.size(); joint++) {
				const MeshJoint &entry = Skeleton[joint];
				if (entry.Name.size() > Mesh::MAXIMUM_MATERIAL_BYTES) {
					return false;
				}
				if (entry.Parent != MeshJoint::NO_PARENT && entry.Parent >= joint) {
					return false;
				}
				if (!FiniteFrame(entry.Rest) || !FiniteFrame(entry.InverseBind)) {
					return false;
				}
			}
		}

		if (!ValidMorphs(Morphs, Vertices.size())) {
			return false;
		}

		for (const auto &channel : Attributes) {
			if (!channel.empty() && channel.size() != Vertices.size()) {
				return false;
			}
			for (const auto &value : channel) {
				for (const float component : value) {
					if (!std::isfinite(component)) {
						return false;
					}
				}
			}
		}

		for (const MeshVertex &vertex : Vertices) {
			if (!Finite(vertex)) {
				return false;
			}

			uint32_t weightTotal = 0;
			for (size_t influence = 0; influence < 4; influence++) {
				weightTotal += vertex.Weights[influence];
				if (vertex.Weights[influence] != 0 && vertex.Joints[influence] >= JointCount) {
					return false;
				}
			}
			if (weightTotal != 0 && weightTotal != std::numeric_limits<uint16_t>::max()) {
				return false;
			}
		}
		return true;
	}

	void MeshData::ComputeBounds() {
		if (Vertices.empty()) {
			Minimum = core::Vector3();
			Maximum = core::Vector3();
			return;
		}

		float minimum[3] = {
			std::numeric_limits<float>::infinity(),
			std::numeric_limits<float>::infinity(),
			std::numeric_limits<float>::infinity(),
		};
		float maximum[3] = {
			-std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity(),
		};

		for (const MeshVertex &vertex : Vertices) {
			for (int axis = 0; axis < 3; axis++) {
				minimum[axis] = std::min(minimum[axis], vertex.Position[axis]);
				maximum[axis] = std::max(maximum[axis], vertex.Position[axis]);
			}
		}

		Minimum = core::Vector3(minimum[0], minimum[1], minimum[2]);
		Maximum = core::Vector3(maximum[0], maximum[1], maximum[2]);
	}

	namespace {
		bool Fits(const MeshData &data) {
			return data.IsValid() && data.Vertices.size() <= Mesh::MAXIMUM_VERTICES &&
				   data.Indices.size() <= Mesh::MAXIMUM_INDICES &&
				   data.Submeshes.size() <= Mesh::MAXIMUM_SUBMESHES;
		}

		void WriteHeader(core::ByteWriter &writer, const MeshData &data, uint16_t version) {
			writer.WriteUInt32(Mesh::MAGIC);
			writer.WriteUInt16(version);
			writer.WriteUInt32(static_cast<uint32_t>(data.Vertices.size()));
			writer.WriteUInt32(static_cast<uint32_t>(data.Indices.size()));
			writer.WriteUInt32(static_cast<uint32_t>(data.Submeshes.size()));
			writer.WriteUInt16(data.JointCount);
		}

		// Everything after the vertices and indices, the same in both forms.
		//
		// No bounds are written. See `MeshData::Minimum`: a stored bound is the
		// one field of this format an attacker would get to choose, and the
		// vertices already say what it is.
		void WriteParts(core::ByteWriter &writer, const MeshData &data) {
			for (const Submesh &submesh : data.Submeshes) {
				writer.WriteUInt32(submesh.FirstIndex);
				writer.WriteUInt32(submesh.IndexCount);
				writer.WriteString(submesh.Material);
				writer.WriteString(submesh.Texture);
				for (const float channel : submesh.BaseColour) {
					writer.WriteFloat(channel);
				}
			}

			writer.WriteUInt16(static_cast<uint16_t>(data.Skeleton.size()));
			for (const MeshJoint &joint : data.Skeleton) {
				writer.WriteString(joint.Name);
				writer.WriteUInt16(joint.Parent);
				WriteFrame(writer, joint.Rest);
				WriteFrame(writer, joint.InverseBind);
			}

			writer.WriteUInt16(static_cast<uint16_t>(data.Morphs.size()));
			for (const MorphTarget &target : data.Morphs) {
				writer.WriteString(target.Name);
				writer.WriteFloat(target.DefaultWeight);
				writer.WriteUInt32(static_cast<uint32_t>(target.Deltas.size()));
				for (const MorphDelta &delta : target.Deltas) {
					writer.WriteUInt32(delta.Vertex);
					for (const float component : delta.Position) {
						writer.WriteFloat(component);
					}
					for (const float component : delta.Normal) {
						writer.WriteFloat(component);
					}
				}
			}
		}
	}

	bool Mesh::Write(core::ByteWriter &writer, const MeshData &data) {
		if (!Fits(data)) {
			return false;
		}
		WriteHeader(writer, data, VERSION);

		for (const MeshVertex &vertex : data.Vertices) {
			for (int axis = 0; axis < 3; axis++) {
				writer.WriteFloat(vertex.Position[axis]);
			}
			for (int axis = 0; axis < 3; axis++) {
				writer.WriteFloat(vertex.Normal[axis]);
			}
			writer.WriteFloat(vertex.TexCoord[0]);
			writer.WriteFloat(vertex.TexCoord[1]);
			for (const uint16_t joint : vertex.Joints) {
				writer.WriteUInt16(joint);
			}
			for (const uint16_t weight : vertex.Weights) {
				writer.WriteUInt16(weight);
			}
		}

		for (const uint32_t index : data.Indices) {
			writer.WriteUInt32(index);
		}

		WriteParts(writer, data);
		return true;
	}

	bool Mesh::WritePacked(core::ByteWriter &writer, const MeshData &data) {
		if (!Fits(data)) {
			return false;
		}
		for (int axis = 0; axis < 3; axis++) {
			const auto [least, most] = std::minmax_element(
				data.Vertices.begin(),
				data.Vertices.end(),
				[axis](const MeshVertex &left, const MeshVertex &right) {
					return left.Position[axis] < right.Position[axis];
				}
			);
			// Written so that an extent past any float is too large.
			if (!(most->Position[axis] - least->Position[axis] <= MAXIMUM_PACKED_STEP * 65535.0f)) {
				return Write(writer, data);
			}
		}
		WriteHeader(writer, data, PACKED_VERSION);
		detail::PackGeometry(writer, data);
		WriteParts(writer, data);
		return true;
	}

	bool Mesh::Read(core::ByteReader &reader, MeshData &out) {
		if (reader.ReadUInt32() != MAGIC) {
			return false;
		}
		const uint16_t version = reader.ReadUInt16();
		if (!Readable(version)) {
			return false;
		}
		const bool skinned = version != LEGACY_VERSION;

		const uint32_t vertexCount = reader.ReadUInt32();
		const uint32_t indexCount = reader.ReadUInt32();
		const uint32_t submeshCount = reader.ReadUInt32();
		const uint16_t jointCount = skinned ? reader.ReadUInt16() : 0;

		if (reader.Failed()) {
			return false;
		}
		if (vertexCount == 0 || vertexCount > MAXIMUM_VERTICES) {
			return false;
		}
		if (indexCount == 0 || indexCount > MAXIMUM_INDICES || indexCount % 3 != 0) {
			return false;
		}
		if (submeshCount > MAXIMUM_SUBMESHES) {
			return false;
		}
		if (jointCount > MAXIMUM_JOINTS) {
			return false;
		}

		MeshData parsed;
		parsed.JointCount = jointCount;
		if (version == PACKED_VERSION) {
			if (!detail::UnpackGeometry(reader, vertexCount, indexCount, parsed)) {
				return false;
			}
		} else {
			// **The three counts are checked against the bytes actually present
			// before a single element is reserved.** Without this a header claiming
			// four million vertices over a forty-byte file is a 128 MB allocation,
			// which is the decompression bomb `Texture::Read` refuses in its own
			// terms. The submeshes are not included: each carries a variable-length
			// name, so they are bounded by their count and their name ceiling
			// instead, and the reader refuses past the end regardless.
			const uint64_t vertexBytes = skinned ? VERTEX_BYTES : LEGACY_VERTEX_BYTES;
			const uint64_t fixed = static_cast<uint64_t>(vertexCount) * vertexBytes +
								   static_cast<uint64_t>(indexCount) * sizeof(uint32_t);
			if (fixed > static_cast<uint64_t>(reader.Remaining())) {
				return false;
			}

			parsed.Vertices.resize(vertexCount);
			for (MeshVertex &vertex : parsed.Vertices) {
				for (int axis = 0; axis < 3; axis++) {
					vertex.Position[axis] = reader.ReadFloat();
				}
				for (int axis = 0; axis < 3; axis++) {
					vertex.Normal[axis] = reader.ReadFloat();
				}
				vertex.TexCoord[0] = reader.ReadFloat();
				vertex.TexCoord[1] = reader.ReadFloat();
				if (skinned) {
					for (uint16_t &joint : vertex.Joints) {
						joint = reader.ReadUInt16();
					}
					for (uint16_t &weight : vertex.Weights) {
						weight = reader.ReadUInt16();
					}
				}
			}

			parsed.Indices.resize(indexCount);
			for (uint32_t &index : parsed.Indices) {
				index = reader.ReadUInt32();
			}
		}

		parsed.Submeshes.resize(submeshCount);
		for (Submesh &submesh : parsed.Submeshes) {
			submesh.FirstIndex = reader.ReadUInt32();
			submesh.IndexCount = reader.ReadUInt32();

			const std::string_view material = reader.ReadString();
			if (material.size() > MAXIMUM_MATERIAL_BYTES) {
				return false;
			}
			submesh.Material.assign(material);

			const std::string_view texture = reader.ReadString();
			if (texture.size() > MAXIMUM_MATERIAL_BYTES) {
				return false;
			}
			submesh.Texture.assign(texture);

			for (float &channel : submesh.BaseColour) {
				channel = reader.ReadFloat();
			}
		}

		if (version >= SKELETON_VERSION) {
			// Refused before reserving when it cannot match the palette, which
			// `IsValid` would refuse anyway.
			const uint16_t skeletonCount = reader.ReadUInt16();
			if (skeletonCount != 0 && skeletonCount != jointCount) {
				return false;
			}
			parsed.Skeleton.resize(skeletonCount);
			for (MeshJoint &joint : parsed.Skeleton) {
				const std::string_view name = reader.ReadString();
				if (name.size() > MAXIMUM_MATERIAL_BYTES) {
					return false;
				}
				joint.Name.assign(name);
				joint.Parent = reader.ReadUInt16();
				joint.Rest = ReadFrame(reader);
				joint.InverseBind = ReadFrame(reader);
				if (reader.Failed()) {
					return false;
				}
			}
		}

		if (version > SKELETON_VERSION && !ReadMorphs(reader, parsed.Morphs)) {
			return false;
		}

		if (reader.Failed()) {
			return false;
		}

		// `IsValid` is what checks that every index names a vertex and every
		// run names indices - the two things a consumer would otherwise read
		// past the end of. Run after parsing rather than during it because the
		// vertex count is only known to be *correct* once the vertices are
		// actually there.
		if (!parsed.IsValid()) {
			return false;
		}

		parsed.ComputeBounds();

		// Moved into `out` only once everything has been checked, for
		// `Texture::Read`'s reason.
		out = std::move(parsed);
		return true;
	}
}
