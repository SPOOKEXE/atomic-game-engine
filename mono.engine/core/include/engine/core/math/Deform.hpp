#pragma once

// Deformation over packed little-endian f64 buffers: the inner loops of a
// script's own cloth, soft tissue and soft-bone code, run natively but stepped
// by the script.
//
// Every function follows the operation order a straightforward Luau loop over
// the same numbers would, in doubles, so a script that keeps a Luau fallback
// gets the same answer from either. Each returns false and writes nothing when
// a buffer is too short for its counts or an index is out of range.
//
// The engine's own simulation is the `deform` module; this is not it.
//
// @tier L1 · shared

#include <engine/core/math/MeshView.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::core::math::deform {

	// The most passes one `SolveLinks` call makes, for the reason
	// `mesh::MAX_SMOOTH_ITERATIONS` gives.
	inline constexpr uint32_t MAX_LINK_ITERATIONS = 1024;

	// XPBD distance links, Gauss-Seidel in link order.
	//   positions  f64 x, y, z per particle (written)
	//   weights    f64 inverse mass per particle (0 is pinned)
	//   links      per link: u32 a, u32 b, f64 rest, f64 compliance,
	//              f64 squashCompliance (used while shorter than rest);
	//              both compliances already divided by the substep squared
	// Passes over the links `iterations` times, up to `MAX_LINK_ITERATIONS`.
	bool SolveLinks(
		Bytes positions, ConstBytes weights, ConstBytes links, uint32_t linkCount, uint32_t iterations
	);

	// Translational shape matching: each cluster's free members pulled toward
	// the cluster's current centre plus their rest offset, by `share`.
	//   positions  f64 x, y, z per particle (written)
	//   pinned     u8 per particle, nonzero is pinned
	//   offsets    u32 per cluster + 1: where each cluster's members start
	//   members    u32 particle per member
	//   rest       f64 x, y, z per member: its rest place about the cluster's
	//              rest centre
	bool ShapeMatch(
		Bytes positions,
		ConstBytes pinned,
		ConstBytes offsets,
		ConstBytes members,
		ConstBytes rest,
		uint32_t clusterCount,
		double share
	);

	// Dual-quaternion skinning of a bone chain with stretch and girth.
	//   out     f64 x, y, z per vertex (written)
	//   rest    f64 x, y, z per vertex
	//   bones   per bone 16 f64: head x, y, z, unit direction x, y, z, length,
	//           stretch, then the dual quaternion w, x, y, z, dw, dx, dy, dz
	//   offsets u32 per vertex + 1, into the influences
	//   influences per influence: u32 bone, f64 weight
	// A vertex keeps the identity's share (1 - total weight) of itself.
	bool DualQuaternionSkin(
		Bytes out,
		ConstBytes rest,
		ConstBytes bones,
		uint32_t boneCount,
		ConstBytes offsets,
		ConstBytes influences,
		uint32_t vertexCount,
		double girth
	);
}
