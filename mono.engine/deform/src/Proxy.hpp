#pragma once

// A coarser mesh to simulate in place of the drawn one (`ClothLimits::ProxyEdge`)
// and the binding that carries the drawn mesh on it.
//
// Reduction is half-edge collapse: the shortest edge under the length is
// collapsed into one of its ends, never removing a vertex marked kept (pinned,
// or on an open boundary or seam), and never when it would flip a triangle or
// break the surface's manifold link, until no edge is shorter. Kept vertices
// are a subset of the drawn ones, so a proxy particle stands on a drawn vertex.
//
// Each drawn vertex binds once to its nearest proxy triangle: its weights there
// and its offset from the triangle's PN surface (the cubic patch through the
// corners and their normals, Vlachos et al. 2001, as Wrinkle Meshes uses) in
// the triangle's own frame, so it reproduces the drawn mesh exactly at rest and
// follows the proxy smoothly, without its facets.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform::detail {

	using core::Vector3;

	// For each vertex, the vertex it merged into (itself when kept).
	std::vector<uint32_t> ReduceMesh(
		std::span<const Vector3> positions,
		std::span<const uint32_t> triangles,
		std::span<const uint8_t> keep,
		float edge
	);

	struct ProxyBinding {
		std::array<uint32_t, 3> Corners{};
		std::array<float, 3> Weights{};
		// The offset from the PN point along the triangle's frame: first edge,
		// normal cross it, normal.
		Vector3 Offset;
	};

	// Binds each of `drawn` to its nearest triangle of the proxy.
	std::vector<ProxyBinding> BindToProxy(
		std::span<const Vector3> drawn, std::span<const Vector3> proxy, std::span<const uint32_t> triangles
	);

	// Where each bound vertex is on the proxy as it stands.
	void EvaluateBinding(
		std::span<const ProxyBinding> bindings,
		std::span<const Vector3> proxy,
		std::span<const uint32_t> triangles,
		std::vector<Vector3> &out
	);
}
