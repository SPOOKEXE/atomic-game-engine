#pragma once

// A triangle mesh read in place from packed little-endian bytes: which type,
// offset and stride its positions and indices have, and how many there are.
//
// Two checks, by cost. `CheckLayout` (and `IsBufferCompatible`, its yes or no)
// reads no vertex or index, so it is free to call before every use. `Validate`
// also reads every index and refuses one that names no vertex. Both say what
// is wrong through `MeshFault`.
//
// @tier L1 · shared

#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace engine::core::math {

	using Bytes = std::span<std::byte>;
	using ConstBytes = std::span<const std::byte>;

	enum class PositionType : uint8_t { F32, F64 };
	enum class IndexType : uint8_t { U16, U32 };

	constexpr uint32_t SizeOf(PositionType type) {
		return type == PositionType::F32 ? 4 : 8;
	}
	constexpr uint32_t SizeOf(IndexType type) {
		return type == IndexType::U16 ? 2 : 4;
	}

	// Positions x, y, z per vertex and whole triangles of indices, borrowed from
	// the caller for as long as the view is used. Positions and indices may be
	// the same bytes at different offsets.
	struct MeshView {
		ConstBytes Positions;
		// Byte offset of the first vertex.
		uint64_t PositionOffset = 0;
		// Bytes from one vertex to the next; zero means packed.
		uint32_t PositionStride = 0;
		uint32_t VertexCount = 0;

		ConstBytes Indices;
		// Byte offset of the first index.
		uint64_t IndexOffset = 0;
		// Three per triangle.
		uint32_t IndexCount = 0;

		PositionType PositionFormat = PositionType::F32;
		IndexType IndexFormat = IndexType::U32;

		uint32_t TriangleCount() const {
			return IndexCount / 3;
		}

		uint32_t Stride() const {
			return PositionStride != 0 ? PositionStride : 3 * SizeOf(PositionFormat);
		}

		// Vertex `vertex`, which must be below `VertexCount`.
		Vector3 Position(uint32_t vertex) const {
			const std::byte *at = Positions.data() + PositionOffset + uint64_t(vertex) * Stride();
			if (PositionFormat == PositionType::F32) {
				Vector3 out;
				std::memcpy(&out, at, sizeof(out));
				return out;
			}
			double out[3];
			std::memcpy(out, at, sizeof(out));
			return {float(out[0]), float(out[1]), float(out[2])};
		}

		// Index `index`, which must be below `IndexCount`.
		uint32_t Index(uint32_t index) const {
			const std::byte *at = Indices.data() + IndexOffset + uint64_t(index) * SizeOf(IndexFormat);
			if (IndexFormat == IndexType::U16) {
				uint16_t out;
				std::memcpy(&out, at, sizeof(out));
				return out;
			}
			uint32_t out;
			std::memcpy(&out, at, sizeof(out));
			return out;
		}
	};

	// Views packed f32 positions and u32 indices, the engine's usual layout.
	inline MeshView ViewOf(std::span<const Vector3> positions, std::span<const uint32_t> indices) {
		MeshView view;
		view.Positions = std::as_bytes(positions);
		view.VertexCount = uint32_t(positions.size());
		view.Indices = std::as_bytes(indices);
		view.IndexCount = uint32_t(indices.size());
		return view;
	}

	// Why a mesh was refused.
	enum class MeshFault : uint8_t {
		None,
		// `IndexCount` is not a multiple of three.
		PartialTriangle,
		// `PositionStride` is smaller than one position.
		StrideTooSmall,
		// The position bytes end before the last vertex.
		PositionsTooShort,
		// The index bytes end before the last index.
		IndicesTooShort,
		// An index names a vertex past the last one.
		IndexOutOfRange,
	};

	// A sentence a script or a log can show.
	std::string_view Describe(MeshFault fault);

	// Whether the counts, strides and offsets fit the bytes. Constant time.
	MeshFault CheckLayout(const MeshView &mesh);

	inline bool IsBufferCompatible(const MeshView &mesh) {
		return CheckLayout(mesh) == MeshFault::None;
	}

	// `CheckLayout`, then every index against the vertex count.
	MeshFault Validate(const MeshView &mesh);
}
