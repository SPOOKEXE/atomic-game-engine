// See `engine/core/math/MeshView.hpp`.

#include <engine/core/math/MeshView.hpp>

namespace engine::core::math {

	std::string_view Describe(MeshFault fault) {
		switch (fault) {
		case MeshFault::None:
			return "the mesh is fine";
		case MeshFault::PartialTriangle:
			return "the index count is not a multiple of three";
		case MeshFault::StrideTooSmall:
			return "the position stride is smaller than one position";
		case MeshFault::PositionsTooShort:
			return "the positions end before the last vertex";
		case MeshFault::IndicesTooShort:
			return "the indices end before the last triangle";
		case MeshFault::IndexOutOfRange:
			return "an index names a vertex that does not exist";
		}
		return "unknown";
	}

	namespace {
		// Whether `count` records `stride` apart, the last `width` wide, fit in
		// `length` bytes from `offset`. Subtracts, so no product can wrap: counts
		// and strides are 32-bit.
		bool Fits(size_t length, uint64_t offset, uint64_t count, uint64_t stride, uint64_t width) {
			if (count == 0) return true;
			const uint64_t need = (count - 1) * stride + width;
			return offset <= length && need <= length - offset;
		}
	}

	MeshFault CheckLayout(const MeshView &mesh) {
		const uint32_t width = 3 * SizeOf(mesh.PositionFormat), index = SizeOf(mesh.IndexFormat);
		if (mesh.IndexCount % 3 != 0) return MeshFault::PartialTriangle;
		if (mesh.Stride() < width) return MeshFault::StrideTooSmall;
		if (!Fits(mesh.Positions.size(), mesh.PositionOffset, mesh.VertexCount, mesh.Stride(), width))
			return MeshFault::PositionsTooShort;
		if (!Fits(mesh.Indices.size(), mesh.IndexOffset, mesh.IndexCount, index, index))
			return MeshFault::IndicesTooShort;
		return MeshFault::None;
	}

	MeshFault Validate(const MeshView &mesh) {
		if (const MeshFault fault = CheckLayout(mesh); fault != MeshFault::None) return fault;
		for (uint32_t i = 0; i < mesh.IndexCount; ++i)
			if (mesh.Index(i) >= mesh.VertexCount) return MeshFault::IndexOutOfRange;
		return MeshFault::None;
	}
}
