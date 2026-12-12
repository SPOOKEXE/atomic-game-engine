#pragma once

// Texture-space rasterisers: paint a UV-mapped mesh's texels from shapes
// placed on its surface in 3D. The `RasterKernels` script global and the
// `image.mesh_capsules` ImageGraph node both call these.
//
// Every kernel follows the operation order a straightforward Luau loop over
// the same numbers would, in doubles, so a script that keeps a Luau fallback
// gets the same bytes from either. Each returns nullopt and writes nothing
// when a buffer is too short for its counts or an index is out of range.
//
// @tier L1 · shared

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace engine::core::raster {

	using Bytes = std::span<std::byte>;
	using ConstBytes = std::span<const std::byte>;

	// Where a mesh's streams sit inside one buffer, by byte offset.
	struct SurfaceStreams {
		// u32 corner index per triangle corner, three per triangle
		uint32_t Triangles = 0;
		uint32_t TriangleCount = 0;
		// u32 vertex per corner: the vertex whose position and value it takes
		uint32_t CornerVertex = 0;
		// f32 u, v per corner; u's whole part names the UDIM tile
		uint32_t CornerUV = 0;
		// f32 x, y, z per vertex
		uint32_t Positions = 0;
	};

	// Capsules (a segment and a radius) on a mesh, rasterised into one UDIM
	// tile of an RGBA8 image. Each texel inside a triangle of the tile (with
	// a half-texel's tolerance) takes the point under it and every capsule
	// within reach, found through a hash of `cell`-sized cubes, and falls off
	// with smoothstep from the axis out to the radius.
	//   pixels     RGBA8, width * height texels (written; untouched texels
	//              keep what is there)
	//   mesh       the mesh's streams inside `meshBytes`
	//   values     f32 per vertex, interpolated into alpha (plain mode)
	//   capsules   9 f32 per capsule: a x, y, z, b x, y, z, radius,
	//              strength, kind
	//   kinds      3 f64 per kind id from 0: height, pigment, tint
	// Plain mode writes every covered texel of a triangle that has a capsule
	// in reach or a nonzero value: red 128 + 127 * height (the deepest
	// signed reach), green 255 * pigment (the most), blue 128 + 127 * tint
	// (the largest by size, the first on a tie), alpha 255 * the value.
	// Channel mode (`channels`) treats kind as a channel 0..3 and raises that
	// channel to 255 * reach where it is higher, skipping triangles with no
	// capsule near. Returns whether any texel was written (plain) or raised
	// (channels).
	std::optional<bool> Capsules(
		Bytes pixels,
		uint32_t width,
		uint32_t height,
		uint32_t tile,
		ConstBytes meshBytes,
		const SurfaceStreams &mesh,
		ConstBytes values,
		ConstBytes capsules,
		uint32_t capsuleCount,
		ConstBytes kinds,
		double cell,
		bool channels
	);
}
