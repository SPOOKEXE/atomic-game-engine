#pragma once

// What `packed-mesh.glsl` reads a packed mesh by, beside its bytes.
//
// @tier L12 · client

#include <engine/render/resources/MeshTable.hpp>

#include <array>
#include <cstdint>

namespace engine::render {
	struct PackedMeshDescriptor {
		std::array<uint32_t, 4> Position, Normal, UV;
		std::array<float, 4> PositionRange, NormalRange, UVRange;

		static PackedMeshDescriptor Of(const MeshEntry &mesh) {
			const auto words = [&mesh](size_t stream) {
				const PackedMeshStream &from = mesh.PackedStreams[stream];
				return std::array<uint32_t, 4>{
					from.ByteOffset, from.ValueCount, static_cast<uint32_t>(from.Format), from.Components
				};
			};
			const auto range = [&mesh](size_t stream) {
				const PackedMeshStream &from = mesh.PackedStreams[stream];
				return std::array<float, 4>{from.Minimum, from.Maximum, 0.0f, 0.0f};
			};
			return {words(0), words(1), words(2), range(0), range(1), range(2)};
		}
	};
}
