#include "impostor/ImpostorMesh.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>

namespace engine::render {
	namespace {
		// The shortest side of the squeezed box over the longest. A flatter mesh
		// would have its angles bent too far.
		constexpr float IMPOSTOR_FLATTEST = 1.0f / 8.0f;
		// Indices that take as long to read as one vertex with its shader channels.
		constexpr size_t IMPOSTOR_VERTEX_INDICES = 16;
		// Vertices that are read at once.
		constexpr size_t IMPOSTOR_READ_BLOCK = 512;
	}

	void ImpostorMeshReader::Add(const void *from, size_t bytes) {
		// Plain words in a plain loop: this runs over megabytes in an unoptimised build too.
		const auto *at = static_cast<const std::byte *>(from);
		uint64_t sum = Sum;
		for (size_t left = bytes; left != 0;) {
			const size_t taken = left < sizeof(uint64_t) ? left : sizeof(uint64_t);
			uint64_t word = 0;
			if (taken == sizeof(uint64_t))
				std::memcpy(&word, at, sizeof(uint64_t));
			else
				std::memcpy(&word, at, taken);
			sum = (sum ^ word) * 0x9E3779B97F4A7C15ull;
			sum ^= sum >> 29;
			at += taken;
			left -= taken;
		}
		Sum = sum;
	}

	void ImpostorMeshReader::Begin(const MeshEntry &mesh) {
		*this = {};
		Begun = true;
		Squeeze.Centre = {mesh.Centre.X, mesh.Centre.Y, mesh.Centre.Z};
		Squeeze.Half = {mesh.Extent.X, mesh.Extent.Y, mesh.Extent.Z};
		const float longest = std::max({Squeeze.Half.x, Squeeze.Half.y, Squeeze.Half.z, 1e-4f});
		Squeeze.Half = glm::max(Squeeze.Half, glm::vec3(longest * IMPOSTOR_FLATTEST));

		Sum = 0xcbf29ce484222325ull;
		const auto number = [this](uint64_t value) { Add(&value, sizeof(value)); };
		number(mesh.VertexCount);
		number(mesh.Whole.IndexCount);
		number(uint64_t(mesh.AttributeMask) << 1 | (mesh.Packed ? 1 : 0));
		Add(&Squeeze, sizeof(Squeeze));
		for (size_t run = 0; run < mesh.Runs.size(); ++run) {
			number(
				uint64_t(mesh.Runs[run].FirstIndex - mesh.Whole.FirstIndex) << 32 | mesh.Runs[run].IndexCount
			);
			number(run < mesh.Textures.size() ? mesh.Textures[run].Id() : 0);
			if (run < mesh.Colours.size()) Add(mesh.Colours[run].data(), sizeof(mesh.Colours[run]));
		}
		if (!mesh.Packed) return;
		for (const PackedMeshStream &stream : mesh.PackedStreams) {
			number(uint64_t(stream.ByteOffset) << 32 | stream.ByteCount);
			number(uint64_t(stream.ValueCount) << 32 | stream.Components);
			number(uint64_t(stream.Format));
			number(
				uint64_t(std::bit_cast<uint32_t>(stream.Minimum)) << 32 |
				std::bit_cast<uint32_t>(stream.Maximum)
			);
		}
	}

	bool ImpostorMeshReader::Read(const MeshTable &meshes, const MeshEntry &mesh, size_t &most) {
		if (!Begun) Begin(mesh);
		const std::span<const assets::MeshVertex> vertices = meshes.HostVerticesOf(mesh);
		// The channels of a vertex lie side by side, the first carried one in front.
		const MeshChannel channels =
			mesh.AttributeMask != 0 ? meshes.ChannelOf(mesh, uint32_t(std::countr_zero(mesh.AttributeMask)))
									: MeshChannel{};
		const glm::vec3 centre = Squeeze.Centre, over = 1.0f / Squeeze.Half;
		while (Vertex < vertices.size()) {
			if (most == 0) return false;
			// Whole blocks only, so the number does not hang on how the reading was cut up.
			const size_t count = std::min(vertices.size() - Vertex, IMPOSTOR_READ_BLOCK);
			most -= std::min(count, most);
			if (channels) Add(channels[Vertex], count * channels.Stride * sizeof(float));
			Add(&vertices[Vertex], count * sizeof(assets::MeshVertex));
			float furthest = Furthest;
			for (const assets::MeshVertex &vertex : vertices.subspan(Vertex, count)) {
				const float x = (vertex.Position[0] - centre.x) * over.x;
				const float y = (vertex.Position[1] - centre.y) * over.y;
				const float z = (vertex.Position[2] - centre.z) * over.z;
				const float square = x * x + y * y + z * z;
				furthest = furthest < square ? square : furthest;
			}
			Furthest = furthest;
			Vertex += count;
		}
		const std::span<const uint32_t> indices = meshes.HostIndicesOf(mesh.Whole);
		while (Index < indices.size()) {
			if (most == 0) return false;
			const size_t count =
				std::min(indices.size() - Index, IMPOSTOR_READ_BLOCK * IMPOSTOR_VERTEX_INDICES);
			most -= std::min((count + IMPOSTOR_VERTEX_INDICES - 1) / IMPOSTOR_VERTEX_INDICES, most);
			Add(&indices[Index], count * sizeof(uint32_t));
			Index += count;
		}
		if (mesh.Packed) {
			const std::span<const std::byte> packed = meshes.HostPackedBytes();
			if (size_t(mesh.PackedByteOffset) + mesh.PackedByteCount <= packed.size())
				Add(packed.data() + mesh.PackedByteOffset, mesh.PackedByteCount);
		}
		// A packed mesh keeps no vertices here, so its box's corner stands in.
		Squeeze.Half *= Furthest > 0.0f ? std::sqrt(Furthest) : std::sqrt(3.0f);
		if (Sum == 0) Sum = 1;
		return true;
	}
}
