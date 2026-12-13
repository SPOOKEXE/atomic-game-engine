#pragma once

// Bulk arithmetic over packed vertex streams: scaled sums, index remaps and
// interleaving. The mesh-shaped kernels are in `MeshBuffers.hpp`.
//
// **Every stream is packed little-endian**, read with `memcpy` or in place and
// never byte-swapped. `f32` streams hold IEEE singles, index streams `u32`.
//
// **Deterministic, so a game script may call them.** Each runs a fixed loop
// order with no threads and no SIMD reductions, and is compiled with
// floating-point contraction off, so the same inputs give the same bytes on
// every platform the engine ships.
//
// **A length mismatch returns false and writes nothing.** Every function checks
// all its streams and indices before it writes the first byte. Streams may be
// longer than needed; the tail is left alone. Nothing is allocated for aligned
// streams, except `Gather` and `Scatter` copying an input that overlaps `out`.
//
// @tier L1 · shared

#include <engine/core/math/MeshView.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace engine::core::math::streams {

	// `out[i] += a * x[i]` for `count` f32 values. Blend shapes and region
	// targets are this. `out` and `x` may be the same stream.
	bool Axpy(Bytes out, float a, ConstBytes x, uint32_t count);

	// `out[v * stride + k] += weights[v] * x[v * stride + k]` for `count`
	// vertices of `stride` f32 values each. A region mask or a falloff is the
	// weight stream (one f32 per vertex).
	bool WeightedAxpy(Bytes out, ConstBytes weights, ConstBytes x, uint32_t count, uint32_t stride);

	// `out[i] = input[indices[i]]`, each element `width` 4-byte words wide.
	// The element count is `indices` length / 4. Canonical vertices to display
	// vertices (and LODs). Copies bytes, so it suits any 4-byte stream.
	bool Gather(Bytes out, ConstBytes input, ConstBytes indices, uint32_t width);

	// `out[indices[i]] = input[i]`, the inverse of `Gather`. When two entries
	// name one slot the later one wins.
	bool Scatter(Bytes out, ConstBytes input, ConstBytes indices, uint32_t width);

	// A field's element type in `Interleave`.
	enum class FieldType : uint8_t { U8, U16, U32, F32 };

	// One field of a packed stream, by byte offset and stride.
	struct Field {
		uint64_t Offset = 0;
		uint64_t Stride = 0;
		FieldType Type = FieldType::F32;
	};

	// Copies `components` values per row from `input` into `out`, converting
	// type: row r reads input element `indices[r]` (u32 at `indexOffset` +
	// r * 4 in `indices`) or element r when there are no indices, and writes
	// value * multiply / divide, in doubles, to out row r. An f32 output
	// rounds; an integer output takes the value toward zero. Interleaves a
	// vertex layout from separate streams (or sections of one blob) in one
	// call per field.
	bool Interleave(
		Bytes out,
		const Field &to,
		ConstBytes input,
		const Field &from,
		uint32_t components,
		uint32_t count,
		std::optional<ConstBytes> indices,
		uint64_t indexOffset,
		double multiply,
		double divide
	);

}
