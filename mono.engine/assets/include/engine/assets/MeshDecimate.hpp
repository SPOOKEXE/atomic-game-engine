#pragma once

// Deterministic triangle reduction for baked meshes.
//
// This operates on `MeshData`, not on a renderer buffer, because a generated
// LOD is a normal mesh asset that must be valid before it reaches a GPU.
// @tier L8 · shared

#include <engine/assets/Mesh.hpp>

#include <atomic>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::assets {
	// A borrowed cancellation flag for interactive mesh bakes.
	//
	// This stays independent of `std::stop_token`, which is absent from the
	// libc++ shipped by supported macOS runners. The owner must outlive the bake.
	class MeshDecimationCancelToken {
	  public:
		MeshDecimationCancelToken() = default;
		// Borrows a flag that can cancel an interactive bake.
		//
		// @param requested Flag set by the owner to request cancellation.
		explicit MeshDecimationCancelToken(const std::atomic_bool &requested) : Requested(&requested) {}

		// Reports whether the owner has requested cancellation.
		//
		// @return `true` when the borrowed flag is set.
		bool StopRequested() const {
			return Requested != nullptr && Requested->load(std::memory_order_relaxed);
		}

	  private:
		const std::atomic_bool *Requested = nullptr;
	};

	// How a generated mesh ladder ranks legal reductions.
	//
	// Decimation keeps the historical shortest-edge result. SurfaceArea keeps
	// faces that contribute the most expected projected area, which is the
	// view-independent proxy for a triangle's screen-space importance.
	enum class MeshReduction : uint8_t {
		Decimation,
		SurfaceArea,
	};

	// Which source vertices each output vertex of a reduction blends.
	//
	// Output vertex `v` is the weighted sum of source vertices
	// `Vertices[Offsets[v] .. Offsets[v + 1])` with the matching `Weights`,
	// which sum to one. Exact for positions and texture coordinates, so a
	// caller that moves source vertices can re-derive the reduced mesh
	// without reducing again. Each source vertex appears at most once.
	struct MeshVertexSources {
		std::vector<uint32_t> Offsets;
		std::vector<uint32_t> Vertices;
		std::vector<float> Weights;

		// How many output vertices this describes.
		size_t Count() const {
			return Offsets.empty() ? 0 : Offsets.size() - 1;
		}
	};

	// Optional inputs and outputs of one reduction.
	struct MeshReductionOptions {
		// Empty, or one canonical point per source vertex. Vertices sharing a
		// point, such as UV-seam duplicates, collapse together: an edge along
		// the seam is interior rather than a pinned boundary, and it is only
		// collapsed when every duplicate of both ends collapses with it, so
		// the seam never opens.
		std::span<const uint32_t> Welds;

		// Filled with the blend of every output vertex when not null.
		MeshVertexSources *Sources = nullptr;
	};

	// Produces a coarser mesh while retaining material runs and safe skinning.
	//
	// Collapses only edges whose endpoints have identical skin influences and
	// belong to one submesh. That keeps a joint palette meaningful and prevents
	// one material run from moving another run's vertices. The result keeps its
	// source's bounds, whatever vertices survive: a part is placed and sized by
	// its mesh's box, so any other box would shift and stretch the level.
	//
	// @param source Input mesh. Must be valid.
	// @param ratio Fraction of triangles to retain, in the range (0, 1].
	// @param out Filled on success. May not alias `source`.
	// @return `false` for an invalid input, ratio, alias, or a mesh that cannot
	//         retain at least one triangle in every populated submesh.
	bool DecimateMesh(const MeshData &source, float ratio, MeshData &out);
	// As above, but stops before publishing an incomplete mesh when the caller
	// supersedes an interactive bake.
	bool DecimateMesh(const MeshData &source, float ratio, MeshData &out, MeshDecimationCancelToken cancel);

	// Produces a coarser mesh by removing the least visible surface first.
	//
	// A bake has no camera, so it cannot know one frame's exact projected
	// triangle area. Under uniformly distributed view directions, expected
	// projected area is proportional to object-space surface area. This keeps
	// the large faces that will occupy the most screen space across views while
	// retaining the same winding, material, and skinning guards as DecimateMesh.
	bool ReduceMesh(const MeshData &source, float ratio, MeshData &out);
	// Produces the same area-weighted reduction while observing cancellation.
	//
	// @param source Input mesh. Must be valid.
	// @param ratio Fraction of triangles to retain, in the range (0, 1].
	// @param out Filled on success. May not alias `source`.
	// @param cancel Borrowed flag checked while reducing.
	// @return `false` for invalid input, cancellation, or an unreducible mesh.
	bool ReduceMesh(const MeshData &source, float ratio, MeshData &out, MeshDecimationCancelToken cancel);

	// Either reduction with welds or a blend record. A weld list that is not
	// one entry per source vertex, or names no vertex, is refused.
	bool ReduceMesh(
		const MeshData &source,
		float ratio,
		MeshData &out,
		MeshReduction reduction,
		MeshDecimationCancelToken cancel,
		const MeshReductionOptions &options
	);

	// Builds every generated mesh in one LOD ladder from the same base mesh.
	//
	// Each output uses the matching fraction of the source triangle count. This
	// keeps authored levels independent: changing one ratio cannot compound into
	// a different result at the next level.
	//
	// @param source Source mesh. Must be valid.
	// @param ratios Fraction retained for each output, each in (0, 1].
	// @param out One destination per ratio. No destination may alias `source`.
	// @return `false` when the spans differ, an input is invalid, or a level
	//         cannot be decimated.
	bool BuildMeshLodLadder(const MeshData &source, std::span<const float> ratios, std::span<MeshData> out);

	// Builds an area-weighted automatic LOD ladder from one base mesh.
	bool
	BuildReducedMeshLodLadder(const MeshData &source, std::span<const float> ratios, std::span<MeshData> out);
}
